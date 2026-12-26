# StarryFish 三端共享开发

Windows、Linux 和 macOS 在同一份检出中开发。三个宿主都编译 [starryfish_policy](../../app/portable/CMakeLists.txt)，版本取自根目录 [VERSION](../../VERSION)。共享改动随同一个提交进入各端下次构建。已有安装仍需各平台提供可用的升级包。

## 在哪里改功能

| 范围 | 共同实现 | 宿主保留的职责 |
|---|---|---|
| 地址栏、标签顺序、浏览器快捷键、GBF 会话历史 | [browser_policy](browser_policy.h)、[图标标签](../../app/src/icon_tab_model.h)、[游戏导航](../../app/src/game_navigation.h) | WebView2 或 CEF 的导航权限、平台按键转换、窗口和关闭确认 |
| 隐藏 GBF 加载小人和文字 | [一份页面脚本](../../app/src/loading_display.js) 由共享库嵌入，执行时再次核对顶层及来源 | 三端各自接入菜单和文档生命周期。Windows 和 Linux 共用开关文件格式，macOS 保留预览版的本地存储格式 |
| 蓝色配色与布局 | [shell_model](shell_model.h) 提供配色、逻辑像素布局和文档代次 | Windows 和 Linux 共用蓝色配色。macOS 保留原生外观。各端自行处理窗口、DPI 和绘制 |
| 双窗 | [双窗尺寸与状态](../../app/src/dual_pane_model.h) 和 [工作区锚点](../../app/src/pane_geometry.h) | Windows 和 Linux 复用创建顺序门禁，macOS 和 Linux 复用视口分割。实际窗口变更仍由宿主完成 |
| 代理、书签与汉化 | [情景选择格式](../../app/src/proxy_preference_model.h)、[固定资产清单](../../app/src/scripts/script_groups.json)、[脚本生成器](../../app/tools/user_script_package.py) | Windows 动态注册，macOS 静态注册。Linux 使用有限的原生代理和页面脚本，关闭扩展，跨域翻译能力有限 |
| 游戏快捷键 | [绑定与队列](../../app/src/game_shortcuts.h)、[只读探测](../../app/src/character_shortcuts.js) 和 [契约检查](../../app/checks/character_shortcuts_contract.h) | Windows 使用 SendInput，Linux 实验使用 XTest。macOS 编译共享逻辑，尚未提供原生派发 |
| 技能 CD、网络观察、静态缓存 | [冷却解析](../../app/src/skill_cooldown_model.h)、[抓取会话](../../app/src/capture_session.h)、[静态缓存策略](../../app/src/static_cache_policy.h) | CEF 两端复用 [浏览器适配](cef/) 与 [POSIX 文件、后台队列和 IPC](posix/)。原生 JSON、存储目录、悬浮条和 WebView2 回调保留在宿主 |
| 版本更新 | [版本和源码摘要](../../app/portable/desktop.py) | Windows 继续通过现有安装器核验和升级。Linux 和 macOS 菜单仅打开项目发布页，未实现自动下载安装 |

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

[Linux 工作流](../../.github/workflows/linux.yml) 独立运行共享库与 Linux 构建工具的离线测试。需要检查 POSIX 适配和锁定的 CEF 头文件时，手动选择 `native_checks`。该工作流不作为 Windows 构建或 macOS 预览发布的前置条件。Ubuntu 检查无法覆盖 CachyOS 桌面、GPU 和沙箱验收。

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
