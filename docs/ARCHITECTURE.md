# MorrowUI 架构说明

## 1. 文档范围

本文描述 MorrowUI 的目标定位、当前核心架构、运行时数据流、线程边界和资源所有权。后续优化方向、性能路线与决策标准见 `road_map/` 目录。

本文只保留：

- 当前有效的架构说明；
- 必须长期遵守的架构约束。

本文不记录历史实施过程、已完成任务、阶段验收结果和已废弃方案。

---

## 2. 项目定位

MorrowUI 是面向嵌入式设备、桌面应用和 3D 人机界面的轻量高性能 GUI 渲染引擎。

项目采用**保留式 UI 模型**，而不是立即模式：

- Widget、Component、Material、Mesh 等对象可跨帧存在；
- 应用通过修改对象状态更新界面；
- 引擎逐帧遍历需要更新和绘制的对象；
- 渲染阶段直接收集可渲染项并编码 GPU 命令。

项目在性能目标上参考 ImGui 的简单和直接，但不复制其立即模式 API。MorrowUI 的核心目标是：

1. 保持架构轻量；
2. 缩短 Widget 状态到 GPU Draw 的路径；
3. 降低每帧分配、复制和间接访问；
4. 支持高效的 2D 与 3D GUI 混合；
5. 支持单线程和渲染线程两种提交模式；
6. 保持 Windows、Linux 与 QNX 等平台的可移植性；
7. 避免为当前需求提前引入复杂资源框架、快照系统或通用 RenderGraph。

交付形态为静态库：对外唯一公共面是 `include/morrow/` 头目录 + `morrow` 库，
GL/EGL/GLFW 与全部实现头对标准集成不可达；对外契约与集成方式见
`docs/INTEGRATION.md`。

### 2.1 非目标

当前阶段不以构建通用大型 3D 引擎为目标，不优先引入：

- 通用资源注册与资源状态中心；
- 与资源对象分离的通用上传调度层；
- Widget 和渲染提交之间的完整状态副本；
- ECS Render World 镜像；
- 通用 RenderGraph 编译器；
- 跨 API 的复杂资源驻留和虚拟化系统；
- 面向超大开放世界的场景流式加载框架。

只有当实际功能或性能数据证明现有模型无法满足需求时，才增加新的抽象层。

---

## 3. 架构原则

### 3.1 短渲染路径

核心路径保持为：

```text
Widget / Component 状态
        ↓
组件 update / lateUpdate
        ↓
BatchManager 收集 RenderItem
        ↓
BatchBuilder 构建批次
        ↓
Material / Mesh / Transform 直接提交
        ↓
RenderDeviceProxy 编码命令
        ↓
GLRenderDevice 执行
```

不在 Widget 与渲染提交之间复制完整场景状态，也不维护另一套渲染世界。

### 3.2 保留式对象，逐帧直接收集

Widget 树和 Component 是长期存在的业务对象。

每帧渲染时，组件直接将当前可渲染状态提交给 `BatchManager`。`RenderItem` 保存渲染所需对象引用和轻量状态，不建立额外快照对象。

### 3.3 数据局部性优先

高频路径优先使用：

- 连续数组；
- 紧凑 POD 数据；
- 对象池和复用缓冲；
- 预分配 CommandBuffer；
- 缓存后的整数 ID 和 Hash；
- 一次遍历完成收集与分类。

避免在每个 RenderItem 上重复构造字符串、哈希容器和临时智能指针。

### 3.4 需求驱动抽象

抽象必须解决当前存在的问题。

如果简单的直接对象引用、显式生命周期和命令提交可以解决问题，则不引入全局注册表、通用句柄系统或多阶段状态机。

### 3.5 正确性优先于错误合批

UI 默认保持稳定绘制顺序。透明元素、裁剪、Stencil、RenderTarget 和 3D 深度关系不能因为减少 Draw Call 而改变。

只有在顺序可交换或实例可安全合并时才扩大批次。

---

## 4. 分层架构

```text
Application / Samples（公共集成）
        │  仅依赖 include/morrow 公共面（零 GL/EGL/GLFW，门禁 M1/M2/M3）
        ▼
公共 API（include/morrow/）
  Engine / EngineEvents / UIWidget / Scene2D
  elements（MR* 控件 / 特效 / 媒体）/ layout
  Material(具名 shader) / Texture / atlas / effects(BackdropBlur)
  helpers(Tween, Scene3DAsyncLoader) / scene3d(IBLPrecompute)
  相机 / 诊断(BatchStatistics, SceneDumper)
        │  实现头全部 PRIVATE include，对标准集成不可达
        ▼
UI
  Widget / UIWidget / Scene2D / Elements / Layout
  Component / ComponentManager
  Transform / MeshFilter / MeshRenderer
        │
        ▼
Core
  Engine / FrameState
  BatchManager / BatchBuilder
  Camera / Managers
        │
        ▼
Renderer
  Material / Mesh / Texture / 具名内置 Shader
  VertexArray / UBO / SSBO
  RenderDeviceProxy / CommandBuffer / RenderingThread
  GLRenderDevice
        │
        ▼
Platform
  Platform / Window / InputProvider
  WGL / EGL
        │
        ▼
OpenGL / OpenGL ES / Window System
```

（editor 是仓库内开发工具，经评审豁免直接使用实现私有头，不构成集成样板。）

### 4.1 目录职责

| 目录 | 职责 |
|---|---|
| `include/morrow/` | 对外唯一公共 API 面；入口清单由 `cmake/morrow_public_entries.cmake` 冻结（M3 门禁） |
| `src/core/` | Engine 实现、相机、合批、公共管理器和运行时服务 |
| `src/ui/` | Widget 树、Component、控件、布局、交互、特效和 3D UI 元素 |
| `src/renderer/` | GPU 抽象、材质、纹理、具名内置 shader、Buffer、命令编码和渲染线程 |
| `src/platform/` | 窗口、图形上下文、输入、Present 和平台生命周期 |
| `src/loader/` | 资源文件加载（png/jpg、Basis/KTX2、图集等） |
| `src/gltf/` | GLTF/GLB 加载、场景构建和动画 |
| `src/fonts/` | 字体、文本布局和字形资源（内部能力；公共文字面 = 控件 + `Engine::addFonts`） |
| `src/math/` | 向量、矩阵、四元数和几何运算（`morrow_math` 目标，GL-free 产品头） |
| `src/utils/` | 日志与通用工具（`morrow_utils` 目标） |
| `src/debug/` | 运行时调试显示和性能统计 |
| `src/extern/` | 第三方代码统一收口（stb、nlohmann、tinygltf、basis_universal、vendor GL/GLFW 头） |
| `samples/` | 集成示例和功能验证入口（仅 include 公共面） |
| `editor/` | 仓库内编辑器工具（评审豁免使用实现私有头） |
| `tools/` | 构建辅助脚本（shader 内嵌、图集生成等） |

### 4.2 依赖方向

主要依赖方向为：

```text
Application
    → include/morrow 公共面
    → UI / Core 实现
    → Renderer abstraction
    → RenderDeviceProxy
    → GLRenderDevice
    → Platform graphics context
```

基本约束：

- 业务代码只依赖 `include/morrow` 公共头；实现目录对标准集成不可达（门禁
  M1/M2/M3，见 `docs/INTEGRATION.md`）；
- UI 不直接调用 OpenGL；
- Platform 不承载 Widget 业务和合批规则；
- `BatchBuilder` 不依赖 GPU Context；
- OpenGL 调用只出现在拥有图形上下文的线程；
- 上层通过 `RenderDevice` 接口提交 GPU 操作。

---

## 5. Engine 与帧循环

`Engine` 是运行时入口，负责：

- 平台初始化；
- FrameState 更新；
- 输入、动画和 Widget 更新编排；
- 渲染提交；
- 帧后回调；
- Present 和退出。

Engine 对外面位于 `include/morrow/Engine.h`：`EngineOptions`（窗口、线程模式、
按需渲染、目标帧率（缺省不限帧）、调试覆盖层、场景 dump 目录与信号开关、渲染设备配置
`RenderDeviceOptions`，以及启动成本项——默认字体跳过/异步预读、字形图集
初始尺寸、背景模糊启动档位）、`EngineEvents`（`onFrameBegin`/`onBeforePresent`/
`onFrameEnd`/`onRawKeyboardInput`/`onFramebufferSizeChanged`）与清屏色、剪贴板、光标、
字体注册（`addFonts`）、背景模糊运行档位与刷新统计、调试覆盖层开关、场景 dump
（`writeSceneDump` / `requestSceneDump`）等运行时 API；
实现成员以前向声明隐藏，Window/Platform 类型不出公共面（单窗口假设）。

主帧循环为：

```text
updateFrameState
    ↓
Platform::beginFrame
    ↓
Platform::dispatchEvents
    ↓
request-render gate
    ↓
MainThreadDispatcher::drain
    ↓
EngineEvents::onFrameBegin
    ↓
TweenManager::update
    ↓
Platform::beginRenderPass
    ↓
Platform::updateWidgets
    ↓
Platform::lateUpdateWidgets
    ↓
Platform::commitRenderPass
    ↓
Debug / Platform::endFrame / one-shot frame callbacks
    ↓
EngineEvents::onFrameEnd
    ↓
FPSController::sleep（EngineOptions::targetFPS > 0 时把帧间隔补足到目标；
缺省 0 = 不限帧，直接返回）
```

`MainThreadDispatcher` 是 worker 到 Engine 主线程的一次性任务队列。任意线程可
`post()`，Engine 只在 request-render gate 通过后 drain；post 会通过
`RenderingThread::requestRender()` 合并渲染请求并唤醒平台事件等待。本次 drain
期间新增的任务固定留到下一次 drain，Engine 退出时停止接收并清空 pending task。

`FrameState::callAfterTouched` 和 `callAfterRender` 继续保留。它们描述当前帧内
特定阶段的一次性回调，不承担跨线程任务交接。

### 5.1 输入阶段

输入处理发生在 Widget 更新之前：

```text
InputProvider
    → InputEventsManager
    → Platform::resolveInputTargets
    → Widget::dispatchTouchEvent
    → Interaction Component
```

`Platform::resolveInputTargets` 在派发前把每个事件的屏幕像素坐标（左上原点、
Y 向下）统一转换为世界系（中心原点、Y 向上），并完成命中测试、把目标写入
`event.target`。控件与监听器拿到的坐标与 `UIWidget::getWorldSpaceAABB()` 同系，
无需再做换算；渲染裁剪（scissor）等屏幕像素消费者继续使用
`getScreenSpaceAABB()`。

事件导致的状态修改可以在同一帧进入 update、lateUpdate 和渲染提交。

### 5.2 UI 事件

UI 事件分为两层：

```text
Interaction / EventDispatcher
    -> TouchEventType 原始输入路由
    -> EventConnection 管理监听生命周期

Widget semantic events
    -> Button clicked、value changed、selection changed 等组件语义
    -> Observable 一对多广播
```

`EventDispatcher::addEventListener()` 返回 RAII `EventConnection`。连接析构或显式
`disconnect()` 后自动移除；派发期间新增、断开或清空同类型监听均遵循
`Observable` 的安全派发规则。

组件对外通知不再使用一对一 `setOnXCallback()`。例如：

```cpp
auto clickConnection =
    button->events().onClicked.connect(
        [](BaseButton& source) {
            // ...
        });
```

调用方必须保存 Connection，使其生命周期覆盖监听周期。派生按钮的领域事件使用
独立聚合入口，例如 `selectionEvents()` 和 `menuEvents()`；内部行为扩展仍使用
`onActivated()` 等 virtual hook。

### 5.3 更新阶段

更新分为两个阶段：

```text
update
    → 本地状态、动画、布局和普通组件逻辑

lateUpdate
    → 依赖其他组件更新结果的变换、几何和渲染收集
```

`MeshRenderer` 等渲染组件在合适阶段向当前窗口的 `BatchManager` 提交可渲染对象。

### 5.4 提交阶段

`Window::commitRenderPass()` 调用 `BatchManager::renderBatches()`，完成：

1. 检查当前可渲染列表；
2. 构建或复用批次结构；
3. 选择 SSBO 或标准绘制路径；
4. 应用 Material、Mesh 和 Transform；
5. 向 `RenderDeviceProxy` 编码 GPU 命令。

### 5.5 FrameState

`FrameState` 是当前帧的轻量运行上下文，包含：

- frame number 和 delta time；
- 2D/3D Camera；
- InputEventsManager；
- 当前 BatchManager；
- SSBOManager；
- 2D/3D 渲染上下文；
- draw call、batch 和 FPS 统计；
- 帧末回调。

`FrameState` 不拥有 Widget、Material、Mesh 或 GPU 资源的生命周期。

---

## 6. UI 模型

### 6.1 Widget 树

`Widget` 是保留式 UI 树节点，负责：

- parent / children；
- 可见性；
- display layer；
- Component 集合；
- 更新遍历；
- 输入命中和事件派发。

2D UI 树根是 `Scene2D`——引擎 Window 持有的轻量 UIWidget 子类，经
`Engine::getScene2D()` 对外；Window 自身不参与 UI 树。应用通过创建 Widget、
挂载 Component 和修改对象属性构建界面，不需要每帧由业务代码重新声明。

### 6.2 Component

Widget 的功能通过 Component 组合，主要包括：

- `Transform`：局部变换和世界变换；
- `MeshFilter`：几何数据；
- `MeshRenderer`：材质、绘制状态和渲染收集；
- `MeshRenderer3D`：3D 几何提交；
- `Interaction`：输入交互；
- `Shadow`：投影（复用属主几何，underlay 通道，见 7.7）；
- `BackdropBlur`：毛玻璃背景模糊（共享 Kawase 链，见 7.8）；
- 布局容器（Center / Margin / HBox / VBox / Grid / Split / Tab）与 `MR*`
  控件组件（按钮、滑杆、进度条、列表、树、滚动容器、文本输入、菜单、弹窗等）；
- 媒体与动效组件：`MRVideoStreamPlayer`、`MRFrameAnimation`、
  `MRCPUParticles2D` / `MRGPUParticles2D`、`MRFlowingLight`、`MRBounce`、
  `MRGears*` 等特效组件（见 6.6）。

Component 之间通过明确的数据依赖协作，避免把所有逻辑集中到 Widget 基类。

### 6.3 状态更新

Widget、Component、Material、Mesh 和 Texture 是可变的保留式对象。

状态修改应满足：

- 业务修改发生在主线程；
- 同一帧内先完成状态更新，再编码 GPU 命令；
- 已写入 CommandBuffer 的数据不能依赖短生命周期临时内存；
- 多线程渲染时，命令 payload 必须拥有执行前所需的数据。

### 6.4 可见性与 Dirty

保留式 UI 需要通过 Dirty 标记避免无意义工作。

Dirty 类型应围绕实际成本划分，例如：

```text
LayoutDirty
TransformDirty
GeometryDirty
MaterialDirty
VisibilityDirty
ChildrenDirty
```

Dirty 用于跳过不必要的布局、矩阵计算、几何更新和 GPU 数据上传，但不引入完整渲染快照。

### 6.5 文本与字体

公共文字面 = 文本控件（`MRLabel` / `MRRichTextLabel` / `MRTextEdit` /
`MRLineEdit`）+ `Engine::addFonts(FontInfo)`；字体加载与字形管理是引擎内部
能力（FontManager 以 pimpl 隐藏实现），不进入公共 API。

文本渲染基于运行时生成的 SDF 字形图集（固定 1024² 分页，见
docs/design/FONT_ATLAS_PAGING_ASYNC_PROPOSAL.md）：

```text
addFonts 注册 ttf/otf
    → stb_truetype 光栅化（参考字号 44px，每字形一次；工线程执行）
    → 每字体一组 1024² R8 图集页（BitmapEdt 距离变换，可选 stbtt_GetGlyphSDF）
    → 主线程只做度量与装箱；字形几何 / UV 请求时即确定（Pending → Ready）
    → 页纹理被绑定时惰性子区域上传（每页每帧 ≤ 1 次，无新增零命令）
    → MRLabel 布局后按 FontSSBOLayout 逐字形实例提交
      （font shader 及 shadow 变体；顶点携带页号，跨页单 draw）
```

约束与配套：

- 目标字号在 shader 内按距离场缩放，任意字号不再重新光栅化；
- 字形生成在工线程（`EngineOptions::fontGlyphThreads`，默认 2；0 = 同步
  模式）；冷启动头几帧文字逐步补齐，可用 `FontManager::prewarmGlyphs`
  预生成首屏文案；
- 图集固定分页按需增页（不扩容、不重建已有字形）；8 页用满后按存活
  Label 引用计数回收；`fontAtlasInitialSize` 已废弃不再生效；
- `skipDefaultFont` / `asyncFontPreload` 控制默认字体（约 8.4MB）的启动成本；
- 运行统计经 `Engine::getFontStatistics()` 只读暴露（请求/命中/就绪/失败、
  页与回收、上传量），调试覆盖层（F3）同步显示。

### 6.6 动画与效果组件

- **Tween**：`helpers/Tween.h` 提供数值补间（`create` / `setEase` /
  `setLoop` / `onUpdate` / `onComplete`，Linear 与 Quad/Cubic 的
  In·Out·InOut 缓动），`TweenManager` 由帧循环统一驱动（见第 5 节）。
- **图集帧动画**：`MRFrameAnimation` 基于 `atlas/Animation` 播放图集帧序列
  （NORMAL / LOOP / PINGPONG / RANDOM 等 PlayMode）。
- **Shader 特效组件**：`MRFlowingLight`（流光）、`MRBounce`（弹跳）、
  `MRBrakePedal`（制动踏板）、`MRGearsIris/Opening/Select/Shine`（档位特效）、
  `MRAnchorPointScale`（锚点缩放）、`MRCanvasModulate`（全局色调调制）、
  `MRParallax2D` / `MRParallaxBackground`（视差）。特效组件统一沿用
  "复用属主几何 + 组件自持特效材质"模式（与 Shadow、BackdropBlur 一致），
  经 `BatchManager` 正常提交，不绕过合批管线。
- **2D 粒子**：`MRCPUParticles2D`（CPU 模拟，动态网格重传）与
  `MRGPUParticles2D`（静态种子网格 + 顶点着色器轨迹，CPU 只推进时间）。

---

## 7. 渲染收集与合批

### 7.1 RenderItem

`RenderItem` 是当前帧合批输入，直接引用：

- Material；
- MeshFilter；
- Transform；
- BatchCompatibilityKey；
- display layer；
- insertion index；
- 用于判断变化的 revision。

其目标是作为轻量的帧内绘制描述，不承担独立资源所有权模型。

### 7.2 BatchManager

`BatchManager` 负责：

- 接收组件提交的 RenderItem；
- 保存当前帧可渲染列表；
- 判断批次结构是否需要重建；
- 调用 `BatchBuilder`；
- 选择渲染路径；
- 执行批次绘制；
- 记录批次统计；
- 帧末清理并复用容量。

每个 Window 持有自己的 BatchManager，避免不同窗口之间隐式共享绘制状态。

### 7.3 BatchBuilder

`BatchBuilder` 是纯 CPU 批次构建器，不创建 GPU 资源，也不依赖 Window、FrameState 或 RenderingThread。

输入：

```text
连续 RenderItem 列表
```

输出：

```text
BatchGroup 列表
+ 断批原因
```

这种边界便于：

- 单元测试；
- 独立优化批次算法；
- 对比不同排序和合并策略；
- 保持 GPU 提交代码简单。

### 7.4 BatchCompatibilityKey

批次兼容条件包括：

- Shader 和 Shader Variant；
- Texture 集合；
- Blend 状态；
- Double-sided / Cull 状态；
- Material 状态；
- Primitive Topology；
- Vertex Layout；
- RenderTarget；
- Clip / Stencil；
- SSBO Layout。

Key 相同只表示 GPU 状态兼容，不表示元素一定可以越过其他元素重排。

### 7.5 绘制顺序

2D UI 默认保持 painter's order：

```text
A → B → A
```

不能仅因为两个 A 使用相同材质就跨越 B 合并。

`displayLayer` 和 `insertionIndex` 共同形成稳定顺序。透明、Clip、Stencil、RenderTarget 和具有重叠关系的元素默认不可重排。

### 7.6 SSBO 与标准路径

渲染提交分为：

- SSBO 路径：批量提交实例数据，减少状态切换和 Draw Call；
- 标准路径：按普通 Uniform、VBO 和纹理接口提交；
- 安全回退路径：无法正确实例化的对象保持顺序逐项绘制。

SSBO 路径按控件族维护实例布局（Button、ButtonNinePatch、Image、NinePatchImage、Font、ProgressBar、
TextureButton、Bounce、DefaultColor、DefaultImage 等 layout），shader 名称
决定实例数据布局与提交方式；新增可实例化控件时同步扩展对应 layout，字段
归位判定见不变量 22（参数绑定护栏对未登记参数限流告警）。

实例数据由设备级共享实例 arena 承载（`GLRenderDevice` 持有一个持久映射 SSBO，
`SSBOManager` 只管 CPU staging 与区间分配；`RenderBatch` 不再持有 GPU 缓冲）：

- 一次 `renderBatches` 提交对应 arena 的一个分段（提交开始由
  `SSBOManager::beginSubmission` 重置游标、推进提交纪元；所有 SSBO 批按
  `GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT` 对齐顺序排入 CPU staging，一次
  `updateSSBOArena` 写入当前分段）；批次只记录 `ssboArenaOffset/size`。
- 每个 SSBO 批绘制前经 `bindSSBOArenaRange` 发 `glBindBufferRange` 绑定该批
  区间（GLSL `instances[0]` 即区间起点，shader 与 144B 布局不变）；同一次提交
  内 backdrop 多区域 + 屏幕路径重复绘制不再重填/重传，只重绑区间。
- arena 常驻 3 个分段，每段独立 fence；写入某段前等待该段上一次提交的完成
  （稳态 3 次提交前已 signal，零阻塞）。提交末尾由 `BatchManager::renderBatches`
  经 `RenderDeviceProxy` 调 `GLRenderDevice::endSSBOArenaSubmission()` 对当前
  分段落 fence 并推进分段索引；fence 粒度与批次数无关。多窗口 Independent
  模式下每个窗口的 `renderBatches` 各占一个提交分段，互不覆盖。
- 缓冲对象数、fence 数、上传命令数均与批次数解耦为 O(1)/提交；arena 容量
  按提交高水位增长（`glBufferStorage` 重建并记录 recreate）。桌面 GL ≥ 4.4 与
  QNX（ES 3.2 目标）均为核心 API，无回退路径；创建/重建、段等待、超时与
  绑定拒绝计数在设备析构时汇总输出（不变量 13/20）。关停阶段 2 经
  `releaseSSBOArena()`（设备存活时入队删除命令）释放 arena 缓冲与 fence。
- 顶点源码声明 `#pragma morrow instanced_quad` 的矩形/圆角/九宫格/渐变类
  shader 走**共享单位四边形 + 硬件实例化**：设备持有一份共享单位四边形 VAO
  （位置在属性 0，UV 同时供属性 2/3），`glDrawElementsInstanced(instanceCount)`
  的顶点着色器以 `gl_InstanceID` 直接索引当前 arena 绑定区间，并按实例
  `displaySize` 还原局部坐标；网格 UV 矩形经 layout 的 `MeshUVRect` 字段进实例
  槽，非实例化路径忽略该字段。非矩形/自定义网格、文本字形网格及其余 shader
  继续走合并 VBO + `a_batch` 路径；批兼容键携带 `instancedQuad` 标记，两种
  路径自动分批互不混批。
- 实例填充（R-1）：材质按 (layout 名, 参数名集合修订号) 在材质对象上缓存解析
  计划（指向参数值节点的稳定指针 + 字段偏移），填充循环直接读取，不再逐实例
  做参数名构造/哈希 map 查找；参数名新增/删除或布局变化时重建计划并执行
  参数绑定护栏（不变量 22）。

所有路径必须产生一致的视觉结果。性能优化不能改变材质、变换、透明度和绘制顺序语义。

### 7.7 Underlay（底层渲染项）

部分效果（如阴影）必须在所属对象之前绘制，才能被主对象正确覆盖。`BatchManager` 通过 underlay 机制保证这类底层渲染项的绘制顺序：

- 组件通过 `addRenderable(material, meshFilter, transform, /*underlay=*/true)` 提交底层渲染项；
- `BatchManager` 将底层项与普通项分容器收集（`m_underlayRenderables` / `m_renderables`），合批时**先构建并先绘制底层项批次**，再处理普通项；
- 底层项仍参与合批（相同 shader/状态的底层项可合并）、增量合批比对与批次统计，不脱离通用渲染管线。

典型应用：`Shadow` 组件复用原始对象的 `MeshFilter` 与 `MeshRenderer`，以 `shadow` shader 和阴影材质提交一个 underlay 渲染项；几何偏移在 `shadow.vert` 内通过 `u_shadowOffset` 完成（对象空间平移），无需 CPU 修改世界矩阵。因此阴影：

- 不会绕过 `BatchManager` 直接绘制，draw call 与批次受统一管理；
- 保证先于原对象绘制，半透明阴影被主对象正确覆盖；
- 与原对象使用不同 shader，合批 key 自动隔离，不会与普通 UI 混批。

### 7.8 背景模糊（毛玻璃）

毛玻璃由 `BackdropBlur` 组件 + `BackdropBlurManager` 共享模糊链实现。它是分段绘制，不是全局后处理：

- **组件 opt-in**：`BackdropBlur` 挂在面板 Widget 上，update 阶段把属主世界
  矩阵、尺寸、圆角和 tint 提交给共享管理器；面板本体保持透明背景，模糊面片
  即面板背景。关闭（全局 Off 或本面板半径 0）时组件降级为 tint 半透明面板，
  复用属主几何走普通通道（与 Shadow 同款），模糊子系统零成本。
- **半径分级量化**：≤12px → L0（轻）、≤40px → L1（中）、>40px → L2（重）；
  `setBlurLevel(0..2)` 用整数层级 + 小数双层混合支持半径动画——层级固定、
  链不变，只动画采样混合因子。
- **分段渲染**：分段边界取本帧全部模糊面片的最小 `displayLayer`。屏幕永远按
  "无模糊路径"直绘，模糊是屏幕内容的按需缓存（设计与实施记录见
  [design/BACKDROP_BLUR_VIDEO_DECOUPLING_PROPOSAL.md](design/BACKDROP_BLUR_VIDEO_DECOUPLING_PROPOSAL.md)）：

  ```text
  （判脏时）与刷新区域相交的边界以下批次 → ½ 分辨率 backdrop RT（按区域 scissor）
  （判脏时）降采样 + Kawase 迭代 → L0/L1/L2 模糊链（算到本帧所需的最大层级）
  （每帧）边界以下批次直绘屏幕
          → 按（层级， clipRect）分组合并绘制模糊面片（每层级 ≤1 次 draw）
          → 绘制边界以上普通批次
  ```

  模糊源只包含边界以下内容：模糊面板之间不会互相出现在对方的模糊背景里，
  既有 painter's order 语义不变。边界以下的内容每帧照常直绘屏幕（玻璃之下的
  视频流不会被模糊缓存冻结）。`MR3DSceneView` 的画面在 update 阶段直绘屏幕，
  不进模糊源。
- **脏签名缓存**：签名分两路。结构签名覆盖批次结构 / Transform / Material /
  Mesh 版本，任何一项变化即重算；内容签名只收纹理内容修订号，且只计入落在
  玻璃影响区内的项——玻璃之外的视频换帧不触发重算。判脏时也只渲染各面片按
  层级外扩余量后归并出的刷新区域（上限 8 块），不画整屏。刷新统计经
  `Engine::getBackdropBlurStats` 读取，`Engine::invalidateBackdropBlur` 强制
  下一帧重算。
- **档位与资源**：`EngineOptions::backdropBlur`（Off / Standard / LowCost）
  选择基准链（Standard：1/2、1/4、1/8；LowCost：1/4、1/8、1/16 分辨率），
  backdrop RT 固定 ½ 分辨率、只作链的模糊源。运行时经 `Engine::setBackdropBlurQuality` / `setBackdropBlurEnabled` 切换
  （懒重建）；RT 链按窗口尺寸懒分配，释放经渲染命令流执行（fence 安全）。

---

## 8. GPU 资源模型

### 8.1 直接所有权

GPU 资源由对应的高层对象或专用管理器直接持有：

| 资源 | 主要所有者 |
|---|---|
| Texture2D | Texture |
| GPUProgram | Material（具名内置 shader） |
| VBO / VertexArray | Mesh / VertexArray |
| UBO | UniformBuffer 或对应渲染上下文 |
| SSBO | GLRenderDevice（设备级共享实例 arena；SSBOManager 只持 CPU staging） |
| RenderTarget | OffscreenRenderTarget |

对象通过 `RenderDevice` 接口创建、更新、绑定和删除 GPU 资源。接口以整数句柄
（`Hw*`，实现层的 `src/renderer/ResourceHandle.h`）为不透明身份，GL 后端在
图形上下文线程用 `ResourceRegistry` 维护句柄 → 本地对象映射；句柄类型不进
公共面（M1 门禁含 `Hw*` 禁用词），引擎内部转交点为 `MaterialInternal` /
`TextureInternal`（评估文档 5.7）。

资源生命周期保持显式：`ResourceRegistry` 只是后端内部的句柄映射表，不承担
跨模块资源状态中心的职责，公共资源对象不暴露句柄语义，也不建立第二套资源
身份和状态。

RenderTarget 绑定是栈式作用域：`bindRenderTarget` 压入 {上一级 RT，绑定前
viewport}，`unbindRenderTarget` 先做 MSAA resolve 再弹出并按层恢复（栈空
等价回默认帧缓冲）；bind / unbind 须成对，代理在帧末自检栈空、未配对则
回卷默认帧缓冲。离屏 RT 创建期间的完整性检查恢复栈顶而非固定回 FBO 0。

### 8.2 Texture

Texture 是声明式 CPU 状态 + 惰性 GPU 上传：

- `setImageUrl`：文件路径加载（png/jpg 走 stb）；
- `setImageBuffer`：内存编码缓冲一次构造（png/jpg/Basis/KTX2 按魔数嗅探，
  首次渲染前解码）；
- `setTextureData`：原始像素（RGBA 等）直接构造；
- `setOESTextureData`：外部 OES 纹理（EGLImage，见 8.6）；
- Basis/KTX2 经 basis_universal 转码为硬件压缩格式（`MORROW_ENABLE_BASISU`
  可整体裁剪）；
- `onLoaded()` Observable 在解码完成后广播，`getRevision()` 供批次兼容判断；
- Texture2D 创建、上传状态、纹理绑定与 GPU 纹理销毁。

纹理更新直接编码到 RenderDeviceProxy。

在多线程模式下，上传命令执行前所需的像素数据必须满足以下条件之一：

- 由 `shared_ptr` 保持所有权；
- 复制到可复用上传缓冲；
- 由 CommandBuffer payload 明确持有。

应用还可经 `StaticAtlasManager` 注册静态图集（RGBA 像素 + 精灵表定义），
引擎懒创建共享 GPU 纹理，不内置任何硬编码图集数据。

### 8.3 Material 与 Shader

Material 负责：

- 具名内置 shader 选择（`setShader(name)`；GLSL 编译入口与二进制缓存是引擎
  内部能力，不进公共 API）；
- Texture 绑定；
- Blend、Cull 等状态；
- Vector、Float、Int、Matrix 和数组参数；
- 2D 与 3D 材质参数；
- 用于批次兼容判断的 revision 和 hash。

Material 在绘制时直接应用当前状态，不生成额外的材质状态副本。

### 8.4 Mesh 与 Buffer

Mesh 和 VertexArray 负责几何数据与 GPU Buffer。

CPU 几何数据变化时，通过 revision 或 Dirty 状态触发 VBO 更新。未变化的几何不应重复上传。

### 8.5 资源销毁

单线程模式下，GPU 对象可以在图形上下文线程直接销毁。

多线程模式下，删除操作必须编码为命令，由渲染线程按命令顺序执行。资源对象析构后，已提交命令仍需具备安全执行条件。

不使用资源注册表并不意味着忽略异步生命周期；生命周期安全由以下机制保证：

```text
明确对象所有权
+ CommandBuffer payload 所有权
+ 命令 FIFO 顺序
+ Fence 和回收队列
```

### 8.6 外部纹理与视频流

外部像素源经两条路径进入 UI：

- **OES 外部纹理**：`Texture::setOESTextureData` 注入 EGLImage，纹理标记为
  `ImageType::OES`；GL 端以 `GL_TEXTURE_EXTERNAL_OES` 绑定，图像生命周期由
  生产方（多媒体线程 / 共享缓冲）持有，引擎侧维护 fence 感知的图像映射
  （见 `design/OES_TEXTURE_FENCE_DESIGN.md`）。`MRImage` 检测到 OES 纹理
  时自动切换 `image_oes` shader。典型用途：QNX pmem 共享缓冲零拷贝直显
  （`global_tools::loadPmemData`，见 PMemoryDemo）。
- **视频流组件**：`MRVideoStreamPlayer` 面向 CPU 帧源——应用以
  `FrameProvider` 回调逐帧填充 RGBA，组件负责播放控制（play / pause / seek /
  倍速 / 循环）、`PlaybackState` 事件与帧纹理更新，内部经 `MRImage` 呈现。

OES / 视频流像素与普通上传数据遵循同一多线程规则（8.2、8.5）：命令执行前
所需数据必须由明确所有者保持到执行完成。

---

## 9. RenderDevice 与命令系统

### 9.1 RenderDevice

`RenderDevice` 是 GPU 操作抽象，由以下接口组成：

- `GPUBufferDevice`；
- `GPUTextureDevice`；
- `GPUShaderDevice`；
- `GPURenderPassDevice`。

主要能力包括：

- VBO、UBO 创建、更新、绑定和销毁，以及实例 arena（SSBO）的上传、区间绑定与提交结束；
- Texture 创建、上传、绑定和销毁；
- Shader 创建、使用、Uniform 设置和销毁；
- RenderTarget 创建、绑定和销毁；
- viewport、clear、blend、depth 和 cull；
- Fence 和同步。

### 9.2 RenderDeviceProxy

上层渲染代码调用 `RenderDeviceProxy`。

在单线程模式下，Proxy 可以在当前线程直接执行或使用相同接口完成提交。

在多线程模式下，Proxy 将调用编码到固定容量的 CommandBuffer：

```text
[Command Header | Aligned Payload]
```

渲染线程读取 CommandBuffer，并调用 `GLRenderDevice` 执行实际 OpenGL/OpenGL ES 操作。

### 9.3 CommandBuffer

CommandBuffer 应满足：

1. 固定或可控容量；
2. 对齐存储；
3. 尽量避免逐命令堆分配；
4. 非平凡 payload 正确构造和析构；
5. payload 不引用提前失效的栈内存；
6. 满载和溢出具有明确诊断；
7. 清空时正确释放命令持有的数据。

### 9.4 多线程模型

```text
主线程
  ├─ 输入与动画
  ├─ Widget / Component 更新
  ├─ 收集 RenderItem
  ├─ 构建 Batch
  ├─ 编码 CommandBuffer
  └─ 提交 frame slot
               │
               ▼
渲染线程
  ├─ 获取图形上下文
  ├─ 顺序执行 GPU 命令
  ├─ 插入 Fence
  ├─ 回收上传和 Buffer 数据
  └─ Present
```

CommandBuffer 使用环形 frame slot。主线程只有在写入速度超过渲染线程且环形缓冲区满时才等待。

### 9.5 数据回收

VBO、UBO、SSBO 和像素上传数据使用可复用缓冲或对象池。

SSBO 的 GPU 侧存储是设备持有的常驻持久映射环形分段 arena（见 7.6），不参与
逐帧分配与回收，按提交分段复用前等待该段 fence；CPU 侧 SSBOData staging 每次
提交从回收池取一块整帧缓冲，按 Fence 完成后归还。

回收时机按数据用途区分：

- CPU 数据仅被同步 OpenGL 调用读取时，可在命令执行后回收；
- 数据可能被 GPU 异步读取时，需要等待对应 Fence；
- SSBO 环形分段由每段独立 Fence 隔离，复用前等待；
- 资源删除命令必须在最后一次使用命令之后执行。

---

## 10. 2D 与 3D GUI

### 10.1 2D UI

2D UI 使用正交相机，主要渲染数据包括：

- Widget 世界变换；
- Mesh；
- Material；
- Texture；
- display layer；
- Blend / Clip / Stencil 状态。

2D 路径优先保证：

- 稳定绘制顺序；
- 低 Draw Call；
- 低 CPU 提交成本；
- 文本和图片高效渲染。

### 10.2 3D UI

3D GUI 使用透视相机和 `Scene3DPassContext`，包含：

- PerspectiveCamera；
- 3D RenderTarget；
- viewport；
- depth 和 cull；
- lighting；
- IBL；
- frame UBO；
- GLTF 场景和 3D Mesh。

`MR3DSceneView` 是 Widget 树中的 3D 视图入口，可将 3D 场景渲染到 Offscreen RenderTarget，再作为 UI 内容参与组合。

配套能力：

- `Scene3DAsyncLoader`：GLTF 场景后台加载，结果经主线程回调接管；
- `Scene3DNormalization`：按包围盒归一化 / 缩放适配视图；
- `GLTFAnimationController`：蒙皮与关键帧动画 Component；
- `IBLPrecompute::bake`：HDR 全景图离线烘焙 irradiance / specular mip 图集 /
  BRDF LUT（RGBm 编码），运行时经 `Scene3DIBLState` 进入 PBR 材质；
- `OrbitCamera` + `OrbitController`：轨道相机与拖拽 / 双指交互。

### 10.3 Offscreen 渲染

`OffscreenRenderTarget` 直接持有 RenderTarget 和颜色纹理。

典型流程：

```text
绑定 Offscreen RenderTarget
    → 设置 viewport / depth / cull
    → 绘制 3D 场景
    → 恢复主 RenderTarget
    → 在 2D UI 中使用颜色纹理
```

当前 Pass 模型保持显式调用和固定顺序，不引入通用 RenderGraph。

---

## 11. Platform、Window 与输入

### 11.1 Platform

Platform 定义跨平台生命周期：

```text
initialize
    → beginFrame
    → dispatchEvents
    → beginRenderPass
    → updateWidgets
    → lateUpdateWidgets
    → commitRenderPass
    → endFrame
    → terminate
```

平台实现包括：

| 平台 | 实现 |
|---|---|
| Windows / Linux 桌面 | GLFW（WGL 实现） |
| QNX | EGL / screen |

Platform 负责窗口系统、图形上下文和输入接入，不实现 UI 合批策略。

### 11.2 Window 与 Scene2D

Window 是引擎内部对象（公共面无 Window 类型，默认单窗口），承担：

- 平台窗口与图形上下文持有；
- 持有 `Scene2D` 作为 2D UI 树根（Window 不继承 UIWidget）；输入命中根、
  窗口尺寸到根 Transform 的同步经 Scene2D 完成；
- Widget 树更新入口；
- 当前窗口 BatchManager 所有者；
- framebuffer、viewport、clear 和 Present 协调。

窗口经 `EngineOptions::windowInfo`（公共 POD）配置；应用侧窗口能力（清屏色、
帧尺寸、剪贴板、光标形状）经 Engine 公共 API；原生窗口句柄只进不出
（不变量 17）。多窗口与嵌入式 Surface 留待需求出现时评估（见
`road_map/OPTIMIZATION_DIRECTIONS.md` 第 15 条）；届时每个
Window 应保持独立的 Widget 根、BatchManager、viewport、RenderTarget 状态和
输入目标范围。

### 11.3 输入捕获

Platform 根据当前 Widget 树解析命中目标，并维护 pointer capture。

输入系统与渲染系统共享 Widget 的可见性和几何状态，但不直接依赖 GPU 对象。

---

## 12. 所有权与线程边界

### 12.1 主要对象所有权

| 对象 | 所有者 / 生命周期 |
|---|---|
| Engine | Application |
| Platform / Window | Engine / Platform |
| Widget / Component | Widget 树 |
| Material / Mesh / Texture | UI 对象或资源管理器 |
| BatchManager | Window |
| RenderItem | BatchManager 帧内列表 |
| CommandBuffer | RenderDeviceProxy frame slot |
| GPU wrapper | 对应 Material、Mesh、Texture 或专用对象 |
| native GPU object | 图形上下文线程 |
| 上传 payload | 资源对象、共享 owner 或命令 payload |

### 12.2 主线程可写对象

主线程负责修改：

```text
Widget
Component
Transform
Material
Mesh
Texture CPU 状态
Layout / Animation / Interaction
```

### 12.3 渲染线程可执行对象

渲染线程负责：

```text
CommandBuffer
GLRenderDevice
native GPU object
Fence
Present
```

### 12.4 跨线程规则

1. 主线程不能在渲染线程执行命令时修改命令 payload；
2. 命令不能引用提前失效的栈变量；
3. 原始指针数据若不能保证生命周期，必须复制或附带 owner；
4. GPU wrapper 的删除必须通过渲染命令进入图形上下文线程；
5. Widget 和 Component 不由渲染线程遍历或修改；
6. 多线程模式下不得绕过 RenderDeviceProxy 直接调用 GLRenderDevice。

---

## 13. 运行时服务

当前公共服务包括：

| 服务 | 职责 |
|---|---|
| RenderingThread / RenderDeviceProxy | 渲染线程与命令编码（见 9） |
| MainThreadDispatcher | worker → 主线程一次性任务队列（见 5） |
| TextureManager | name → Texture 注册表（主线程） |
| FontManager | 字体与字形图集（内部能力，见 6.5） |
| SSBOManager | 实例 arena 打包/偏移分配、提交上传与参数绑定护栏；GPU 缓冲归设备（见 7.6） |
| BackdropBlurManager | 共享 Kawase 背景模糊链（见 7.8） |
| TweenManager | 补间动画驱动（见 6.6） |
| StaticAtlasManager | 应用注册的静态图集（见 8.2） |
| RenderBatchPool / RecyclePool 族 | 批次对象与上传 payload 的有界复用 |
| SceneDumper | 场景 dump：信号 / 公共 API 触发的 Widget 树 JSON 导出（诊断，见 13.1） |

`GlobalObject` 提供渲染线程等全局访问入口。

公共服务只应保存真正跨模块共享的长期对象，不应演变为任意状态的全局存储。

高频渲染路径应优先通过明确参数、Window 上下文或 FrameState 获取依赖，减少重复全局查询。

### 13.1 调试与诊断

- **调试覆盖层（F3）**：`DebugPlane` 显示 FPS 与 `BatchStatistics`
  （items / batches / draws、SSBO 与标准路径批次、缓存命中、断批原因
  `[L/M/G/O]`、模糊面片与绘制统计），懒创建，经
  `MORROW_ENABLE_DEBUG_OVERLAY` 可整体编译移除。
- **场景 dump（SceneDumper）**：触发后遍历各窗口 Scene2D Widget 树，把每个
  Widget 的类型/名称/显隐（自身+继承）/displayLayer/变换（位置、大小、缩放、
  旋转四元数+欧拉角）/世界位置/AABB/alpha/组件列表（类型+enabled）/控件详情
  （文本、选中态、进度值等）写成 JSON，文件名带时间戳+帧号落盘。触发通道：
  外部触发文件（`EngineOptions::sceneDumpTriggerEnabled` 默认开启的主循环轮询，
  每帧检查 `<sceneDumpDirectory>/trigger` 与 `/trigger-<pid>`，`touch` 即
  触发、命中即删除，延迟 ≤1 帧；选用文件而非 SIGUSR1 信号——信号处置是
  进程级的，会覆盖宿主已有 handler 或被宿主反向覆盖，且 QNX 无 SA_RESTART，
  多实例车机环境稳定性优先）、`Engine::requestSceneDump()`（线程安全，供应用自有 IPC）、
  `Engine::writeSceneDump(dir)`（主线程直接执行，demo 按钮走此通道）。
  输出目录经 `EngineOptions::sceneDumpDirectory` 配置，未配置时按平台取默认
  （QNX: `/var/data/scene_dump`，桌面: 当前目录下 `scene_dump/`）；不设编译门控——关闭时
  每帧只有一次 bool 判断，一次性遍历不建立常驻场景快照（不变量 2）。
- **合批统计验收**：`BatchStatistics` 与断批原因枚举（DisplayLayer /
  MaterialState / Geometry / OrderBarrier）是合批回归的验收面；DebugDemo
  演示 `--report-json` / `--frames` / `--request-render` 无头验收。
- **SSBO 参数绑定护栏**：合并 SSBO 批填充时检测材质中未被 layout 绑定表
  消费的参数（该路径只消费绑定表字段与纹理，未登记参数静默丢弃，见不变量
  22），按 (layout, 参数) 限流 LOG_W（`SSBOManager::validateBatchParamBindings`）。
- 固定容量缓冲（CommandBuffer、RecyclePool）必须输出峰值与溢出诊断
  （不变量 13、20）。

---

## 14. 架构不变量

以下约束应长期保持：

1. 项目采用保留式 Widget 树，不转为每帧重建全部 UI 的立即模式；
2. Widget 到 GPU 提交之间保持短路径，不建立完整场景快照副本；
3. OpenGL/OpenGL ES 只能在拥有图形上下文的线程执行；
4. 多线程模式下所有 GPU 操作通过 RenderDeviceProxy 编码；
5. 已编码命令不能引用可能提前失效的数据；
6. CPU 几何和纹理数据未变化时不得重复上传；
7. UI 默认保持 painter's order；
8. 批次兼容不等于允许跨元素重排；
9. 透明、Clip、Stencil、Depth 和 RenderTarget 语义不能因合批改变；
10. 高频路径避免无界堆分配、字符串比较和全局锁；
11. GPU 资源生命周期由明确对象所有权和命令顺序管理；
12. 新增抽象必须由可测量的问题驱动；
13. 固定容量缓冲区必须提供峰值、溢出和失败诊断；
14. 单线程与多线程路径应保持一致的渲染结果；
15. 公共 API 头（`include/morrow/`）不得出现 GL/EGL/GLFW/glad 的类型、头文件、宏与
    平台宏分支；GL 后端仅 `renderer/device/` 与 `platform/` 实现可见（门禁 M1/M2，
    `design/PUBLIC_API_ENCAPSULATION_PROPOSAL.md` §8）；
16. `gl*` 调用只允许存在于 `GLRenderDevice`、`GlResourceObjects`、
    `ShaderBinaryCache` 及其等价私有实现内；
17. 原生窗口句柄只进不出：经 `WindowInfo` 注入，引擎不回吐可强转的窗口/表面句柄；
18. 对外 shader 入口仅具名内置 shader（`Material::setShader` + 参数接口）；GLSL 源码
    注入与自定义几何提交是引擎内部能力，不进入公共 API；废弃 `Shader` 类不得复活
    为公开 API；
19. 公共头路径是独立的产品面：目录只允许产品域词汇，src/ 内部重构永不映射到公共
    路径；公共头只放声明（薄头厚 cpp）；API 演进遵循"只加不改 + 语义化版本 +
    废弃两版本缓冲"（`docs/INTEGRATION.md`）；
20. 可复用缓冲与对象池必须有界：设置 idle 上限与峰值诊断，多 MB 级 payload 池
    （像素上传、模糊 VBO 等）单独收紧，禁止无界增长的回收池；
21. 背景模糊是分段绘制而非全局后处理：模糊源仅包含分段边界以下内容，分段与
    面片绘制不得改变既有 painter's order 和 displayLayer 语义。
22. 能以实例槽表达的控件参数（颜色、进度、状态位、动画相位等随控件实例变化的量）
    必须经 SSBO layout 绑定表进实例槽（color0/color1/geomAttr/stateAttr/extraAttr），
    不得进入材质状态 hash、mesh 顶点或新 shader 变体；批内恒定的量（AA 带宽、
    texel size 等）不占实例槽。SSBO 合批路径只消费绑定表字段与纹理，未登记参数
    会被静默丢弃；合并批填充时的参数绑定护栏按 (layout, 参数) 限流告警（LOG_W）。
23. 设备层之外的 GPU 删除只经 `GPUResourceDomain` 出口：设备存活时转发设备
    （单线程直通 / 多线程入队），关停后计数丢弃并告警；资源类析构不得直接经
    全局服务取设备发删除（`design/GPU_RESOURCE_LIFECYCLE_PROPOSAL.md` §3）。
24. 引擎关停走显式五阶段协议（停帧 → 释放资源所有者 → sync → 关停审计 →
    拆设备与上下文）；资源所有者（窗口 UI 树 / 批次池 / 静态图集 / 内建资源 /
    模糊链 / 字体 / 纹理管理器）必须在设备拆除前释放，进程级缓存不得持有
    GPU 对象；同进程重建引擎是被禁止的场景，构造时报确定性错误。
