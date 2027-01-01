<h1 align="center">Project Vitra · 琉境</h1>

<p align="center">
  为 Windows 11 打造的开源桌面增强工具。用玻璃 Dock 切换应用，从顶栏打开控制中心，按自己的习惯摆放桌面组件。
</p>

<p align="center">
  <a href="https://github.com/linkingoscar/Project-Vitra/actions/workflows/windows.yml?query=branch%3Amain"><strong>下载体验版</strong></a>
  &nbsp; · &nbsp; <a href="DOCK.md">使用指南</a>
  &nbsp; · &nbsp; <a href="https://github.com/linkingoscar/Project-Vitra/issues">反馈问题</a>
</p>

![琉境桌面布局示意图，顶栏位于屏幕上方，左侧放置时钟，玻璃 Dock 悬浮在底部](docs/desktop.svg)

<p align="center"><sub>桌面布局示意图 · 当前实时玻璃效果用于 Dock，顶栏和组件使用主题配色。</sub></p>

## 认识琉境

**让 Dock 融入壁纸。** 开启实时玻璃后，试着把一个窗口拖到 Dock 后面。你会看到窗口的颜色透过玻璃，轮廓在边缘弯折。你可以切换清透和磨砂，微调模糊、折射和圆角，也可以让 Dock 靠边自动收起。

**快速切到想要的窗口。** 同一个应用开了好几个窗口？你可以连续点击图标轮换窗口，按标题挑选，或在设置中开启悬停预览，直接点选缩略图。

**少翻几层菜单。** 把常用应用拖进 Dock 固定，在启动台里给其他应用分组。把「下载」加入文件夹堆栈，就能从 Dock 逐层浏览。搜索框还能算数和换算单位，试试输入 `1 小时转分钟`。

**按自己的习惯布置每块屏幕。** 你可以把 Dock 放在主屏底部，在副屏左侧再放一条。点顶栏时间展开月历，把它固定在桌面上，再用布局编辑器调整大小、吸附对齐、锁定位置。

## 开始体验

琉境目前提供 **Windows 11 x64** 便携体验版，无需安装或管理员权限，程序尚未签名。我们还在打磨多屏切换、任务栏兼容性和高分辨率下的动画流畅度。

1. 登录 GitHub，打开 [Windows 构建列表](https://github.com/linkingoscar/Project-Vitra/actions/workflows/windows.yml?query=branch%3Amain)，选择最近一次带绿色对勾的记录。
2. 在页面底部的 **Artifacts** 下载 **`VitraDock-win-x64`**，解压后运行 **`VitraDock.exe`**。
3. 点击 Dock 末端的 **V** 选择玻璃效果。聚焦 Dock 后，按 **F2** 调整外观，按 **F8** 打开控制中心，在「组件中心」添加第一个时钟。

**只想看看玻璃效果？** 同一页面还提供两个独立的小工具。

- [网格演示版](DEMO.md) `VitraGlassDemo-win-x64` 使用程序生成的背景，不采集桌面，也不改动任务栏。
- [悬浮玻璃面板](DESKTOP.md) `VitraGlass-win-x64` 可以在主屏上拖动和缩放，方便对比文字、照片和视频透过玻璃时的效果。

## Windows 任务栏会怎样？

首次使用默认选择**沉浸模式**。琉境会等系统托盘、各屏 Dock 和负责恢复任务栏的守护进程就绪，再临时隐藏 Windows 任务栏。你可以在 **控制中心 → 系统集成** 查看或切换模式。

| 模式 | Windows 任务栏 |
| --- | --- |
| **沉浸** | 运行期间隐藏，需要操作系统托盘时临时显示 |
| **融合** | 使用 Windows 自动隐藏，移到屏幕边缘即可唤出 |
| **共存** | 保留原有设置，与琉境 Dock 一起使用 |

正常退出时，琉境会恢复原设置。异常退出时，独立守护进程会尝试恢复。不同版本的 Windows 仍可能有兼容性差异。

想找回任务栏，随时在主屏选择 **V → 立即恢复 Windows 任务栏**。如果界面无响应，可运行 `VitraDock.exe --restore-taskbar`。

## 实时玻璃与隐私

**不开启桌面采集，也能使用沉浸模式。** Dock 默认使用纯色背景。开启实时玻璃需要你同意采集 **Dock 所在显示器的完整画面**。画面只在本机内存中处理，不保存、不上传。

准备共享屏幕时，聚焦 Dock 后按 **F4** 进入演示模式。如果启用了多屏独立 Dock，请在主屏确认各屏都已停止采集。退出演示后保持纯色，按 **F5** 可以重新授权。

## 开源与致谢

琉境采用 [AGPL-3.0-only](LICENSE) 许可。每次构建都提供对应的 `Project-Vitra-source.zip`。

感谢 [Atrium Desktop](https://github.com/wynter-yaxley/atrium-desktop)、[Lume Desktop](https://github.com/HloongDev/Lumedesktop)、[MacDock](https://github.com/Yuniuy/MacDock)、[Seelen UI](https://github.com/eythaann/Seelen-UI) 和 [ZenDesktop](https://github.com/Liset999/ZenDesktop) 的开发者。琉境在玻璃渲染、窗口管理、交互动效和组件布局中复用或借鉴了这些项目的工作。详见[第三方许可与署名](NOTICES.md)。
