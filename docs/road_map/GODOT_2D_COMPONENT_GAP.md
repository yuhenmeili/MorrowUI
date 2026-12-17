# MorrowUI 相比 Godot 2D 组件的缺口分析

## 1. 文档目的

对照 Godot 的 2D 组件体系，梳理 MorrowUI 当前缺失的通用控件，并按 HMI/车机场景的价值给出优先级，作为后续组件开发的路标。

本文不是实现任务清单；每个组件落地前仍需单独设计（shader、SSBO 布局、事件模型）。

## 2. 前提

Godot 的 2D 组件分两大类：

- **Node2D**：2D 场景节点（Sprite、Polygon、Particle、物理体等）；
- **Control**：UI 控件（Label、Button、ProgressBar、容器等）。

MorrowUI 本质是 HMI/UI 引擎，因此本文**以 Control 为主**，Node2D 只挑与 UI 绘制相关的部分；纯物理/碰撞/TileMap 等游戏向节点单独归为一类，默认不在范围内。

## 3. 结论摘要

初版按价值排序的优先清单（环形进度、进度条、九宫格缩放、滑杆、单行输入）中，除**环形/径向进度**外均已落地，当前状态见第 5 节。仍缺失的组件：

1. **环形/径向进度**（对应 Godot 的 `TextureProgressBar` 径向填充，而非不存在的 `ProgressRing` 节点）—— 仪表盘、电量环、车速环；
2. **Line2D / Path2D + PathFollow2D**（可选级）—— 表盘刻度线、指针沿弧线摆动。

## 4. 现有组件对照

| MorrowUI | Godot 对应 |
|---|---|---|
| MRLabel | Label |
| MRRichTextLabel | RichTextLabel |
| MRTextEdit | TextEdit（多行） |
| MRButton / MRTextureButton | Button / TextureButton |
| MRImage | TextureRect |
| MRColor | ColorRect |
| MRFrameAnimation | AnimatedSprite2D |
| HBox/VBox/Grid/Center/MarginContainer | 同名容器 |
| MR3DSceneView | SubViewport + 3D |
| Shadow / Tween / Interaction | — |

## 5. 缺失清单

表中“已完成”表示组件代码、sample 和基础行为测试已经落地；“未完成”表示仍处于缺口状态。

### 5.1 刚需级（车机 UI 基本都会用到）

| 状态 | 组件 | 说明 |
|---|---|---|
| 未完成 | 环形/径向进度 | 仪表盘、电量圈、车速环。Godot 无独立 `ProgressRing` 节点，见第 6 节 |
| 已完成 | 进度条 | 线性进度（音量、亮度、加载），对应 `MRProgressBar` |
| 已完成 | NinePatchRect（9-slice） | 并入 `MRImage`（原 `MRNinePatch` 独立控件已移除）：`setPatchMargins` / `setPatchAxisMode` / `setPatchDrawCenter`，shader 侧 UV 重映射，支持拉伸 / 平铺 / 整数平铺与中心区开关；编辑器 Image 节点 `inset` 属性（见 [NINE_PATCH_TEXTURE_PROPOSAL](NINE_PATCH_TEXTURE_PROPOSAL.md)） |
| 已完成 | Slider / HSlider / VSlider | 滑杆（Range 基类），音量、座椅、空调调节，对应 `MRSlider` |
| 已完成 | LineEdit（单行输入） | 对应 `MRLineEdit`，支持 placeholder、密码模式、最大长度和单行回车提交；`MRTextEdit` 已完善多行文本输入、换行、光标移动和删除编辑 |

### 5.2 建议级（完善交互会用到）

| 状态 | 组件 | 说明 |
|---|---|---|
| 已完成 | CheckBox / CheckButton、RadioButton、Toggle 按钮 | 开关、多选、单选，对应 `MRCheckBox`、`MRCheckButton`、`MRRadioButton`、`MRToggle` |
| 已完成 | OptionButton / PopupMenu / MenuButton | 下拉选择、菜单，对应 `MROptionButton`、`MRPopupMenu`、`MRMenuButton` |
| 已完成 | ScrollContainer + ScrollBar | 长列表滚动，对应 `MRScrollContainer`、`MRScrollBar`；支持滚轮、触摸拖动和滚动条拖拽 |
| 已完成 | SpinBox | 数值步进（时钟、温度设定），对应 `MRSpinBox`；支持范围、步长、小数位、前后缀和变化回调 |
| 已完成 | HSeparator / VSeparator / Spacer | 分隔线、弹性占位，对应 `MRHSeparator`、`MRVSeparator`、`MRSpacer`；HBox/VBox 支持按 flex 分配剩余空间 |

### 5.3 可选级（2D 绘制/特效）

| 状态 | 组件 | 说明 |
|---|---|---|
| 未完成 | Line2D | 折线/描边，表盘刻度线、指针外圈 |
| 未完成 | Path2D + PathFollow2D | 物体沿路径运动，指针沿弧线摆动 |
| 已完成 | GPUParticles2D / CPUParticles2D | 对应 `MRGPUParticles2D`、`MRCPUParticles2D`；支持发射区域、生命周期、速度、重力、尺寸、颜色渐变和加法混合 |
| 已完成 | CanvasModulate | 对应 `MRCanvasModulate`；使用乘法混合实现全局色调、调制强度和夜间模式一键变暗 |
| 已完成 | ParallaxBackground / Parallax2D | 对应 `MRParallaxBackground`、`MRParallax2D`；支持多层独立移动倍率和统一滚动偏移，见 `samples/SceneEffectsDemo.cpp` |
| 已完成 | Tooltip、Popup / PopupPanel / Window / Dialog | 对应 `MRTooltip`、`MRPopup`、`MRPopupPanel`、`MRWindow`、`MRDialog`；支持挂载、定位、显示/隐藏、标题、内容、关闭和确认/取消回调，见 `samples/SceneEffectsDemo.cpp`（Tooltip / Dialog）、`samples/ControlsDemo.cpp`（Popup / 菜单） |
| 已完成 | ItemList / Tree | 对应 `MRItemList`、`MRTree`；支持列表单选、滚轮滚动、树节点层级、展开/折叠和选中回调，见 `samples/ListNavigationDemo.cpp` |
| 已完成 | VideoStreamPlayer | 对应 `MRVideoStreamPlayer`；支持 RGBA 帧提供器、播放/暂停/停止、循环、倍速、按帧/按秒跳转和状态回调，见 `samples/VideoStreamPlayerDemo.cpp` |

### 5.4 基本可跳过（游戏向，UI 引擎一般不需要）

物理/碰撞（`StaticBody2D / RigidBody2D / CharacterBody2D / Area2D / CollisionShape2D / RayCast2D / Joint2D`）、`TileMap / TileMapLayer`、`Camera2D`、`NavigationRegion2D`、`AudioStreamPlayer2D`。

## 6. 关于 ProgressRing 的更正

Godot 4.x **没有**名为 `ProgressRing` 的独立节点（本文初稿曾误称）。Godot 中实现环形/径向进度的常规做法是：

- **TextureProgressBar**：用纹理 + 径向填充模式（`radial_fill_degrees`、`radial_initial_angle`、`fill_mode`），环形效果靠一张环形纹理实现；
- **自定义 Control**：重写 `_draw()`，用 `draw_arc()` 直接画弧。

因此 MorrowUI 把该组件命名为 `MRProgressRing`（或 `MRRingProgress`）没有问题，但对照的 Godot 概念应是 `TextureProgressBar`，而非 `ProgressRing` 节点。

## 7. 建议落地顺序

原清单中的 NinePatchRect、进度条、Slider、LineEdit 已分别由 `MRImage` 九宫格（原 `MRNinePatch`，已并入）、`MRProgressBar`、`MRSlider`、`MRLineEdit` 落地（九宫格的设计与实施见 [NINE_PATCH_TEXTURE_PROPOSAL](NINE_PATCH_TEXTURE_PROPOSAL.md)）。仍建议：

1. 环形/径向进度 —— 可复刻 `default_color` 的 shader，加环形/扇形裁剪（SDF 或角度 + 内外半径判别）；
2. Line2D / Path2D + PathFollow2D —— 表盘刻度线、指针沿弧线摆动。

其中环形进度对车机场景价值最高，实现成本也最低。
