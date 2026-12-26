# StarryFish 三端共享开发

Windows、Linux 和 macOS 在同一份检出中开发。三个宿主都编译 [starryfish_policy](../../app/portable/CMakeLists.txt)，版本取自根目录 [VERSION](../../VERSION)。共享改动随同一个提交进入各端下次构建。已有安装仍需各平台提供可用的升级包。

## 在哪里改功能

| 范围 | 共同实现 | 宿主保留的职责 |
|---|---|---|
| 地址栏、标签顺序、浏览器快捷键、GBF 会话历史 | [browser_policy](browser_policy.h)、[图标标签](../../app/src/icon_tab_model.h)、[游戏导航](../../app/src/game_navigation.h) | WebView2 或 CEF 的导航权限、平台按键转换、窗口和关闭确认 |
| 隐藏 GBF 加载小人和文字 | [一份页面脚本](../../app/src/loading_display.js) 由共享库嵌入，执行时再次核对顶层及来源 | 三端各自接入菜单和文档生命周期。Windows 和 Linux 共用开关文件格式，macOS 保留预览版的本地存储格式 |
| 蓝色配色与布局 | [shell_model](shell_model.h) 提供配色、逻辑像素布局和文档代次 | Windows 和 Linux 共用蓝色配色。macOS 保留原生外观。各端自行处理窗口、DPI 和绘制 |
| 代理偏好、书签、汉化、技能 CD | [可移植模型](../../app/src/)、[固定脚本清单](../../app/src/scripts/script_groups.json)、[打包逻辑](../../app/tools/user_script_package.py) | Windows 和 macOS 已接入相关模型。Windows 动态注册，macOS 使用静态清单。Linux 尚未接入这些功能，维持禁用扩展的限制 |
| 版本更新 | [版本和源码摘要](../../app/portable/desktop.py) | Windows 继续通过现有安装器核验和升级。Linux 和 macOS 菜单仅打开项目发布页，未实现自动下载安装 |

共享库使用标准 C++17，编译单元写入 [sources.txt](../../app/portable/sources.txt)。Windows 的 [gbrowser_core](../../app/CMakeLists.txt) 仍然链接 Windows 系统库。Linux 和 macOS 只从它的子目录引入可移植目标。文件、系统权限、代理提交、加密和浏览器对象保留在宿主。各系统的资料目录独立，未增加账号、凭据或资料同步。

修改一个跨平台功能时，先把纯逻辑和输入边界放入共享库，在 [共享测试](../../app/checks/desktop.cpp) 加用例。以加载画面为例，调整选择器只改一次 JS，修改交互入口则需要检查各平台菜单。新增需要浏览器权限的能力时，各宿主必须从实际顶层 frame 确认来源及文档代次。Linux 的 `DocumentEpoch` 目前用于丢弃失效回调，未提供通用网页消息桥。

## 在仓库根目录检查

需要 Python 3.11+、CMake 3.21+ 和本机 C++17 工具链。页面脚本检查还需要 Node.js。

```sh
python -B app/portable/build.py identity
python -B app/portable/build.py test
node hosts/webview2/checks/loading_display.cjs
python -B hosts/linux/build.py test --portable
```

[三端工作流](../../.github/workflows/desktop.yml) 在 Windows、Ubuntu 和 macOS 上分别编译共享库、核对同一份输入、运行 C++、Python 和脚本检查。Windows 正式流程与 macOS 预览发布依赖这组检查。浏览器宿主须另按 [Windows](../../handover/DEVELOPMENT.md)、[CachyOS](../linux/README.md) 和 [Apple Silicon](../macos/PREVIEW.md) 的说明构建。Ubuntu 上的共享测试不能代替 CachyOS 桌面、GPU 或沙箱验收。

## 核对三端是否编入同一份共享代码

每个宿主的 `build.py verify` 在本机验证已有产物。三份通过验证的 `build-receipt.json` 可保存在不同位置，在同一源码版本下运行下面的命令，参数指向各自的记录。

```sh
python -B app/portable/build.py compare --windows hosts/webview2/.build/build-receipt.json --linux hosts/linux/.build/build-receipt.json --macos hosts/macos/.build/build-receipt.json
```

命令比较 `desktop.version` 和 `desktop.shared_sha256`，同时逐个核对三份原生输入清单中的共享文件摘要。摘要覆盖版本、库源码、嵌入的加载脚本、构建定义和测试，保守计入相关目录的头文件。命令还会单独核对 Windows 和 macOS 的共享扩展脚本、固定资源与生成逻辑。缺少任一宿主、文件不符或版本过期都会失败。这一步只验证共享输入一致性，无法证明系统集成、游戏表现或安装升级已经通过验收。
