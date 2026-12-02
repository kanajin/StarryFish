# StarryFish 0.1.13

- Windows 三点菜单新增「获取更新」。点击后检查 GitHub 上的 Windows 正式版。找到新版并校验安装包后，StarryFish 会正常关闭，在原位置升级并重新打开。
- 太郎面板标题栏新增「更新」。太郎原有更新提示里的「下载插件」也可直接升级到上游正式版，沿用原来的太郎目录和配置。
- 在三点菜单打开「书签与汉化」，可以分别关闭或开启两个功能。两项默认开启，按当前资料保存。切换后会刷新已打开的游戏页，已有书签和汉化配置会保留。
- 「菜单 → 功能」新增「允许模型后台操作主游戏窗」。在单游戏窗布局下停靠太郎，可向本机模型提供 1504 × 1980 画面，支持在主游戏窗点击、长按和刷新。开关仅在当前进程生效。[Python 客户端和示例](https://github.com/kanajin/StarryFish/tree/v0.1.13/sdk/model-input)

**从 v0.1.12 或更早正式版升级**，请正常关闭 StarryFish，运行本页的 `StarryFish-0.1.13-windows-x64-setup.exe`。安装器沿用原安装路径、组件和资料。升到本版后即可使用「获取更新」。

Windows 用户只需下载安装器。另附 WebView 快捷键 SDK 开发者预览 ZIP。`SHA256SUMS.txt` 提供这两个文件的 SHA-256 校验值。系统要求为 Windows 10/11 x64、.NET Framework 4.8 和稳定版 WebView2 Runtime 154 或更高。
