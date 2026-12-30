# Project Vitra · 琉境

Vitra 是一个面向 Windows 11 的桌面增强项目。首个日用版的目标是提供一条悬浮应用栏（Dock），让用户启动应用、切换窗口、自由调节玻璃材质，同时保留熟悉的系统任务栏。

**开发状态**　v0.1 已进入 B 阶段。Vitra Glass Demo 可在合成网格上拖动和缩放玻璃面板，切换清透、磨砂和纯色。当前版本不采集桌面。

## 先验证一块玻璃

登录 GitHub，打开 [Windows glass 构建记录](https://github.com/linkingoscar/Project-Vitra/actions/workflows/windows.yml)，选择最近成功的 `main` 构建。在 **Artifacts** 中直接下载 `VitraGlassDemo.exe`，或下载带有校验和及说明的 **VitraGlassDemo-win-x64** 压缩包。这是未签名的 Windows 11 x64 体验版。详见[操作说明](DEMO.md)。

在曲线与网格的交点上来回移动玻璃，观察边缘折射。切到磨砂后，面板下的细线变模糊，中央标记保持清晰。玻璃层使用 DirectComposition，底层画布只在面板有效区域内响应拖动，透明圆角与阴影不拦截输入。

## 云端构建与测试

发往 `main` 的拉取请求和合并后的提交都会触发检查，也可以手动运行工作流。云端使用 Visual Studio 2022、Windows SDK、CMake、Python 和 fxc，静态链接 MSVC 运行库。[C 与 Rust 接口](abi/) 目前只验证声明和内存布局。

在 **MSVC x64 / WARP → Verify offscreen pixels and demo behavior** 中查看折射、色散、模糊、拖动取景、缩放与窗口交互结果。WARP 离屏合成的预览图和便携包分别保存 14 天。显卡性能、实际屏幕合成效果和多屏 DPI 切换仍需实机验证。

渲染子集来自 [Atrium Desktop 的固定提交](https://github.com/wynter-yaxley/atrium-desktop/tree/faf3d9ed193ee2be855d8cd949109300a7730557)，保留[原始 MIT 许可](third-party/atrium/LICENSE)。`verify.py` 逐一核对[文件清单](third-party/atrium.json)中的 Git 对象编号。日志适配、构建规则和测试独立维护，构建无需下载完整上游项目。

## v0.1 里程碑

| 阶段 | 验收条件 |
| --- | --- |
| M1　工程准备 | 在干净的工作目录中完成构建，能够重复运行测试。 |
| M2　离屏渲染 | 用合成图案验证折射、磨砂、透明边缘和背景变化检测。 |
| M3　窗口交互 | 使用合成网格验证窗口拖动、缩放、纯色后备和透明区域点击穿透。 |
| M4　实时采集 | 用户同意后才采集。面板静止时背景持续更新，画面不出现自身重影。 |
| M5　材质调节 | 可实时切换清透、磨砂和纯色，取消预览后恢复原设置。 |
| M6　恢复与性能 | 采集失效后两秒内清除旧帧并切到纯色。记录空闲开销、动画帧间隔和恢复结果。 |

## 开发约定

围绕单个可验证的改动建立分支，通过 Pull Request 记录目的、测试结果和未覆盖的场景。合并前核对第三方代码的来源与许可。仅在通过对应验收后发布版本。

## 隐私与退出

背景画面仅在本机内存中处理。进入演示模式后停止采集，只有用户手动退出该模式后才能重新启用。关闭 Vitra 后，用户可以继续使用 Windows 原生桌面。
