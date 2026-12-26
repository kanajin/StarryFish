# StarryFish 三端共享开发

Windows、Linux 和 macOS 在同一份检出中开发。三个宿主都编译 [starryfish_policy](../../app/portable/CMakeLists.txt)，版本取自根目录 [VERSION](../../VERSION)。共享改动随同一个提交进入各端下次构建。已有安装仍需各平台提供可用的升级包。

## 开发分支的功能对照

下表按宿主入口和实现核对。开发分支的改动需要随下次发布交付。macOS 面向 Apple Silicon，Linux 面向 CachyOS 的 XWayland 环境，桌面行为仍需实机验收。

| 功能 | Windows | macOS | Linux 实验 |
|---|---|---|---|
| 游戏快捷键 | 原生键位录入、SendInput | 侧栏或工具栏「键位」，也可从「显示 → 功能 → 游戏快捷键」选择单键。移动指针，向前台游戏子窗发送本地鼠标事件 | 菜单改键和 XTest 指针输入 |
| 书签与汉化 | 每份资料可独立开关，刷新游戏页 | 「显示 → 功能 → 书签与汉化」按资料保存。重启后选择对应的静态扩展，全部关闭则不加载该扩展 | 独立开关和页面脚本，无扩展跨域翻译桥 |
| 双窗与网页操作 | 主副窗、同步箭头、裁切、游戏历史 | 双窗、单向同步、裁切，按最近操作窗后退、前进、刷新和查找 | 同一套 CEF 导航和查找处理，地址提交及同步仍取主窗 |
| 技能 CD 与网络抓取 | 悬浮条、MCP | 悬浮条、MCP | CEF 覆盖条、MCP。三端只持久化 CD 开关，抓取需显式启动 |
| 代理与缓存 | ZeroOmega 和公开静态缓存 | ZeroOmega 和公开静态缓存 | 系统、直连、固定代理、回环 PAC 和部分情景导入。缓存限已核实的直连 |
| 太郎和肉鸽助手 | 安装器和面板，太郎单独更新 | 联网或本地 ZIP 安装，也可恢复上一组。太郎面板「更新」只查询太郎正式版，新版通过检查后沿用肉鸽原包，重启切换 | 尚无兼容面板，不执行第三方扩展 ZIP |
| 用户资料 | 多资料与加密导入导出 | 多资料、回收站和加密设置迁移。通过「文件」导入或导出 .sfprofile，导入只新建资料 | 隔离的 XDG 目录，尚无多资料切换和迁移 |
| 模型后台控制 | 源码版支持 | 「显示 → 功能」按次开启，复用 [Python SDK](../../sdk/model-input/README.md) 和 v2 画布 | 编译共用的 CEF 与本地通信代码，未开放操作入口 |
| 应用更新 | Windows 安装版核验升级 | 带日期的 Apple Silicon 预览版支持自动检查、下载、校验和确认安装。开发构建只查看发布页 | 打开项目发布页，尚无安装包 |

三端使用同一份 23 项键位定义，首次关闭总开关。只有前台游戏视图可以触发，输入框和组合键不触发。macOS 的 Command+Shift+R 与 Linux 的 Ctrl+Shift+R 可强制刷新。书签和汉化首次均开启。macOS 上仅启用书签时不带翻译服务或网络权限，取消关闭窗口会放弃待保存的脚本选择。

## 在哪里改功能

| 范围 | 共同实现 | 宿主保留的职责 |
|---|---|---|
| 地址栏、标签顺序、浏览器快捷键、GBF 会话历史 | [browser_policy](browser_policy.h)、[图标标签](../../app/src/icon_tab_model.h)、[游戏导航](../../app/src/game_navigation.h) | WebView2 或 CEF 的导航权限、平台按键转换、窗口和关闭确认 |
| 隐藏 GBF 加载小人和文字 | [一份页面脚本](../../app/src/loading_display.js) 由共享库嵌入，执行时再次核对顶层及来源 | 三端各自接入菜单和文档生命周期。Windows 和 Linux 共用开关文件格式，macOS 保留预览版的本地存储格式 |
| 蓝色配色与布局 | [shell_model](shell_model.h) 提供配色、逻辑像素布局和文档代次 | Windows 和 Linux 共用蓝色配色。macOS 保留原生外观。各端自行处理窗口、DPI 和绘制 |
| 双窗 | [双窗尺寸与状态](../../app/src/dual_pane_model.h) 和 [工作区锚点](../../app/src/pane_geometry.h) | Windows 和 Linux 复用创建顺序门禁，macOS 和 Linux 复用视口分割。实际窗口变更仍由宿主完成 |
| 代理、书签与汉化 | [情景选择格式](../../app/src/proxy_preference_model.h)、[固定资产清单](../../app/src/scripts/script_groups.json)、[脚本生成器](../../app/tools/user_script_package.py) | Windows 动态注册，macOS 按资料选择同一扩展标识下的静态注册清单。Linux 使用有限的原生代理和页面脚本，关闭扩展，跨域翻译能力有限 |
| 游戏快捷键 | [绑定与队列](../../app/src/game_shortcuts.h)、[只读探测](../../app/src/character_shortcuts.js) 和 [契约检查](../../app/checks/character_shortcuts_contract.h) | 三端共享[名称和分组](../../app/src/game_key_catalog.h)。macOS 和 Linux 复用 [CEF 过滤、队列及目标校验](cef/game_keys.cpp)，平台只处理本地输入和焦点 |
| 技能 CD、网络观察、静态缓存 | [冷却解析](../../app/src/skill_cooldown_model.h)、[抓取会话](../../app/src/capture_session.h)、[静态缓存策略](../../app/src/static_cache_policy.h) | CEF 两端复用 [浏览器适配](cef/) 与 [POSIX 文件、后台队列和 IPC](posix/)。原生 JSON、存储目录、悬浮条和 WebView2 回调保留在宿主 |
| 版本更新 | [版本和源码摘要](../../app/portable/desktop.py) | Windows 继续通过现有安装器核验和升级。macOS 核对预览标签、安装包与校验文件，使用系统签名检查和目录交换。Linux 打开发布页 |

共享库使用标准 C++17，编译单元写入 [sources.txt](../../app/portable/sources.txt)。Windows 的 [gbrowser_core](../../app/CMakeLists.txt) 仍然链接 Windows 系统库。Linux 和 macOS 只从它的子目录引入可移植目标。文件、系统权限、代理提交、加密和浏览器对象保留在宿主。各系统的资料目录独立，未增加账号、凭据或资料同步。

[CEF 构建入口](cef/features.cmake) 在两个 CEF 宿主自己的目标中编译共享适配器，使用各自锁定的 SDK。登录弹窗保留 opener，下载对话框设置须回读。Windows 不依赖 CEF 或 POSIX。版本相同只表示来自同一源码版本，各宿主接入和可用程度仍需核对。

修改一个跨平台功能时，先把纯逻辑和输入边界放入共享库，在 [共享测试](../../app/checks/desktop.cpp) 加用例。以加载画面为例，调整选择器只改一次 JS，修改交互入口则需要检查各平台菜单。新增需要浏览器权限的能力时，各宿主必须从实际顶层 frame 确认来源及文档代次。Linux 的 `DocumentEpoch` 目前用于丢弃失效回调，未提供通用网页消息桥。

## 在仓库根目录检查

需要 Python 3.11+、CMake 3.21+ 和本机 C++17 工具链。页面脚本检查还需要 Node.js。

```sh
python -B app/portable/build.py identity
python -B app/portable/build.py test
node hosts/webview2/checks/loading_display.cjs
node hosts/webview2/checks/character_shortcuts.cjs
python -B hosts/linux/build.py test --portable
```

[Windows 与 macOS 工作流](../../.github/workflows/desktop.yml) 在两个平台编译共享库，按同一个提交的源码摘要运行 C++、Python 和脚本检查。Windows 正式构建和 macOS 预览发布都依赖这组检查。推送到 `refactor/desktop` 时还会运行 Windows 和 [Apple Silicon](../../.github/workflows/macos.yml) 原生构建及隔离检查，不会发布版本。代理脚本检查需要 ZeroOmega，由各宿主校验锁定依赖后再执行。

[Linux 工作流](../../.github/workflows/linux.yml) 独立运行共享库与 Linux 构建工具的离线测试。在 `refactor/desktop` 推送触发工作流时自动检查 POSIX 适配和锁定的 CEF 头文件，其他分支可在手动运行时选择 `native_checks`。该工作流不作为 Windows 构建或 macOS 预览发布的前置条件。Ubuntu 检查无法覆盖 CachyOS 桌面、GPU 和沙箱验收。

浏览器宿主按 [Windows](../../handover/DEVELOPMENT.md)、[Apple Silicon](../macos/PREVIEW.md) 和 [CachyOS](../linux/README.md) 的说明分别构建。

## 核对三端是否编入同一份共享代码

每个宿主的 `build.py verify` 在本机验证已有产物。Windows 工作流还会核对 Windows 构建收据与 macOS 源码清单，覆盖共享库、固定脚本和 macOS 使用的 CEF 文件。省略 `--scope windows-macos` 即可同时核对 Linux 清单。这两种检查都不会产生其他平台的构建记录。

```sh
python -B app/portable/build.py audit --scope windows-macos --windows hosts/webview2/.build/build-receipt.json
```

三份通过验证的 `build-receipt.json` 可保存在不同位置，在同一源码版本下运行下面的命令，参数指向各自的记录。

```sh
python -B app/portable/build.py compare --windows hosts/webview2/.build/build-receipt.json --linux hosts/linux/.build/build-receipt.json --macos hosts/macos/.build/build-receipt.json
```

命令比较 `desktop.version` 和 `desktop.shared_sha256`，同时逐个核对三份原生输入清单中的共享文件摘要。摘要覆盖版本、库源码、嵌入的加载脚本、构建定义和测试，保守计入相关目录的头文件。固定脚本、代理预设、内置资源和生成器也在三端摘要内。命令另按宿主配对核对 Windows 和 macOS 的扩展脚本，以及 Linux 和 macOS 的 CEF 与 POSIX 文件。缺少任一宿主、文件不符或版本过期都会失败。这一步只验证共享输入一致性，无法证明系统集成、游戏表现或安装升级已经通过验收。

## macOS 预览版的迁移与更新范围

- 「文件 → 加密导出当前资料」使用与 Windows 相同的 SFPACK01 格式，选择新的本地文件并设置独立迁移密码。在目标设备选择「导入为新资料」，输入密码和未使用的资料名。导入后可立即重启，也可稍后切换。旧版 macOS 原有设置仍在原位置，导入的资料单独保存设置。
- 导入端按固定列表校验并重建布局、面板、快捷键、技能 CD、静态缓存和加载显示开关、代理情景选择、书签与汉化开关。窗口尺寸按参考 DPI 转换。macOS 限制解密后的配置文档为 16 MiB。仅宿主设置的导出可在浏览器运行时完成。
- 选择「含组件和书签」后会先正常关闭浏览器，在独立进程中设置密码和保存位置。只读锁定当前资料的组件存储，按角色迁移本地和同步配置、组件页面存储，以及两个 HTTPS 游戏域名下的书签数据、书签配置和汉化设置。完整备份可能包含代理和服务配置，只导入可信文件并单独保管密码。
- 新资料在首次启动前重建和回读这些逻辑记录。缺少对应助手时先安装，或取消「恢复组件配置、书签和汉化设置」只导入宿主设置。未通过回读的新资料不能激活。不会迁移登录态、历史记录、其他网站数据和 IndexedDB，切换后需要重新登录。
- 「StarryFish → 检查版本更新」只检查本仓库最近 30 条发布中的 macOS 预览版。带日期的预览构建可选择启动时自动下载，默认关闭。安装前会再次确认，取消关闭窗口也会取消安装。
- 内置替换要求应用名为 StarryFish.app、用户拥有应用且所在目录可写。安装包的 SHA-256 必须与发布资产摘要和 SHA256SUMS.txt 一致。系统核验应用签名、标识、架构和预览日期。现有预览版为临时签名，发布来源仍依赖 GitHub 仓库及 HTTPS。安装后原应用保留在旁边的 StarryFish Backup 随机目录中。无法重新打开时可退出应用并从该目录恢复旧版。
- 0.1.14 及更早版本须先手动升级。预览版的首个标签使用 `macos-preview-YYYYMMDD`，同日后续版本依次加 `.02` 至 `.99`。更新检查、应用内版本标记和 ZIP 名称使用同一日期与序号。
