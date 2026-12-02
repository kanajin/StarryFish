using System;
using System.IO;
using System.Linq;
using System.Text;

namespace Gbrowser.Setup {
internal static class TarouUpdate {
    const string MarkerPrefix = "EXPLICIT_TAROU_UPDATE\n";
    const string Gate = "component-catalogue.bin";

    static string Live(string root) { return Path.Combine(root, "Components", "tarou"); }
    static byte[] Read(string file, int limit) {
        using (var pin = new Paths()) {
            pin.Ancestors(Path.GetDirectoryName(file));
            return pin.Read(file, limit);
        }
    }
    static CheckedPackage CheckTree(string folder, CheckedPackage expected) {
        using (var pin = new Paths()) {
            var tree = ManualReload.ReadTree(folder, pin);
            Rules.Need(tree.Tree == expected.Tree && tree.Bytes == expected.Bytes && tree.Files.Count == expected.Files.Count,
                "太郎组件文件已变动，请先核对本地替换的组件。");
            Archive.CheckRuntime(tree, "tarou");
            return tree;
        }
    }
    static Version VersionOf(string value) {
        Rules.Need(Rules.Match(value, "(?:0|[1-9][0-9]{0,4})(?:\\.(?:0|[1-9][0-9]{0,4})){0,3}"), "无有效太郎版本号。");
        var parts = value.Split('.').Select(int.Parse).ToArray();
        Rules.Need(parts.All(n => n <= 65535) && parts.Any(n => n > 0), "无有效太郎版本号。");
        Array.Resize(ref parts, 4);
        return new Version(parts[0], parts[1], parts[2], parts[3]);
    }
    internal static Action Prepare(string root, Action<string> progress) {
        return Prepare(root, progress, PublicSource.Fetch);
    }
    internal static Action Prepare(string root, Action<string> progress, Func<string, int, byte[]> fetch) {
        root = Paths.Local(root);
        ApplicationOwner.NoPending(root);
        var prior = Read(Path.Combine(root, Gate), 16384);
        var roles = ManualReload.Decode(root, prior);
        var current = CheckTree(Live(root), roles[1]);
        if (progress != null) progress("正在检查太郎版本…");
        var source = PublicSource.Resolve("tarou", fetch);
        if (VersionOf(source.Tag.TrimStart('v')) <= VersionOf(current.Version)) return null;
        Rules.Need(source.Hash != null, "太郎发行包缺少 GitHub SHA-256 摘要。");
        if (progress != null) progress("正在下载并校验太郎…");
        var bytes = fetch(source.Url, source.Size);
        Rules.Need(bytes.Length == source.Size && Rules.Hash(bytes) == source.Hash, "太郎 ZIP 长度或摘要不匹配。");
        var update = Archive.Inspect(bytes, "tarou", source);
        return () => Apply(root, prior, update);
    }

    static void Apply(string root, byte[] prior, CheckedPackage update) {
        using (var locked = new Paths()) {
            locked.Ancestors(root); locked.ExclusiveApplication(root);
            ApplicationOwner.NoPending(root);
            // Another installer may have changed the host after preparation.
            BrowserUpdate.PinHost(root, locked, true);
            var catalogue = Path.Combine(root, Gate);
            Rules.Need(Read(catalogue, 16384).SequenceEqual(prior), "检查期间组件登记已经变化，请重新检查。");
            var roles = ManualReload.Decode(root, prior);
            var live = Live(root);
            locked.Ancestors(Path.GetDirectoryName(live));
            var old = CheckTree(live, roles[1]);
            Rules.Need(VersionOf(update.Version) > VersionOf(old.Version), "太郎版本已变化，请重新检查。");
            var id = Guid.NewGuid().ToString("N");
            var evidence = Path.Combine(root, "ManualReloadEvidence", id);
            locked.CreateTree(evidence);
            var candidate = Path.Combine(evidence, "candidate");
            using (var staging = new Paths()) {
                staging.CreateTree(candidate);
                var folders = update.Files.Keys.Select(name => Path.GetDirectoryName(Path.Combine(candidate, name.Replace('/', '\\'))));
                foreach (var folder in folders.Distinct(StringComparer.OrdinalIgnoreCase)) staging.CreateTree(folder);
                foreach (var file in update.Files) Paths.WriteNew(Path.Combine(candidate, file.Key.Replace('/', '\\')), file.Value);
            }
            CheckTree(candidate, update);
            roles[1] = update;
            var next = Catalogue.Encode(root, roles);
            Paths.WriteNew(Path.Combine(evidence, "previous-catalogue.bin"), prior);
            Paths.WriteNew(Path.Combine(evidence, "accepted-catalogue.bin"), next);
            var pending = Path.Combine(evidence, "pending-catalogue.bin");
            Paths.WriteNew(pending, next);
            var marker = Path.Combine(root, ApplicationOwner.Pending);
            var markerBytes = Encoding.ASCII.GetBytes(MarkerPrefix + id + "\n");
            Paths.WriteNew(marker, markerBytes);
            try {
                Directory.Move(live, Path.Combine(evidence, "previous-tarou"));
                Directory.Move(candidate, live);
                CheckTree(live, update);
                File.Replace(pending, catalogue, null);
            } catch (Exception) {
                // ReplaceFile may have completed even when it reports an error.
                // Determine the actual gate and restore the tree it names.
                if (!Reconcile(root, evidence, prior, next, markerBytes)) throw;
                return;
            }
            Reconcile(root, evidence, prior, next, markerBytes);
        }
    }

    // A power interruption can fall between two same-volume renames. The next
    // explicit installer maintenance finishes the exact recorded transaction.
    internal static void RecoverPending(string root) {
        var marker = Path.Combine(root, ApplicationOwner.Pending);
        if (Paths.MissingFile(marker)) return;
        using (var locked = new Paths()) {
            locked.Ancestors(root); locked.ExclusiveApplication(root);
            var data = Read(marker, 256);
            var text = Encoding.ASCII.GetString(data);
            if (!Rules.Match(text, MarkerPrefix + "[0-9a-f]{32}\n")) return;
            var evidence = Path.Combine(root, "ManualReloadEvidence", text.Split('\n')[1]);
            locked.Ancestors(evidence);
            locked.Ancestors(Path.GetDirectoryName(Live(root)));
            Reconcile(root, evidence, Read(Path.Combine(evidence, "previous-catalogue.bin"), 16384),
                Read(Path.Combine(evidence, "accepted-catalogue.bin"), 16384), data);
        }
    }
    static bool Reconcile(string root, string evidence, byte[] prior, byte[] next, byte[] marker) {
        var before = ManualReload.Decode(root, prior); var after = ManualReload.Decode(root, next);
        Rules.Need(before[1].Tree != after[1].Tree && before[2].Tree == after[2].Tree &&
            before[2].Bytes == after[2].Bytes && before[2].Files.Count == after[2].Files.Count, "太郎更新登记无效。");
        var active = Read(Path.Combine(root, Gate), 16384);
        bool committed = active.SequenceEqual(next);
        Rules.Need(committed || active.SequenceEqual(prior), "组件登记与更新记录不匹配，已保留现场。");
        var live = Live(root); var previous = Path.Combine(evidence, "previous-tarou");
        var candidate = Path.Combine(evidence, "candidate");
        if (!committed && Directory.Exists(previous)) {
            CheckTree(previous, before[1]);
            if (Directory.Exists(live)) {
                CheckTree(live, after[1]); Paths.RequireMissing(candidate);
                Directory.Move(live, candidate);
            }
            Paths.RequireMissing(live); Directory.Move(previous, live);
        }
        CheckTree(live, committed ? after[1] : before[1]);
        Integration.Capture(root);
        Paths.DeleteRegular(Path.Combine(root, ApplicationOwner.Pending),
            new Member(ApplicationOwner.Pending, marker.Length, Rules.Hash(marker)));
        // Remove only the exact verified retired tree. Unknown additions and
        // interrupted cleanup remain with the maintenance evidence.
        var retired = committed ? previous : candidate;
        if (Directory.Exists(retired)) try {
            var verified = CheckTree(retired, committed ? before[1] : after[1]);
            foreach (var file in verified.Files) {
                var target = Path.Combine(retired, file.Key.Replace('/', '\\'));
                using (var parents = new Paths()) {
                    parents.Ancestors(Path.GetDirectoryName(target));
                    Paths.DeleteRegular(target, new Member(file.Key, file.Value.Length, Rules.Hash(file.Value)));
                }
            }
            CleanUninstall.EmptyTree(retired);
        } catch (Exception error) when (error is IOException || error is InvalidDataException || error is UnauthorizedAccessException) {
            Console.Error.WriteLine("太郎组件目录与登记已核对，无法清理的旧文件保留在更新记录中。");
        }
        return committed;
    }
}
}
