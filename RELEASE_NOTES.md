# StarryFish 0.1.14

## Windows

- 地址栏现在会去掉首尾空格，为没有协议的地址补上 HTTPS，并拒绝格式错误的端口。
- Windows 与 macOS 现在共用地址栏处理、标签切换、常用快捷键和隐藏游戏加载画面的脚本。两个平台会在构建时核对同一份版本和共享源码。
- StarryFish 自有代码及 WebView 快捷键 SDK 改用 [MIT + NO CLAUDE 许可（MITNC-1.0）](https://github.com/kanajin/StarryFish/blob/v0.1.14/LICENSE)。第三方组件保留各自许可。

## 下载与升级

Windows 用户只需下载 `StarryFish-0.1.14-windows-x64-setup.exe`。使用 v0.1.13 的用户也可以在三点菜单选择「获取更新」。使用 v0.1.12 或更早版本时，请先正常关闭浏览器，再运行新版安装器。

系统要求为 Windows 10/11 x64、.NET Framework 4.8 和稳定版 WebView2 Runtime 154 或更高。另附 WebView 快捷键 SDK 开发者预览 ZIP。`SHA256SUMS.txt` 提供这两个文件的 SHA-256 校验值。

## 其他平台

- [macOS 0.1.14 预览版（Apple Silicon）](https://github.com/kanajin/StarryFish/releases/tag/macos-preview-20261226) 单独提供，新增「查看版本更新」入口。应用使用临时签名，尚未经过 Apple 公证。
- Linux 仍处于移植阶段，本次不提供安装包。
