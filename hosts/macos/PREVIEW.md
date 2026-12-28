# StarryFish 0.1.16 macOS 预览版 20261228

适用于配备 Apple Silicon 的 Mac，应用声明的最低系统版本为 macOS 13。账号登录、跨版本钥匙串授权和真实资料迁移仍待验收，建议使用测试资料。

## 修复代理规则频繁下载

旧版的默认设置可能让 ZeroOmega 每秒下载一次订阅规则，即使当前没有选择岛风 go。新资料的规则自动更新间隔默认为「从不」。已有资料在升级后首次打开时，仅将旧的数值 `0` 改为 `-1`（从不）。其他更新间隔、代理模式、地址和规则均保留，仍可手动更新规则。

## 太郎连接状态

太郎 3.7.1 连接后，游戏页和助手面板顶部不再重复显示 Chromium 的调试横幅。太郎面板的标题会显示「太郎 · 已连接」。太郎仍通过调试接口接收游戏网络数据，收起面板不会断开连接。

如需停止，请选「显示 → 功能 → 断开太郎调试连接」。面板显示「太郎 · 已断开」后，点「重试」可重新连接。

仅当本机安装的太郎文件与本版核验过的 3.7.1 完全一致时，StarryFish 才会改用面板状态显示，并限制当前进程可加载的扩展。其他版本仍会显示 Chromium 的原生提示。无需重装助手。

## 0.1.15 的其他功能

- 在「文件」中加密导出当前资料，或将 Windows 和 macOS 的 `.sfprofile` 文件导入为新资料。只导出宿主设置可以直接保存。选择「含组件和书签」会先正常关闭浏览器，导出结束后重新打开。
- 恢复助手配置前，请先安装对应助手。若只想恢复窗口布局、快捷键和功能开关，可取消勾选「恢复组件配置、书签和汉化设置」。资料解密后的文档上限为 16 MiB。登录态不会迁移。完整备份可能包含代理和服务配置，请只导入可信文件，并将密码单独保管。
- 在「显示 → 功能」中可配置游戏快捷键、按资料启用书签和汉化，以及允许模型后台操作主游戏窗。模型控制只在本次授权期间生效，支持 [Python SDK](https://github.com/kanajin/StarryFish/blob/macos-preview-20261228/sdk/model-input/README.md)。
- 在「文件」中可单独检查太郎更新。技能 CD 开关会在重启后保留，双窗刷新和查找会跟随当前游戏窗。

## 从旧版升级

使用 20261226.02 或 20261226.03 的用户可直接选择「StarryFish → 检查版本更新」。更早的预览版请手动下载并校验，退出旧版后再替换应用。也可开启「启动时自动下载预览版更新」，此选项默认关闭。应用会校验包摘要、应用标识、架构、签名和预览版本，确认安装后才会重启。旧版保留在同一目录的 `StarryFish Backup` 文件夹中。

内置更新要求应用名为 `StarryFish.app`，当前用户拥有应用且所在目录可写。保持原有安全设置。若系统阻止启动或无法完成更新，请保留旧版并检查系统提示。

## 下载与验证

在 [macOS 预览版下载页](https://github.com/kanajin/StarryFish/releases/tag/macos-preview-20261228) 的 Assets 中下载 macOS arm64 ZIP 和 `SHA256SUMS.txt`。把两个文件放在同一个目录，在该目录运行 `shasum -a 256 -c SHA256SUMS.txt`。看到 `OK` 后解压即可得到 `StarryFish.app`。

此包使用本地临时签名（ad hoc），未做 Apple Developer ID 签名或公证。macOS 的安全设置可能会阻止打开。普通客户端使用系统钥匙串，资料保存在 `~/Library/Application Support/StarryFish`，公开静态缓存位于 `~/Library/Caches/StarryFish/Static-v1`。

发布前的自动检查覆盖 Apple Silicon 构建、原生测试和应用包完整性。图形界面和真实游戏流程需另行验收。已知深色主题下个别透明背景网页的文字对比度偏低，可从「外观」切回浅色。macOS 13 实机兼容性仍待验证。

## 从源码构建

检出本次标签，在仓库根目录使用 Apple Silicon、Xcode 16 或更高版本、Python 3.12 或更高版本、CMake、Ninja 和 Node.js 运行以下命令。

```sh
python3 -B hosts/macos/build.py fetch
python3 -B hosts/macos/build.py build
```

客户端生成在 `hosts/macos/.build/StarryFish.app`。构建会另外生成独立测试程序。登录图形会话后，可运行 `python3 -B hosts/macos/shell_smoke.py` 和 `python3 -B hosts/macos/dual_smoke.py` 复查窗口行为。`python3 -B hosts/macos/helper_smoke.py` 在隔离资料中检查太郎的连接、视口高度、网络事件、手动断开和助手恢复。
