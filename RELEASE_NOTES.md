# StarryFish 0.1.15

## Windows

- Windows 和 macOS 预览版现在能互相导入加密的 `.sfprofile` 资料。导入会新建资料，保留原资料。切换后请重新登录游戏。
- 导入只含宿主设置的资料时，新资料仍会进行首次代理配置。窗口、面板、快捷键和功能开关使用两端共用的校验规则。
- 模型后台操作与 macOS 共用 1504 × 1980 画布和点击范围，太郎面板只读。见 [Python SDK 与接入示例](https://github.com/kanajin/StarryFish/blob/v0.1.15/sdk/model-input/README.md)。

## 下载与升级

Windows 用户下载 `StarryFish-0.1.15-windows-x64-setup.exe`。使用 v0.1.13 或 v0.1.14 的用户也可以从三点菜单选择「获取更新」。使用 v0.1.12 或更早版本时，请先正常关闭浏览器，再运行新版安装器。

系统要求为 Windows 10/11 x64、.NET Framework 4.8 和稳定版 WebView2 Runtime 154 或更高。另附 WebView 快捷键 SDK 开发者预览 ZIP。`SHA256SUMS.txt` 提供两个文件的 SHA-256 校验值。

## 其他平台

- [macOS 0.1.15 预览版（Apple Silicon）](https://github.com/kanajin/StarryFish/releases/tag/macos-preview-20261226.02) 单独发布。新增加密资料迁移、游戏快捷键、模型后台控制、太郎单独更新和预览版自动下载。旧版需手动升级到本版。
- Linux 本次只提供源码与逻辑检查，无安装包。
