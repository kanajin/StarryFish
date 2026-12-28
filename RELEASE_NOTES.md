# StarryFish 0.1.16

## 修复代理规则频繁下载

旧版的默认设置可能让 ZeroOmega 每秒下载一次订阅规则，即使当前没有选择岛风 go。此版本修复了由此产生的后台流量。

- 新资料的规则自动更新间隔默认为「从不」。
- 已有资料在升级后首次打开时，会把旧的数值 `0` 改为 `-1`（从不）。已设置的其他更新间隔、代理模式、地址和规则均保留。
- 无需重装扩展或重新导入配置。仍可在 ZeroOmega 设置中手动更新规则。

## 下载与升级

Windows 用户下载 `StarryFish-0.1.16-windows-x64-setup.exe`。使用 v0.1.13 至 v0.1.15 的用户也可以从三点菜单选择「获取更新」。使用 v0.1.12 或更早版本时，请先正常关闭浏览器，再运行新版安装器。

系统要求为 Windows 10/11 x64、.NET Framework 4.8 和稳定版 WebView2 Runtime 154 或更高。另附 WebView 快捷键 SDK 开发者预览 ZIP。`SHA256SUMS.txt` 提供两个文件的 SHA-256 校验值。

## 其他平台

- [macOS 0.1.16 预览版（Apple Silicon）](https://github.com/kanajin/StarryFish/releases/tag/macos-preview-20261228) 包含同一修复，沿用独立预览版更新渠道。
- Linux 本次只提供源码与逻辑检查，无安装包。
