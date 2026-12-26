# StarryFish 0.1.14 macOS 预览版

适用于配备 Apple Silicon 的 Mac，应用声明的最低系统版本为 macOS 13。账号登录、跨版本钥匙串授权和真实资料迁移仍待验收，建议使用测试资料。

## 这版改了什么

- 在应用菜单中选择「查看版本更新」即可看到当前版本并打开 GitHub 发布页。请下载标明 macOS arm64 的预览包，应用不会自动下载安装。
- 地址栏会去掉首尾空格，为没有协议的地址补上 HTTPS，并拒绝格式错误的端口。
- macOS 和 Windows 现在共用产品版本、标签切换、常用快捷键与隐藏游戏加载画面的脚本。macOS 保留 Command 快捷键和原生窗口外观。

## 下载与验证

在 [macOS 预览版下载页](https://github.com/kanajin/StarryFish/releases/tag/macos-preview-20261226) 的 Assets 中下载 macOS arm64 ZIP 和 `SHA256SUMS.txt`。把两个文件放在同一个目录，在该目录运行 `shasum -a 256 -c SHA256SUMS.txt`。看到 `OK` 后解压即可得到 `StarryFish.app`。

此包使用本地临时签名（ad hoc），未做 Apple Developer ID 签名或公证。macOS 的安全设置可能会阻止打开。普通客户端使用系统钥匙串，资料保存在 `~/Library/Application Support/StarryFish`，公开静态缓存位于 `~/Library/Caches/StarryFish/Static-v1`。

发布前的自动检查覆盖 Apple Silicon 构建、原生测试和应用包完整性。图形界面和真实游戏流程需另行验收。已知深色主题下个别透明背景网页的文字对比度偏低，可从「外观」切回浅色。macOS 13 实机兼容性仍待验证。

## 从源码构建

检出本次标签，在仓库根目录使用 Apple Silicon、Xcode 16 或更高版本、Python 3.12 或更高版本、CMake、Ninja 和 Node.js 运行以下命令。

```sh
python3 -B hosts/macos/build.py fetch
python3 -B hosts/macos/build.py build
```

客户端生成在 `hosts/macos/.build/StarryFish.app`。构建会另外生成独立测试程序。登录图形会话后，可运行 `python3 -B hosts/macos/shell_smoke.py` 和 `python3 -B hosts/macos/dual_smoke.py` 复查窗口行为。
