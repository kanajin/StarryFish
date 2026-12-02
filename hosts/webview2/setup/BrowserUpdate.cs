using System;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text;
using System.Threading;
using System.Windows.Forms;
using Microsoft.Win32.SafeHandles;

namespace Gbrowser.Setup {
internal static class BrowserUpdate {
    internal const int Current = 10, Cancelled = 11;
    internal static string Channel(string nonce) { return @"Local\StarryFish.Update." + nonce; }
    sealed class ProcessExit : WaitHandle {
        internal ProcessExit(Process process) { SafeWaitHandle = new SafeWaitHandle(process.Handle, false); }
    }
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool QueryFullProcessImageNameW(IntPtr process, uint flags, StringBuilder image, ref int size);

    internal static int Parse(string[] args) {
        int pid = 0;
        Rules.Need(args.Length == 4 && args[0] == "--browser-update" &&
            (args[1] == "application" || args[1] == "tarou") &&
            int.TryParse(args[2], NumberStyles.None, CultureInfo.InvariantCulture, out pid) && pid > 0 &&
            args[2] == pid.ToString(CultureInfo.InvariantCulture) && Rules.Match(args[3], "[0-9a-f]{32}"),
            "更新请求格式无效。");
        return pid;
    }

    static void RequireRegistered(string root) {
        Rules.Need(root != null && string.Equals(root, Integration.Registered(), StringComparison.OrdinalIgnoreCase) &&
            Integration.PendingUninstall() == null, "此安装的登记位置已变更或正在卸载。");
        ApplicationOwner.NoPending(root);
    }

    // Validate under the same file handles used across launch. After a product
    // upgrade the owner envelope belongs to the new build.
    internal static string PinHost(string root, Paths guards, bool currentBuild) {
        guards.Ancestors(root);
        var owner = ApplicationOwner.Decode(root, guards.Read(Path.Combine(root, ApplicationOwner.Name), ApplicationOwner.Limit));
        if (currentBuild) Rules.Need(owner.Fingerprint == SetupInputs.HostFingerprint, "维护程序与已安装的 StarryFish 版本不匹配。");
        var member = owner.Files.Single(item => item.Name == "StarryFish.exe");
        var executable = Path.Combine(root, member.Name);
        guards.Read(executable, member.Bytes, member.Hash);
        return executable;
    }

    static void CheckOrigin(string root, Process parent) {
        var image = new StringBuilder(32768); int count = image.Capacity;
        Rules.Need(QueryFullProcessImageNameW(parent.Handle, 0, image, ref count), "无法核对发起更新的浏览器。");
        using (var guards = new Paths()) {
            string host = PinHost(root, guards, true);
            Rules.Need(string.Equals(host, image.ToString(), StringComparison.OrdinalIgnoreCase), "发起更新的浏览器与登记的安装位置不符。");
            var setup = Paths.Local(Assembly.GetExecutingAssembly().Location);
            Rules.Need(string.Equals(setup, Integration.RegisteredUninstaller(), StringComparison.OrdinalIgnoreCase),
                "请从已安装的 StarryFish 发起更新。");
            var member = CleanUninstall.ReadLedger(root).SingleOrDefault(file => string.Equals(file.Name, setup, StringComparison.OrdinalIgnoreCase));
            Rules.Need(member != null, "安装记录中缺少此维护程序。");
            guards.Ancestors(Path.GetDirectoryName(setup));
            guards.Read(setup, member.Bytes, member.Hash);
        }
    }

    static void Launch(string root) {
        RequireRegistered(root);
        using (var guards = new Paths()) {
            var executable = PinHost(root, guards, false);
            using (var browser = Process.Start(new ProcessStartInfo {
                FileName = executable, WorkingDirectory = root, UseShellExecute = false
            })) Rules.Need(browser != null, "更新已完成，请从开始菜单重新打开 StarryFish。");
        }
    }

    internal static int Finish(Action apply, Process parent, EventWaitHandle ready,
        EventWaitHandle accepted, EventWaitHandle cancel, Action launch, int timeout = 120000) {
        if (cancel.WaitOne(0) || parent.HasExited) return Cancelled;
        if (apply == null) return Current;
        using (var exited = new ProcessExit(parent)) {
            ready.Set();
            try {
                int signal = WaitHandle.WaitAny(new WaitHandle[] { cancel, exited }, timeout);
                Rules.Need(signal != WaitHandle.WaitTimeout, "等待浏览器正常关闭超时，请稍后再试。");
                if (signal == 0 || cancel.WaitOne(0) || !accepted.WaitOne(0) || parent.ExitCode != 0) return Cancelled;
                apply();
                launch();
                return 0;
            } finally { ready.Reset(); }
        }
    }

    internal static int Run(string[] args) {
        try {
            int pid = Parse(args);
            var root = Integration.Registered();
            RequireRegistered(root);
            Process parent;
            try { parent = Process.GetProcessById(pid); } catch (ArgumentException) { return Cancelled; }
            var channel = Channel(args[3]);
            using (parent)
            using (var ready = EventWaitHandle.OpenExisting(channel))
            using (var accepted = EventWaitHandle.OpenExisting(channel + ".accepted"))
            using (var cancel = EventWaitHandle.OpenExisting(channel + ".cancel"))
            using (CleanUninstall.Lock(root)) {
                if (cancel.WaitOne(0) || parent.HasExited) return Cancelled;
                Action apply;
                try {
                    CheckOrigin(root, parent);
                    Func<string, int, byte[]> fetch = (url, limit) => {
                        if (cancel.WaitOne(0) || parent.HasExited) throw new OperationCanceledException();
                        return PublicSource.Fetch(url, limit);
                    };
                    apply = args[1] == "application" ? ProductRelease.Prepare(root, fetch) : TarouUpdate.Prepare(root, null, fetch);
                } catch (Exception) {
                    if (cancel.WaitOne(0) || parent.HasExited) return Cancelled;
                    throw;
                }
                return Finish(apply == null ? null : (Action)(() => { RequireRegistered(root); apply(); }),
                    parent, ready, accepted, cancel, () => Launch(root));
            }
        } catch (WaitHandleCannotBeOpenedException) {
            return Cancelled; // The originating window closed before the maintenance process started.
        } catch (Exception error) {
            MessageBox.Show(error.Message, "StarryFish 更新未完成", MessageBoxButtons.OK, MessageBoxIcon.Warning);
            return 1;
        }
    }
}
}
