using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Text;

namespace Gbrowser.Setup {
internal static class ProductRelease {
    const string Repository = "https://github.com/kanajin/StarryFish";
    const string Releases = "https://api.github.com/repos/kanajin/StarryFish/releases";
    const int MetadataLimit = 1024 * 1024, SumsLimit = 64 * 1024;

    // GitHub may designate another platform's preview as the repository's latest
    // release. The Windows release workflow publishes vMAJOR.MINOR.PATCH tags.
    static bool WindowsRelease(Dictionary<string, object> release) {
        var tag = Rules.Text(release, "tag_name");
        if (!Equals(Rules.Get(release, "draft"), false) || !Equals(Rules.Get(release, "prerelease"), false) ||
            !Rules.Match(tag, @"v(?:0|[1-9][0-9]{0,4})(?:\.(?:0|[1-9][0-9]{0,4})){2}")) return false;
        var assets = Rules.Get(release, "assets") as List<object>;
        Rules.Need(assets != null && assets.Count <= 64, "正式版附件清单格式异常。");
        var name = "StarryFish-" + tag.Substring(1) + "-windows-x64-setup.exe";
        return assets.Select(Rules.Object).Any(asset => Rules.Text(asset, "name") == name);
    }
    static Dictionary<string, object> FindRelease(Func<string, int, byte[]> fetch) {
        try {
            var latest = Rules.Object(Json.Read(fetch(Releases + "/latest", MetadataLimit), MetadataLimit));
            if (WindowsRelease(latest)) return latest;
        } catch (HttpStatus error) { if (error.Status != 404) throw; }
        const int perPage = 20;
        for (int page = 1; page <= 10; ++page) {
            var url = Releases + "?per_page=" + perPage + "&page=" + page;
            var releases = Json.Read(fetch(url, MetadataLimit), MetadataLimit) as List<object>;
            Rules.Need(releases != null && releases.Count <= perPage, "GitHub 发布列表格式异常。");
            var windows = releases.Select(Rules.Object).FirstOrDefault(WindowsRelease);
            if (windows != null) return windows;
            if (releases.Count < perPage) break;
        }
        throw new InvalidDataException("没有找到 StarryFish 的 Windows 正式版本。");
    }
    static Source Asset(List<object> assets, string tag, string name, int limit) {
        var matches = assets.Select(Rules.Object).Where(item => Rules.Text(item, "name") == name).ToArray();
        Rules.Need(matches.Length == 1, "正式版缺少唯一的 " + name + "。");
        var asset = matches[0]; var size = Rules.Number(asset, "size");
        var url = Repository + "/releases/download/" + tag + "/" + name;
        Rules.Need(Rules.Number(asset, "id") > 0 && Rules.Text(asset, "state") == "uploaded" &&
            Rules.Text(asset, "browser_download_url") == url && size > 0 && size <= limit, "正式版附件的地址或大小不符。");
        var digest = Rules.Text(asset, "digest");
        Rules.Need(Rules.Match(digest, "sha256:[0-9a-f]{64}"), "正式版附件缺少 GitHub SHA-256 校验值。");
        return new Source { Url = url, Size = (int)size, Hash = digest.Substring(7) };
    }
    static byte[] Download(Source asset, Func<string, int, byte[]> fetch) {
        var bytes = fetch(asset.Url, asset.Size);
        Rules.Need(bytes.Length == asset.Size && Rules.Hash(bytes) == asset.Hash, "下载内容与 GitHub 正式版附件校验值不符。");
        return bytes;
    }
    // Return a deferred application step. The caller keeps the browser usable
    // until release selection and both file checks have succeeded.
    internal static Action Prepare(string root, Func<string, int, byte[]> fetch) {
        var release = FindRelease(fetch); var tag = Rules.Text(release, "tag_name");
        Rules.Need(Rules.Number(release, "id") > 0 && Rules.Text(release, "html_url") == Repository + "/releases/tag/" + tag,
            "Windows 正式版来源不匹配。");
        var version = new Version(tag.Substring(1));
        Rules.Need(version.Major <= 65535 && version.Minor <= 65535 && version.Build <= 65535, "Windows 版本号超出范围。");
        if (version <= new Version(SetupInputs.Version)) return null;
        var assets = Rules.Get(release, "assets") as List<object>;
        Rules.Need(assets != null && assets.Count <= 64, "正式版附件清单格式异常。");
        var name = "StarryFish-" + version + "-windows-x64-setup.exe";
        var setup = Asset(assets, tag, name, Rules.ArchiveLimit);
        var sums = Download(Asset(assets, tag, "SHA256SUMS.txt", SumsLimit), fetch);
        var records = Encoding.ASCII.GetString(sums).Split('\n').Select(line => line.TrimEnd('\r'))
            .Where(line => line.EndsWith("  " + name, StringComparison.Ordinal)).ToArray();
        Rules.Need(records.Length == 1 && records[0] == setup.Hash + "  " + name, "安装器与发布的 SHA256SUMS.txt 不一致。");
        var bytes = Download(setup, fetch);
        return () => Apply(root, version, new Member(name, bytes.Length, setup.Hash), bytes, RunInstaller);
    }
    static int RunInstaller(ProcessStartInfo start) {
        using (var installer = Process.Start(start)) {
            Rules.Need(installer != null, "无法启动已校验的新版安装器。");
            installer.WaitForExit();
            return installer.ExitCode;
        }
    }
    internal static void Apply(string root, Version version, Member identity, byte[] bytes, Func<ProcessStartInfo, int> run,
        string stagingParent = null) {
        var temp = Paths.Local(stagingParent ?? Path.GetTempPath().TrimEnd('\\'));
        var directory = Path.Combine(temp, "StarryFish-update-" + Guid.NewGuid().ToString("N"));
        var executable = Path.Combine(directory, identity.Name);
        using (var parent = new Paths()) {
            parent.Ancestors(temp);
            bool created = false;
            try {
                using (var guard = new Paths()) {
                    guard.CreateTree(directory);
                    Paths.WriteNew(executable, bytes); created = true;
                    guard.Read(executable, identity.Bytes, identity.Hash);
                    var start = new ProcessStartInfo { FileName = executable, UseShellExecute = false, WorkingDirectory = directory,
                        Arguments = "--upgrade \"" + root + "\" " + version + " " + SetupInputs.HostFingerprint };
                    int exit = run(start);
                    Rules.Need(exit == 0, "新版安装器未完成升级（退出码 " + exit + "）。请保留安装目录并检查升级记录。");
                }
            } finally {
                try {
                    if (created) Paths.DeleteRegular(executable, identity);
                    if (Directory.Exists(Paths.Local(directory)) && !Directory.EnumerateFileSystemEntries(directory).Any())
                        Directory.Delete(directory, false);
                } catch (IOException) { Console.Error.WriteLine("临时安装器未能清除。"); }
                  catch (UnauthorizedAccessException) { Console.Error.WriteLine("临时安装器未能清除。"); }
            }
        }
        ApplicationOwner.NoPending(root);
        var product = FileVersionInfo.GetVersionInfo(Path.Combine(root, "StarryFish.exe"));
        Rules.Need(product.ProductVersion == version.ToString(), "安装后的 StarryFish 版本与所选正式版不符。");
    }
}
}
