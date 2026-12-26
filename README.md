## [打开 StarryFish 功能说明页](https://htmlpreview.github.io/?https://github.com/kanajin/StarryFish/blob/main/features.html)

面向玩家的图文说明，查看窗口、助手、快捷键与资料迁移功能。也可单独下载 [features.html](features.html)，直接在浏览器打开。

[再开发交接目录](handover/README.md) · [给其他 AI 的接手说明](handover/AI_START_HERE.md)

Windows 和 macOS 预览版提供模型后台控制。Windows 在「菜单 → 功能」、macOS 在「显示 → 功能」中启用后，模型可读取 1504 × 1980 标准画布，在主游戏窗内点击、长按或刷新。其他应用可继续使用系统鼠标和键盘。[Python SDK 与接入示例](sdk/model-input/README.md)

在线阅读使用 GitHub HTML Preview；fork 后请将预览链接中的仓库地址改为自己的地址。维护者目前不计划继续积极开发，后续本地修改也不保证上传。

<p align="center"><img src="assets/starryfish.png" width="160" alt="StarryFish 蓝色小鱼"></p>

# StarryFish

开发 Windows、Linux 和 macOS 共同功能时，请从[三端共享开发与验证](hosts/common/README.md)开始。三个宿主共用版本和核心代码，各平台的可用功能与发布状态见下方说明。

**[macOS 0.1.15 预览版（Apple Silicon）](https://github.com/kanajin/StarryFish/releases/tag/macos-preview-20261226.03)** 支持加密资料迁移、模型后台控制和预览版更新。20261226.03 将已核验的太郎 3.7.1 调试提示移到面板标题。校验和构建方法见 [macOS 预览说明](hosts/macos/PREVIEW.md)。

Fork 后的开发入口：[再开发交接](handover/README.md)。

**Linux 开发版** 的目标为 CachyOS x86_64 和 KDE Wayland（XWayland）。构建步骤、已验证范围与移植进度见 [Linux 接续说明](hosts/linux/README.md)。

**面向《碧蓝幻想》（GBF）的轻量浏览器。**

> **本项目完全是 vibe coding 的产物。** 由维护者提出需求、体验并反馈，AI 编写和迭代代码、界面及构建流程，产品图标也由 AI 生成。已有自动检查和实际使用反馈，但不意味着没有缺陷，也不等同于专业安全审计。

Windows 版基于 Microsoft Edge WebView2，不自带完整 Chromium。将游戏、太郎、肉鸽地图及常用脚本集中到一个窗口，保留轻量的操作界面。

## Windows 版下载与安装

当前正式版为 v0.1.15。使用 v0.1.13 或 v0.1.14 的用户可从三点菜单选择「获取更新」。使用 v0.1.12 或更早版本时，请先正常关闭浏览器，再运行一次新版安装器。另附 [WebView 快捷键 SDK 开发者预览](sdk/webview-hotkeys/README.md)，不含 Chrome/Iron 扩展。

在 [Releases](https://github.com/kanajin/StarryFish/releases/latest) 下载 **StarryFish-版本-windows-x64-setup.exe**，直接运行单个安装器，无需解压。

- Windows 10/11 x64；需要 Microsoft .NET Framework 4.8，以及 **稳定版 WebView2 Runtime 154 或更高**。安装器会检查版本，缺失时停止并提示；[微软官方下载](https://developer.microsoft.com/microsoft-edge/webview2/)。
- 首次安装可联网获取太郎、肉鸽，或选择自己下载的两个本地 ZIP 离线接入；两种方式都核对压缩包、插件角色、权限和资源，原 ZIP 保留。ZeroOmega 固定版本随包提供。联网下载遵循 Windows 系统代理及绕过规则，连接/读取超时为60秒；浏览器内 ZeroOmega 不控制安装器下载。
- 安装向导中选择安装路径（必须可写且为空，或已有本程序安装）；创建当前用户开始菜单快捷方式，安装后可按 Win+S 搜索 **StarryFish**。已有安装更新时保持原路径。
- 安装时选择 **acgpower / 岛风go / 直连**。使用加速器时先启动并启用它；浏览器启动直接访问 GBF My Page，后台恢复本资料的连接选择，不显示准备页。手动切换代理成功后刷新当前页面；连接失败仍可访问页面或重新选择代理。浏览器不提供代理服务。Mobage 登录、验证码由本人处理。
- 首发包未做商业代码签名；可用 Release 的 `SHA256SUMS.txt` 核对下载完整性。不要关闭系统安全功能。
- 首版使用独立 StarryFish 资料，不自动读取或迁移旧 Gbrowser 开发版的登录态和配置。旧目录保留。

## 功能

- 两种布局：紧凑侧栏 / 经典双排工具栏；浅色天蓝、深色群青。两布局采用网页图标标签，空间不足时重叠排列；均提供刷新按钮。界面需求见 [UI_REQUIREMENTS.md](docs/UI_REQUIREMENTS.md)。
- 独立用户资料、代理选择与窗口布局记忆；支持 [加密资料导出/导入](docs/PROFILE_TRANSFER.md)，迁移布局、快捷键、太郎 Buff 标记、书签和汉化配置。
- 原生键盘快捷键：总开关、逐项开关、自定义单键及预输入队列；配置重启保留。
- 代理菜单读取 ZeroOmega 的自定义情景模式并支持切换，实际配置匹配的当前模式显示勾选。
- 三点 → 功能可隐藏 GBF 加载界面中的角色和 “Now Loading...” 文字，保留暗色加载背景。
- 技能 CD 悬浮条：读取技能使用、刷新、攻击及同结构结算响应；四角色分组、四技能固定格，支持拖动、50%–200% 等比例缩放、双击右下角恢复、悬停关闭及主/副窗跟随。亮格为 CD 0，× 为缺少技能，? 为未知；不自动操作游戏。
- 本机 MCP：显式采集 GBF 游戏视图网络事件，正文脱敏、仅内存保留，可分页读取、停止或清除。支持兼容限时模式及显式持续滚动模式（最多保留最近十分钟，高流量可能提前淘汰）。连接和数据边界见 [网络抓包接口](docs/NETWORK_CAPTURE.md)。
- 多标签，＋/Ctrl+T 新建，Ctrl+W 或中键关闭普通标签；固定 GBF 主标签保留。
- 双游戏窗口；箭头点击一次把右侧当前网址同步到副窗，相同网址则刷新副窗。
- 太郎与肉鸽侧栏支持开关、分隔调整及拆出窗口。
- 内置书签和汉化默认开启。在三点菜单选择「书签与汉化」，可分别关闭或重新开启。开关按当前资料保存，切换会刷新已打开的游戏页。书签支持右键设置和中键新标签。
- 可隐藏 Moba 栏和副窗右侧游戏菜单；支持正常网页下载。
- 静态资源缓存：三点菜单可开关、查看命中和清理；资源放在程序旁的 `Cache/Static-v1`，容量上限 10 GiB；超过一周未命中的资源自动清理，命中时间跨重启保留。只复用服务器允许且未过期的公开 GBF 资源，不缓存账号或游戏接口。实际增量加速效果尚未测量。

不包含 Chrome Web Store、通用油猴管理器或游戏自动操作。助手默认绑定固定主 GBF 标签。

## 更新

在支持应用内更新的 Windows 安装版中：

- **更新 StarryFish**　打开三点菜单，选择「获取更新」。程序检查 GitHub 上的 Windows 正式版。
- **更新太郎**　点击太郎面板标题栏的「更新」。太郎自带的更新提示中的「下载插件」也可以直接更新。检查使用太郎上游的正式发行包。

检查和下载期间可以继续浏览。已是最新版时会提示；找到新版并校验成功后，StarryFish 会正常关闭、在原路径完成更新并重新打开。太郎使用原扩展目录和现有配置。

若旧版没有「获取更新」，先正常关闭 StarryFish，运行带此功能的新版 Windows 安装器升级一次。手动更新本体仍可使用安装器的 `--upgrade` 参数。手动替换太郎或肉鸽时，在关闭浏览器后将完整组件放回 `Components/tarou` 或 `Components/arcarum-dungeon`，再运行与本体配套的安装器并加 `--reload-helpers` 参数。

## 卸载

先正常关闭 StarryFish，再从 Windows“已安装的应用”、Geek 的程序列表或开始菜单“卸载 StarryFish”进入卸载向导。确认后清除此安装的程序、登录态、配置、运行缓存及有归属记录的维护文件；关闭卸载窗口后自动清理开始菜单入口、安装器缓存和卸载器自身。卸载按文件身份与安装归属执行，安装目录中无关文件、被替换后无法核实的文件及其他安装的资料保留。遇到占用、链接或归属异常会停止并提示，不能将安装根整体删除。详情见 [安装与卸载需求](docs/INSTALLATION_REQUIREMENTS.md)。

## 隐私与联网

源码与发布包不包含维护者的账号、Cookie、密码、代理备份、浏览器资料、游玩截图、诊断日志或历史测试目录。运行资料留在本机。发布隐私说明见 [PRIVACY.md](PRIVACY.md)。

StarryFish 没有自建遥测服务器；嵌入网页和第三方扩展仍按原逻辑联网。太郎云功能可能发送游戏 UID、配置、编成及统计到其原服务；汉化会获取译文，启用第三方翻译服务时按用户配置发送请求。登录与账号信息只应输入官方游戏/登录页面。

## 从源码构建

已有环境要求：Windows x64、VS2022（C++ 桌面开发、CMake、Windows SDK、Roslyn/.NET Framework 4.8 编译引用）、Python 3.11+、Node.js。不需要 CEF，不依赖维护者电脑上的构建产物。

```powershell
python -B tools/fetch_dependencies.py
cd hosts/webview2
python -B build.py build
python -B build.py test
python -B build.py verify
python -B build.py package-setup
cd ../..
cd sdk/webview-hotkeys
python -B build.py build
python -B build.py test
cd ../..
python -B tools/package_release.py (Get-Content VERSION -Raw).Trim()
```

Linux 移植源码位于 [hosts/linux](hosts/linux/README.md)，目前仍需在 CachyOS 上完成原生验收，尚无正式安装包。

依赖从官方固定 URL 获取并验证 SHA256。太郎/肉鸽固定快照仅用于构建检查；终端用户首装可解析上游最新版本，或选择两个本地 ZIP。包输出在 `dist/`。推送 `main` 会构建并保留检查产物，推送 `v*` 标签会额外发布 GitHub Release；工作流不会访问或上传本地用户资料。发布新版本前需同时更新 `VERSION` 与 `RELEASE_NOTES.md`，标签版本必须与 `VERSION` 一致。

## 许可与致谢

StarryFish 自有代码和 WebView 快捷键 SDK 采用 [MIT + NO CLAUDE 许可（MITNC-1.0）](LICENSE)。该许可对 Anthropic 等指定主体设有限制，完整条款见许可原文。

第三方组件遵循各自许可，详见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。感谢 ZeroOmega、Tarou、arcarumDungeon、gbf-bookmark、BLHXFY 及 WebView2 项目。

这是非官方玩家工具，与 Cygames/Mobage 无关联。请遵守游戏及第三方服务的使用条款。
