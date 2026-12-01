# StarryFish macOS 外观预览

适用于 Apple Silicon Mac，应用声明的最低系统版本为 macOS 13。此版本供体验窗口和工具栏使用。账号登录、跨版本钥匙串授权和真实资料迁移仍待验收，建议使用测试资料。

## 这版改了什么

- 重画了 Finder 和 Dock 的蓝鱼图标，为 16 到 1024 像素准备了对应尺寸。
- 紧凑布局的地址栏随窗口伸缩，右侧工具用系统图标搭配中文标签。经典双排布局恢复了下载入口，640 点宽时仍能看到完整的「太郎」「肉鸽」名称。
- 技能 CD 悬浮条按四个角色分组，海青色的 `0` 表示技能可用。`×` 表示缺少技能，`?` 表示尚未取得数据。
- 资料管理面板会标明当前资料和回收站状态，并按所选资料启用切换、重命名或恢复操作。

## 下载与验证

在 [macOS 预览版下载页](https://github.com/kanajin/StarryFish/releases/tag/macos-preview-20261202) 的 Assets 中下载 macOS arm64 ZIP 和 `SHA256SUMS.txt`。把两个文件放在同一个目录，在该目录运行 `shasum -a 256 -c SHA256SUMS.txt`。看到 `OK` 后解压即可得到 `StarryFish.app`。

此包使用本地临时签名（ad hoc），未做 Apple Developer ID 签名或公证。macOS 的安全设置可能会阻止打开。普通客户端使用系统钥匙串，资料保存在 `~/Library/Application Support/StarryFish`，公开静态缓存位于 `~/Library/Caches/StarryFish/Static-v1`。

本机已通过 28 项原生测试、3 个窗口回归阶段和 5 个双窗回归阶段，窗口测试使用合成资料。已知深色主题下个别透明背景网页的文字对比度偏低，可从「外观」切回浅色。macOS 13 实机兼容性仍待验证。

## 从源码构建

检出本次标签，在仓库根目录使用 Apple Silicon、Xcode 16 或更高版本、Python 3.12 或更高版本、CMake、Ninja 和 Node.js 运行以下命令。

```sh
python3 -B hosts/macos/build.py fetch
python3 -B hosts/macos/build.py build
```

客户端生成在 `hosts/macos/.build/StarryFish.app`。构建会另外生成独立测试程序。登录图形会话后，可运行 `python3 -B hosts/macos/shell_smoke.py` 和 `python3 -B hosts/macos/dual_smoke.py` 复查窗口行为。
