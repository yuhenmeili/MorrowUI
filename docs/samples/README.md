# Samples 文档索引

本文档目录为 `samples/` 下每个 demo 提供一份使用介绍与相关组件说明，便于快速查找示例入口、运行方式和组件定位。

## 目录约定

- 源码目录：`samples/`
- 文档目录：`docs/samples/`
- 命名规则：`samples/<DemoName>.cpp` 一一对应 `docs/samples/<DemoName>.md`（编译目标名 = 文件名）
- 新旧 Demo 的合并映射见 [DEMO_MERGE_PROPOSAL.md](../design/DEMO_MERGE_PROPOSAL.md) 第 10 节

## Demo 一览

| Demo | 说明                            | 主要组件 | 文档 |
| --- |-------------------------------| --- | --- |
| `AnimationEffectsDemo` | 动画组件全家桶：锚点缩放、弹跳、制动踏板、流光、图集帧动画 | `MRAnchorPointScale`、`MRBounce`、`MRBrakePedal`、`MRFlowingLight`、`MRFrameAnimation`、`Tween` | [AnimationEffectsDemo.md](AnimationEffectsDemo.md) |
| `BackblurDemo` | Kawase 共享背景模糊（S1）：分段渲染、共享模糊链、按需区域刷新、tint 降级与运行中开关 | `BackdropBlur`、`BackdropBlurManager` | [BackblurDemo.md](BackblurDemo.md) |
| `ControlsDemo` | 交互控件全家桶：按钮、选择、菜单、数值输入与布局辅助    | `MRButton`、`MRTextureButton`、`MRCheckBox`、`MRToggle`、`MRRadioButton`、`MRSpinBox` | [ControlsDemo.md](ControlsDemo.md) |
| `DebugDemo` | 调试设施：批渲染统计验收、帧数限制、按需渲染、F3 overlay、场景 dump（信号/按钮/headless） | `EngineOptions`、`batchStatistics`、`SceneDumper` | [DebugDemo.md](DebugDemo.md) |
| `GLTFDemo` | GLTF/GLB 3D 模型加载与交互           | `MR3DSceneView`、`Scene3DAsyncLoader`、`OrbitController` | [GLTFDemo.md](GLTFDemo.md) |
| `GearsDemo` | 换挡特效全家桶：光圈、展开、高光、选中点          | `MRGearsIris`、`MRGearsOpening`、`MRGearsShine`、`MRGearsSelect` | [GearsDemo.md](GearsDemo.md) |
| `IBLPrecomputeDemo` | IBL 贴图预计算工具（命令行，无窗口）          | `IBLPrecompute` | [IBLPrecomputeDemo.md](IBLPrecomputeDemo.md) |
| `ImageDemo` | Image 六卡片展示：圆角、UV 裁剪、合批动画、阴影、图集区域、程序化纹理 | `MRImage`、`Shadow`、`TextureAtlas`、`Texture::setTextureData` | [ImageDemo.md](ImageDemo.md) |
| `ListNavigationDemo` | 列表选择、树形展开与长列表滚动               | `MRItemList`、`MRTree`、`MRScrollContainer` | [ListNavigationDemo.md](ListNavigationDemo.md) |
| `MultiScreenDemo` | QNX 双屏多屏渲染开关：Mirror 镜像与 Independent 独立 | `ScreenRenderMode`、`EngineOptions::extraWindowInfos`、`Window::setVisible` | [MultiScreenDemo.md](MultiScreenDemo.md) |
| `PMemoryDemo` | QNX 下 PMEM/OES 纹理零拷贝接入        | `Texture(OES)`、`MRImage`、`global_tools::loadPmemData` | [PMemoryDemo.md](PMemoryDemo.md) |
| `Particles2DDemo` | CPU / GPU 两种 2D 粒子系统对比        | `MRCPUParticles2D`、`MRGPUParticles2D` | [Particles2DDemo.md](Particles2DDemo.md) |
| `RangeControlsDemo` | 滑杆与进度条：联动、纵向、Tween 循环、反向填充    | `MRSlider`、`MRProgressBar`、`Tween` | [RangeControlsDemo.md](RangeControlsDemo.md) |
| `SceneEffectsDemo` | 视差背景、全局色调调制、Tooltip、Dialog    | `MRParallaxBackground`、`MRCanvasModulate`、`MRTooltip`、`MRDialog` | [SceneEffectsDemo.md](SceneEffectsDemo.md) |
| `TextDemo` | 文本输入（多行/单行/密码）、Label 对齐、富文本   | `MRTextEdit`、`MRLineEdit`、`MRLabel`、`MRRichTextLabel` | [TextDemo.md](TextDemo.md) |
| `VideoStreamPlayerDemo` | 视频流播放：内存帧源、播放控制、倍速、事件回显       | `MRVideoStreamPlayer` | [VideoStreamPlayerDemo.md](VideoStreamPlayerDemo.md) |

## 通用运行方式

在工程根目录完成 CMake 配置后，按目标名单独编译并运行某个 demo：

```bash
cmake --build build --target <DemoName> --parallel 8
./build/<DemoName>.exe
```

构建后 assets 会自动拷贝到可执行文件目录（POST_BUILD），demo 默认使用
`assets/fonts/MorrowSansCN1.1-Regular.otf`（`PMemoryDemo` 除外）。

## 适合怎么查

- 想找基础 UI：先看 `ImageDemo`、`TextDemo`、`ControlsDemo`
- 想找时间轴/动效：先看 `AnimationEffectsDemo`
- 想找仪表/点阵特效：看 `GearsDemo`
- 想找列表/导航：看 `ListNavigationDemo`
- 想找 3D 能力：看 `GLTFDemo` 与 `IBLPrecomputeDemo`
- 想找视频/流媒体：看 `VideoStreamPlayerDemo`、`PMemoryDemo`
- 想找调试/性能观测：看 `DebugDemo`
- 想找平台特性：看 `PMemoryDemo`、`MultiScreenDemo`
