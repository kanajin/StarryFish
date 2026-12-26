# Windows 和 macOS 模型视口

在 StarryFish 中打开主游戏标签，使用单游戏窗布局并停靠太郎面板。在「菜单 → 功能」勾选「允许模型后台操作主游戏窗」。这个开关仅在当前进程生效。其他程序可以完全盖住 StarryFish。最小化期间，模型接口会返回视图不可用。关闭开关会结束当前输入并恢复浏览器缩放和布局。

macOS 从「显示 → 功能」开启并确认授权。模型只能通过同一系统用户的本地套接字访问。启用期间该用户下的其他程序也能读取两块画面并操作主游戏窗。切换页面、最小化、进入双窗、弹出登录窗或退出会使会话失效，确认画面后再开启。macOS 不使用系统鼠标，不要求屏幕录制或辅助功能权限。

## 读取标准图像

在装有 Pillow 的 64 位 Python 环境运行下面的命令。客户端自动选择已启用模型模式的窗口。同一桌面应只启用一个目标窗口。

```powershell
python starryfish_background.py frame.png
```

浏览器将主游戏和太郎分别按固定视口渲染，合成一张 1504 × 1980 的 RGB 图。画布保留现有练习模型使用的布局。左上角为原点，主游戏区域从 (1, 2) 开始，宽 853、高 1978。太郎区域从 (863, 62) 开始，宽 570、高 1918。区域以外填黑。窗口大小、屏幕位置和系统鼠标位置均不参与坐标转换。

## 接入模型

```python
from starryfish_background import BackgroundGame

game = BackgroundGame()
try:
    frame = game.capture()
    # policy 返回相对于标准画布左上角的游戏坐标。
    xy = policy(frame)
    game.click(xy)
finally:
    game.close()
```

每次操作前调用 `capture()` 获取新帧。短按使用 `click((x, y))`，长按使用 `gesture((x, y), 毫秒)`，刷新主游戏页使用 `refresh()`。太郎面板只提供图像。页面切换、退出模型模式或获取图像失败时，客户端抛出异常，执行器可据此停止。

macOS 使用进程专属的 Unix 套接字。可向 BackgroundGame 传入主浏览器 PID 选择特定进程。每帧只允许一次操作，凭证在 15 秒后失效，长按上限 2000 毫秒。刷新会结束当前页面的授权。

Windows 接口 `StarryFish.ModelInput.v2` 在本机 Windows 桌面会话中通信。另一台设备需要同版 StarryFish、相应的游戏与太郎组件，以及模型所需的权重和推理环境。
