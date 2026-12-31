# Project Vitra · 琉境

Vitra 是一个面向 Windows 11 的桌面增强项目。首个日用版的目标是提供一条悬浮应用栏（Dock），让用户启动应用、切换窗口、自由调节玻璃材质，同时保留熟悉的系统任务栏。

**开发状态**　v0.1 已进入 E5 阶段。玻璃 Dock 支持连续放大、左键轮换同一应用的多个窗口、右键按标题选窗。V 菜单可开启自动隐藏或仅在前台窗口最大化时隐藏。收起会停止采集，唤回后先显示纯色。

项目采用 [AGPL-3.0-only](LICENSE)。上游代码分别保留[原许可和署名](NOTICES.md)。每次 Windows 构建同时提供对应的 `Project-Vitra-source.zip`，包含构建脚本、源码、许可和文件清单。便携包中的 `SOURCE.txt` 标明构建提交。

## 体验 Windows 版本

登录 GitHub，打开 [Windows glass 构建记录](https://github.com/linkingoscar/Project-Vitra/actions/workflows/windows.yml)，选择最近成功的 `main` 构建。在 **Artifacts** 中下载对应的单文件 EXE，或带校验和及说明的同名 win-x64 压缩包。三个版本均为未签名的 Windows 11 x64 体验版。

- [玻璃应用栏 VitraDock.exe](DOCK.md)　从右侧 V 菜单添加程序或快捷方式，也可右键固定运行中的应用。点击图标启动应用或选择窗口，拖动调整固定顺序。拒绝采集后仍可使用。
- [桌面版 VitraGlass.exe](DESKTOP.md)　拖动面板经过文字和视频，滚轮缩放，双击切换清透和磨砂，右键停止采集。拒绝授权时仍可使用纯色面板。
- [网格演示版 VitraGlassDemo.exe](DEMO.md)　使用程序生成的曲线与网格，保留独立演示窗口，不链接桌面采集模块。

## 云端构建与测试

发往 `main` 的拉取请求和合并后的提交都会触发检查，也可以手动运行工作流。云端先从当前提交生成源码包，解压到独立目录，再从该目录校验、编译和测试。使用 Visual Studio 2022、Windows SDK、CMake、Python 和 fxc 构建原生静态库，再由 Cargo 链接桌面版单文件 EXE。MSVC 运行库静态链接。

在 **Link Rust controller and run workspace tests** 中查看 [控制策略](crates/vitra-core)、[宿主封装](crates/vitra-sys)和[主程序](crates/vitra-app)的测试结果。[C 与 Rust 接口](abi/) 只传递按值复制的命令和事件。宿主会拒绝过期的恢复请求，允许高优先级撤权抢占材质提交。只有原生线程退出后才能销毁句柄。桌面纹理始终由渲染线程持有。

在 **MSVC x64 / WARP → Verify synthetic frames and window behavior without desktop capture** 中查看折射、模糊、缓存重裁与交互结果。桌面版在 CI 中只运行纯色模式。另一个只链接合成帧源的测试程序验证授权、窗口合成、停采和失效回退。WGC 集成测试只允许采集测试进程自己的红蓝色块窗口。便携包和网格预览保存 14 天。真实主屏取景、防重影、显卡性能和多屏 DPI 切换需要实机验证。

Dock 的原生测试包括布局与动画（`dock.layout`）、异步图标与缓存淘汰（`dock.icons`）、窗口分组与激活（`dock.catalog`）。`dock.profile` 在 125% 缩放下使用四个系统图标绘制 96 帧，检查预热后没有重复转换，并记录绘制耗时和窗口枚举均值。计时只供回归对照，未计入桌面采集和屏幕呈现。

E3 的 `dock.events` 用受控子进程验证 WinEvent 监听与全屏判断。`dock.drop` 注册两个窗口的 OLE 拖放目标，用内存数据对象验证投放。`dock.tray` 模拟通知区域回调和 Explorer 重启。`dock.menu` 检查长列表导航、滚动和菜单位置。合成 Dock 通过会话消息模拟锁屏和重连，检查停采、隐藏与恢复。

## E4 模块与 E5 接入进度

以下代码已纳入 [Rust 核心库](crates/vitra-core/src) 或 [C++ 头文件库](native/modules)。E5 使用 MacDock 的放大曲线、组内轮换和显隐策略，使用 Lume 的高精度动画时钟。跨进程归组和托盘整理尚未启用。

图标动画按需启动，指针事件合并到下一帧，像素不变时跳过重绘。窗口轮换只跨接口传递带版本的窗口编号，原生宿主在切换前复核身份。显隐策略复用现有状态检查，过期的收起指令会被丢弃。`dock.layout` 检查不同缩放比例和帧间隔下的命中与收敛，`dock.profile` 记录绘制及缓存指标。`dock.cycle` 使用三个受控窗口，`dock.window` 使用合成指针检查收起、唤回和设置保存，两项都在完整测试后额外重复四次。

| 上游 | 提取范围 |
| --- | --- |
| MacDock | 组内窗口轮换、启动器归组候选、显隐与工作区条带、背景变化区域判定、连续放大与快速滑过补偿 |
| Atrium Desktop | 连续放大曲线、触控手势、采集裁剪边界 |
| Seelen UI | 矩形插值与重定位、托盘图标标识、排序和折叠偏好 |
| Lume Desktop | 弹簧、灵动岛形状、组件吸附、弹窗边界与屏幕边缘判断 |
| ZenDesktop | 组件定位、角点缩放、资源计数与刷新间隔 |

[E4 来源清单](third-party/modules.json) 区分原样复制和局部适配。`verify.py` 离线核对清单指纹、原文件、许可及适配路径。Rust 单元测试与 `modules.motion`、`modules.lume`、`modules.zen` 使用受控输入，不修改工作区、不注册 AppBar、不访问其他程序的托盘。构建不依赖本地参考仓库。

## 已用于渲染器和 Dock 的 Atrium 源码

玻璃渲染保留 [Atrium Desktop 原有版本](https://github.com/wynter-yaxley/atrium-desktop/tree/faf3d9ed193ee2be855d8cd949109300a7730557)。Dock 共享其中的 `motion.h`，从[另一固定版本](https://github.com/wynter-yaxley/atrium-desktop/tree/8fda9ca385d057d7ec5875beffcb4621e05ae43d)引入工作区定位、图标像素和缓存模块，并适配只读窗口识别与对话框选择逻辑。两份源码保留同一份 [MIT 许可](third-party/atrium/LICENSE)。

E2 继续从同一 Dock 版本适配开始菜单与 AppsFolder 索引、快捷方式读取、启动参数处理、打包应用激活和图标提取。应用目录仅提供候选项，用户确认后才保存启动信息。云测用临时快捷方式和受控子进程检查目标变更、参数区分、图标与多实例分组。

E3 从同一版本引入列表滚动、显示器边界判断、拖放接口和通知区域协议，适配窗口监听、全屏过滤、投放处理和托盘注册。拖入的路径继续交给 E2 校验及确认，锁屏、断开会话和休眠时停止监听。

`verify.py` 离线核对[渲染清单](third-party/atrium.json)和 [Dock 清单](third-party/atrium-dock.json)、原样引入的文件及许可证。局部适配在清单中单独记录来源和目标文件，构建无需下载完整上游项目。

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

玻璃应用栏和桌面版均在用户同意且排除自身窗口后才采集主显示器。画面只在本机内存中处理。Dock 从 V 菜单停止采集，桌面面板可右键或按空格键停采。再次启用需重新同意。工具不会更改任务栏、开机启动项或显卡偏好设置。
