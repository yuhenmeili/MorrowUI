# 九宫格纹理方案：片元侧 UV 重映射（Shader 侧设计）

> 状态：**已实施（2026-12-17，Phase 0~3 落地；QNX 台架项待硬件）** · 第 2 版。
> 评审结论见 §0.2；第 1 版的"`MRNinePatch` 保留为兼容封装"已被否决，改为移除（§4.6）。
> 与评审稿的实现差异及验收记录见 §8 实施记录。
> 代码基线：`dev` @ `dc3e9f1`。文中"现状"均经代码核实并给出 `file:line`；
> 标注"推算"的数字来自代码走读，未在目标板上实测。
> 算法与 Godot 4.8 `NinePatchRect` 同源，出处见 §3.2。

## 0. 结论速览（TL;DR）

1. **现状**：引擎已有九宫格控件 `MRNinePatch`，但它是 **9 个 `MRImage` 子控件拼成的
   复合控件**，只有拉伸语义，且对惰性纹理不生效（§2.1）。
2. **方案**：新增具名内置 shader `image_nine_patch`，在片元着色器内做九宫格 UV 重映射。
   控件仍是单 quad 4 顶点，不做任何几何切分。
3. **九宫格是图片的绘制能力，不是一种控件**：API 落在 `MRImage` 上，
   `MRNinePatch` 直接移除，不保留兼容封装（§4.6）。
4. **不新增实例结构体**：全部 UI shader 共用 144 字节的统一实例布局，`image_normal`
   只占了 `geomAttr` 一个槽位，空闲的 `color1 / stateAttr / extraAttr` 恰好装下九宫格的
   11 个值。实例大小不变。
5. **不引入"材质变体"**：`Material` 的业务宏通道没有任何写入点，合批判定也不比较宏
   （§2.4）。走具名 shader，shader 名与 layout 名已经在合批判定里，无需新增比较项。
6. **所需输入已经具备**：局部坐标 `v_position`、控件尺寸 `instanceDisplaySize()`、
   公共块 include 机制都是现成的；顶点阶段也能读到控件尺寸。
7. **合批语义不变**：九宫格图片之间照常合批；与普通图片因 shader 名不同而不合并。
8. **设备层零改动**：平铺由着色器内取模实现，不需要 wrap mode、sampler object 或 mipmap。
9. **普通图片零改动**：`image_normal.vert / .frag` 与 `ImageSSBOLayout` 两个文件不动。
10. **前置修复**：走读发现 4 处存量问题（§2.5），其中"`setShader` 换名后不重建 program"
    是九宫格运行期开关的前置条件。
11. **验收面**：仓库内没有单元测试工程，验收走 DebugDemo 的批次统计与目标板实测（§7.2）。
12. 工作量预估：合计 9.5~14.5 人日（§7.1）。

### 0.1 设计取舍一览

本引擎的实例布局、材质机制与现有九宫格实现都比较特殊，下列各项均按现状重新推导：

| 问题 | 本引擎现状（核实） | 本方案 |
|---|---|---|
| 九宫格代码如何进入 GPU | 没有可用的 shader 变体机制（`m_defines` 无写入点） | 新增具名内置 shader `image_nine_patch` |
| 参数如何进着色器 | 统一实例布局，按 shader 写一份声明式绑定 | 三个空闲槽位 + 一份绑定声明 |
| 实例结构体是否要改 | `UIInstanceData` 全引擎唯一定义 | 不改，实例仍是 144 字节 |
| 合批判定是否要改 | `isEqual` 与 hash 已含 shader 名、layout 名 | 不改 |
| 公共 GLSL 如何共享 | 运行时统一解析 `#include`，`common/*.glsl` 自动内嵌 | 新增一个公共块 `common/nine_patch.glsl` |
| 顶点阶段能否拿到控件尺寸 | `instanceDisplaySize()` 在顶点阶段可用（两条路径都可以） | 无需新增 uniform |
| 控件层 API | 已有独立控件 `MRNinePatch`（9 图拼合） | 能力并入 `MRImage`；`MRNinePatch` 移除 |
| 源纹理尺寸何时可得 | 文件纹理在首次绘制时才解码 | 参数重算放在 `update`，先 `prepare()` |

### 0.2 评审结论（2026-12-17）

| 事项 | 结论 |
|---|---|
| 实现形式 | 采用具名 shader `image_nine_patch`；普通图片与九宫格图片不合并为同一批次 |
| `MRNinePatch` | 移除。九宫格本质是 `MRImage` 的能力；做成独立控件，每个自带背景图的控件都得再配一个组件 |
| 中心区关闭的实现 | `discard`：不依赖混合函数，且省掉一次采样 |
| B6 全屏九宫格的片元耗时上限 | 暂定 0.5 ms，台架实测后复核 |
| 接口命名 | `setPatchMargins` / `setPatchAxisMode` / `setPatchDrawCenter` / `getPatchMinimumSize` / `NinePatchAxisMode` |

## 一、背景与需求界定

### 1.1 九宫格是什么

九宫格（Nine-Patch / Slice-9）用四条边框线把一张纹理切成 9 个区域：

```
 ┌──────┬─────────────────┬──────┐
 │ 左上 │    上边(横向)    │ 右上 │
 ├──────┼─────────────────┼──────┤
 │ 左边 │     中心区      │ 右边 │   四角:不变形
 │(纵向)│                 │(纵向)│   四边:只沿一个方向变化
 ├──────┼─────────────────┼──────┤   中心:随控件尺寸变化
 │ 左下 │    下边(横向)    │ 右下 │
 └──────┴─────────────────┴──────┘
```

边框宽度以源图像素定义，使一张小图能适配任意尺寸的控件而不产生拉伸变形。
Android `.9.png`、libGDX `NinePatch`、Unity `Image.type=Sliced`、Flutter
`BoxDecoration`、Godot `NinePatchRect` 均内建此能力。

### 1.2 需求边界

| 维度 | 本方案范围 | 说明 |
|---|---|---|
| 纹理类型 | `ImageType::IMAGE` | 含 png/jpg/basis/ktx2、内存纹理、图集 region、`setScissor` 子区域 |
| 轴向模式 | STRETCH / TILE / TILE_FIT，横纵轴独立设置 | 与 Godot `NinePatchRect.axis_h / axis_v` 一致 |
| 中心区 | `drawCenter` 开关 | 用于"空心"背景 |
| 数据来源 | API 直接指定边框；图集 `split` / `pad` 字段 | libGDX `.atlas` 约定 |
| 接入控件 | 一期 `MRImage`（含移除 `MRNinePatch`）；后续 `MRTextureButton`、`MRButton` 等 | 不新增控件类型，见 §4.9 |
| 不适用 | `ImageType::OES`（视频帧无稳定边界）、`ImageType::TEXT` | 维持整图显示 |

### 1.3 现状痛点

- `MRNinePatch` 的局限见 §2.1；
- `MRButton` 背景图整图拉伸：背景网格 UV 固定为 (0,0)~(1,1)
  （`src/ui/elements/MRButton.cpp:258-261`），shader 直接采样
  （`assets/shaders/button.frag:17-22`）；
- `MRTextureButton` 五态各一张整图，整面拉伸
  （`src/ui/elements/MRTextureButton.cpp:50-73`）；圆角按钮换尺寸就要换一套图；
- `MRProgressBar` 的轨道 / 填充纹理按整图拉伸
  （`src/ui/elements/MRProgressBar.cpp:89-102`、`assets/shaders/progress_bar.frag:42-49`）。

## 二、现状盘点（代码核实）

### 2.1 现有九宫格控件：`MRNinePatch`（将移除）

实现方式：构造时创建 9 个 `MRImage` 子控件（`src/ui/elements/MRNinePatch.cpp:17-25`），
每帧 `update` 调 `layoutChildren()` 给 9 个子控件重排位置、尺寸和 UV
（`MRNinePatch.cpp:56-59、89-101`）。头文件注释写明"不改动渲染层"
（`include/morrow/elements/MRNinePatch.h:2-3`）。

公共 API：`setTexture(TextureSharedPtr)` 与两个 `setInset` 重载
（`MRNinePatch.h:27-33`）。已登记公共入口清单（`cmake/morrow_public_entries.cmake:43`），
编辑器三处接入：节点目录（`editor/scene/NodeTypeCatalog.cpp:57-58`）、属性表
（`editor/scene/NodePropertySchema.cpp:113-116`）、实例化（`editor/scene/SceneInstantiator.cpp:621-645`）。

局限：

| 项 | 现状 | 出处 |
|---|---|---|
| 每个控件的对象 | 10 个 Widget；9 个子控件各带 Transform / MeshFilter / MeshRenderer、1 个 Mesh、1 个 Material、1 个 VertexArray | `MRNinePatch.cpp:19-24`、`src/ui/base/UIWidget.cpp:15-20` |
| 源码副本 | 每个 Material 各持一份展开后的 shader 源码，约 6 KB × 9（推算） | `include/morrow/Material.h:191-192` |
| 每帧 RenderItem | 9 个；支持 SSBO 时合为 1 批，否则 9 次绘制 | `src/ui/base/MeshRenderer.cpp:24-31`、`src/core/BatchManager.cpp:158` |
| 每帧重排 | `update` 没有脏标记，每帧调用 27 次 setter，靠"值相等早退"止损 | `MRNinePatch.cpp:56-59`、`src/ui/base/Transform.cpp:22-26、40-52` |
| 轴向模式 | 仅拉伸；无平铺，无中心区开关 | `MRNinePatch.cpp:74-87` |
| 源区域 | 仅整图；不支持图集区域与 `setScissor` | `MRNinePatch.cpp:82-87` |
| 惰性纹理 | **不生效**，见 §2.5 第 3 条 | `MRNinePatch.cpp:35-38、62-63` |
| 尺寸不足 | 各边独立钳到"半宽 − 0.5 px" | `MRNinePatch.cpp:68-72` |
| 拼接缝 | 9 个相邻 quad 各自采样，非整数缩放或亚像素位置下有接缝风险（推断，未实测） | `MRNinePatch.cpp:95-97` |

### 2.2 图片渲染链路

- `MRImage` 继承 `UIWidget`，后者在构造时挂好 `Transform / MeshFilter / MeshRenderer`
  并持有 `Material`（`src/ui/base/UIWidget.cpp:11-21`）；
- 几何是 `MeshFilter` 持有的单 quad：4 顶点 6 索引，顶点为
  `(-W/2, H/2) (W/2, H/2) (W/2, -H/2) (-W/2, -H/2)`，即以控件中心为原点、+y 朝上
  （`src/ui/base/MeshFilter.cpp:14-29`）；首顶点在左上，UV 为 (0,0)
  （`src/ui/base/Mesh.cpp:154-171`），即 **v=0 对应控件顶边**；
- `image_normal` 全库只被 `MRImage` 使用（`src/ui/elements/MRImage.cpp:39、81、83`）；
- 着色器有两条路径：SSBO 实例化（`#ifdef ENABLE_SSBO`）与标准路径（uniform），
  两条路径的差异全部封装在 `common/instance*.glsl` 三个公共块里，着色器本体只有一份
  `main`（`assets/shaders/image_normal.vert:1-20`、`image_normal.frag:1-17`）；
- 批次绘制规则：支持 SSBO 且批内多于 1 个元素时走实例化，**整批使用第一个材质的
  program 与纹理**（`BatchManager.cpp:156-170、266-276`）；否则逐对象绘制
  （`BatchManager.cpp:281-306`）；
- `MeshRenderer::update` 每帧提交 1 个 `RenderItem`（`MeshRenderer.cpp:24-31`）。

### 2.3 可直接依赖的既有机制

| 机制 | 证据 | 对本方案的意义 |
|---|---|---|
| 局部坐标已传入片元 | `image_normal.vert:17`、`image_normal.frag:14` | 片元可判定自己落在哪个区 |
| 控件尺寸两条路径都可读 | `common/instance_accessors.glsl:12-14、42-44` | 即九宫格的目标尺寸；顶点阶段同样可调 |
| 统一实例布局，按 shader 声明绑定 | `common/instance.glsl:4-16`、`src/renderer/resource/ssbo/SSBOLayoutBuilder.h:32-51` | 新 shader 只需写一份绑定声明 |
| `image_normal` 只占一个槽位 | `src/renderer/resource/ssbo/layouts/ImageSSBOLayout.cpp:11-20` | `color1 / stateAttr / extraAttr` 空闲 |
| 标准路径由同一份绑定打包 uniform | `src/renderer/resource/ssbo/SSBOFieldBinding.cpp:93-120`、`BatchManager.cpp:285-293` | 两条路径不会分叉 |
| 合批判定已含 shader 名与 layout 名 | `src/renderer/resource/Material.cpp:453-460、501-514` | 新 shader 天然自成一批 |
| 运行时 include 解析，公共块自动内嵌 | `Material.cpp:669-677`、`src/renderer/resource/MaterialUtil.h:76-148`、`cmake/EmbedShaders.cmake:7-12` | 只需新增一个 `common/` 文件 |
| 圆角按位置 discard | `common/rounded_clip.glsl:2-13` | 与 UV 重映射无关，可叠加 |
| 控件尺寸变化自动写进材质 | `MRImage.cpp:43-48` | 尺寸变化不需要九宫格重算 |
| 纹理可提前解码 | `include/morrow/Texture.h:115`、`src/renderer/resource/Texture.cpp:252-254` | 换算前取得源图尺寸 |
| 图集区域像素尺寸不依赖解码 | `src/renderer/atlas/TextureAtlas.cpp:77-78` | 图集路径无需 `prepare()` |
| 批次池按 shader 名复用 | `src/core/RenderBatchPool.h:18-20` | 无需感知新 shader |

### 2.4 需要新增或调整的地方

1. **没有可用的 shader 变体机制**：`Material::m_defines` 只有声明
   （`Material.h:189-190`）和一处读取（`Material.cpp:692-695`），全仓没有写入点；
   `isEqual` 与 hash 也不比较宏（`Material.cpp:453-460、501-514`）。即使填上宏，
   两个只差宏的材质也会被合进同一批并共用第一个材质的 program。
2. **着色器默认精度是 mediump**：源码不含 `precision` 时注入
   `precision mediump float`（`MaterialUtil.h:63-70`）。
3. **惰性纹理的尺寸在首次使用前不可用**：`setImageUrl / setImageBuffer` 在
   `Texture::render()` 首次被调用时才解码并写入宽高（`Texture.cpp:256-289`）。
   宽高初值为 0（`Texture.h:160` 经 `std::make_shared` 值初始化），"未知"可判定。
4. **`setScissor` 只写 UV**：除以当前纹理宽高后直接写进 mesh，不保存源矩形
   （`MRImage.cpp:60-68`）。
5. **图集解析器只认 4 种行**：`atlas_` 页行、`size`、`bounds`、`index`，
   其余带冒号的行一律忽略（`src/renderer/atlas/AtlasParser.cpp:89-127`）。
   `AtlasFrame::names / values` 与 `TextureRegion::findValue` 是从未被填充的预留管道
   （`include/morrow/atlas/AtlasParser.h:39-43`、`include/morrow/atlas/TextureRegion.h:139-140`）。
6. **`MRImage` 的 shader 选择只写在 `setTexture(TextureSharedPtr)` 里**
   （`MRImage.cpp:76-84`），图集重载不参与选择。
7. **没有 SSBO reflection 校验**：引擎代码中没有 `glGetProgramResource*` 调用，
   绑定声明写错槽位只能靠显示结果与批次统计发现。
8. **没有单元测试工程**：工作区内没有 `tests/` 目录与 ctest 用例。

### 2.5 走读发现的存量问题

以下 4 条均为代码走读结论，**未运行复现**；建议随本方案一并修复。

1. **`Material::setShader` 换名后不重建 program。** `setShader` 只重载源码并递增修订号
   （`Material.cpp:257-265`）；两个 program 句柄只在 `apply / applyBatch` 里"无效才构建"
   （`Material.cpp:363-366、425-428`），只在析构时删除（`Material.cpp:37-38`）。
   一个已经绘制过的材质再换 shader，会继续用旧 program。现有受影响路径是
   `MRImage::setTexture` 在普通图与 OES / TEXT 纹理之间切换（`MRImage.cpp:76-84`）；
   全库其余 `setShader` 调用都在构造函数内。九宫格的开启 / 关闭依赖运行期换 shader，
   因此这是**前置修复**。
2. **`MRImage` 图集重载与 `setScissor` 不选 shader、不请求渲染。**
   `setTexture(TextureAtlasSharedPtr, name)` 只写 UV 与纹理（`MRImage.cpp:89-103`），
   `setScissor` 只写 UV（`MRImage.cpp:60-68`）。按需渲染门控下
   （`src/core/Engine.cpp:389-394`）运行期切换后可能不上屏；从 OES 纹理切到图集后
   仍会停留在 `image_oes`。
3. **`MRNinePatch` 对惰性纹理不生效。** `setTexture` 只在调用当时读一次宽高
   （`MRNinePatch.cpp:35-38`），此时文件纹理尚未解码、宽高为 0，`layoutChildren`
   此后一直提前返回（`MRNinePatch.cpp:62-63`），9 个子控件停在初始的 1×1 位置。
   编辑器从节点目录创建九宫格走的正是 `setImageUrl` 这条路径
   （`SceneInstantiator.cpp:632-634`）。该问题随控件移除一并消失。
4. **图集页纹理实际为最近邻采样。** 解析器不读 `filter` 字段（`AtlasParser.cpp:127`），
   `AtlasPage` 的过滤类型默认 NEAREST（`AtlasParser.h:22-23`），装配时原样写进页纹理
   （`TextureAtlas.cpp:75-76`）。`offsets / orig / rotate` 同理从未被填充。
   该问题不在本方案范围内，列出供单独评估；它会让图集区域的九宫格在边区拉伸时出现锯齿。

## 三、方案选型

| | 方案 A：延续 9 图拼合 | **方案 B：片元侧 UV 重映射（采用）** |
|---|---|---|
| 做法 | 保留 9 个子控件，补齐平铺、中心区开关、图集 | 控件保持单 quad，片元按位置重算 UV |
| 每个控件的对象 | 10 个 Widget、9 份材质 | 1 个 Widget |
| 每帧 CPU | 9 次 `RenderItem` 提交 + 27 次 setter | 1 次 `RenderItem` 提交 |
| 平铺模式 | 边区按平铺数复制子控件，对象数随尺寸增长 | 着色器内取模，对象数不变 |
| 源区域 | 每个子控件各自换算 UV | 一个参数 `patchRegion` |
| 尺寸不足 / 接缝 | 各边独立钳制；相邻 quad 有接缝风险 | 四角等比压缩；单次连续采样 |
| 新控件接入 | 每个控件挂 9 个子控件并处理绘制顺序 | 在该控件的 shader 里引入同一个公共块 |
| 设备层 | 不改 | 不改 |

方案 A 不引入新 shader，但要补齐三项能力都得回到"复制、排列子控件"上解决，
且对象数与每帧开销是现有实现固有的，不采用。

### 3.1 方案 B 的三种实现形式

| | **具名内置 shader（采用）** | uniform 分支 | 材质变体 |
|---|---|---|---|
| 做法 | 新增 `image_nine_patch.vert / .frag` | 在 `image_normal` 里按参数分支 | 给 `image_normal` 加宏开关 |
| 普通图片 | 两个文件不动 | 每个片元多一次分支判断 | 两个文件不动 |
| 普通图片与九宫格图片 | 不合并（shader 名不同） | 可合并为一批 | 需新增宏比较，否则错批 |
| 新增基础设施 | 一份绑定声明 | 无 | 变体写入点 + `isEqual` / hash 改造 |
| 公共 shader 文件 | 不动 | 要改，全部图片一起回归 | 要改 |
| 与不变量 22 的关系 | 参数全部经绑定表进实例槽 | 同左 | 以变体承载开关，不符合 |

采用具名 shader 的理由：普通图片是存量大头，把两个文件完全隔离开，回归面最小；
不变量 22 要求随实例变化的量经 SSBO layout 绑定表进实例槽
（`docs/ARCHITECTURE.md:1080-1084`），具名 shader 是这个体系里新增绘制能力的既定方式
——`MRImage` 检测到 OES 纹理时就是切换到另一个具名 shader（`MRImage.cpp:76-77`）。
代价是普通图片与九宫格图片交错时每处多 1 个批次，评审已接受（§0.2）。

### 3.2 跨引擎参考：Godot 4.8

核实于本地源码 `E:\WorkSpace\Client\godot`（4.8-dev，commit `c51ff06e88`）。

| 层次 | Godot 4.8 的做法 | 本方案的对应 |
|---|---|---|
| 控件 | `NinePatchRect` 只保存纹理、边框、源区域、中心区开关与两个轴向模式，绘制时发一条命令（`scene/gui/nine_patch_rect.cpp:37-51`） | `MRImage` 保存同类参数，写进材质 |
| 最小尺寸 | 左右边框之和 × 上下边框之和（`nine_patch_rect.cpp:55-57`） | `getPatchMinimumSize()`；尺寸不足时边框等比缩小（§4.4） |
| 算法 | 片元函数 `map_ninepatch_axis` 逐轴映射（`servers/rendering/renderer_rd/shaders/canvas.glsl:435-471`） | 同一算法，见 §4.4 |
| 图集 | 映射后 `uv = uv * src_rect.zw + src_rect.xy`（`canvas.glsl:594-596`） | `patchRegion` 同样的乘加 |
| 图集串色 | 用 `CLIP_RECT_UV` 标志把 UV 钳在区域内半纹素（`canvas.glsl:599-602`） | 一期不做，见 §4.7 |

Godot 把九宫格做成了独立节点 `NinePatchRect`，本引擎不这么做：Godot 的按钮等控件
另有 StyleBox 体系承接九宫格，本引擎没有这一层（独立 StyleBox 资源体系已评审暂缓，
`docs/road_map/README.md:54`），再立一个控件等于让每个要画背景图的控件都去配它。

两处差别决定了实现细节不能照搬：Godot 的画布坐标 y 轴向下，本引擎控件局部坐标
y 轴向上，像素坐标需要翻转；Godot 的轴向模式与中心区开关以位域随实例传递，
本引擎实例槽位有富余，直接用独立分量，不做位运算。

## 四、详细设计

### 4.1 总体结构

```
MRImage                       Material                        GPU
┌────────────────┐  3 个 Vector4  ┌──────────────────────┐   ┌────────────────────────┐
│ 边框/模式/开关  │ ─────────────▶ │ patchMargins        │   │ image_nine_patch       │
│ 源区域          │ ─────────────▶ │ patchRegion         │──▶│ 顶点：算好像素坐标      │
│ 源区域像素尺寸  │ ─────────────▶ │ patchParams         │   │ 片元：位置 → UV 重映射  │
└────────────────┘  选 shader     │ + NinePatchImage-    │   └────────────────────────┘
                    与 layout     │   SSBOLayout         │
                                  └──────────────────────┘
                                   SSBO 路径：绑定表逐实例写入槽位
                                   标准路径：绑定表打包为 u_color1 等
```

- 几何、`Texture`、`GLRenderDevice` 均不改动；
- `MRImage` 负责把用户给的边框换算成参数并选择 shader；
- 绑定声明负责两条路径下参数的传递；
- 着色器负责映射算法。

### 4.2 坐标与精度

**像素坐标**：片元在控件内的位置，以左上角为原点、向下为 y 正方向，与源图 v 轴一致
（§2.2：quad 首顶点在左上、v=0）：

```
pixel.x = a_position.x + displaySize.x / 2
pixel.y = displaySize.y / 2 - a_position.y
```

映射在控件局部坐标进行，`Transform` 的缩放与旋转作用于映射后的结果。上下方向在
实现时用一张非对称切图确认一次。

**精度**：九宫格的坐标计算必须使用 highp。按规范下限，mediump 只有约 10 位精度；
在把它实现为半精度的 GPU 上，量级落在 [512, 1024) 的数间隔为 0.5，[1024, 2048) 为 1.0，
1920 宽面板的边框会出现亚像素抖动。目标板上 mediump 的实际精度尚未确认
（`docs/design/FONT_ATLAS_PAGING_ASYNC_PROPOSAL.md:385` 记录了同类待验证项），
本方案不依赖该结论：

- `image_nine_patch.vert / .frag` 两个文件头部显式声明
  `precision highp float;` 与 `precision highp int;`（与 `shadow.vert / .frag` 同款写法，
  `assets/shaders/shadow.vert:1`、`shadow.frag:1`），声明后引擎不再注入 mediump
  （`MaterialUtil.h:63-70`）；
- 像素坐标用专用 varying `v_npPixel`，顶点输出与片元输入两侧都声明为 `highp vec2`；
- 公共块 `common/nine_patch.glsl` 内部的函数与局部变量自带 `highp`，
  不依赖引入它的 shader 的默认精度。

### 4.3 参数打包

三个 `Vector4`，SSBO 路径是实例槽位，标准路径由绑定表打包成同名 uniform：

| 材质参数 | 槽位（uniform） | 分量 | 单位 | 说明 |
|---|---|---|---|---|
| `displaySize` / `rounding` / `alpha` | `geomAttr`（`u_geomAttr`） | w, h, rounding, alpha | 像素 | 现状，不变 |
| `patchMargins` | `color1`（`u_color1`） | L, T, R, B | 源图像素 | 未缩放；绘制侧宽度由 shader 推导 |
| `patchRegion` | `stateAttr`（`u_stateAttr`） | u0, v0, du, dv | 纹理 UV | 整图为 (0,0,1,1)；图集为 region；`setScissor` 为裁剪矩形 |
| `patchParams` | `extraAttr`（`u_extraAttr`） | srcW, srcH, axisModes, drawCenter | 像素 / 枚举 / 布尔 | 源区域像素尺寸；`axisModes = 横轴模式 + 4 × 纵轴模式` |
| — | `color0` | 默认值 (1,1,1,1) | — | 未使用 |

轴向模式取值与 Godot 一致：0 = STRETCH，1 = TILE，2 = TILE_FIT，`axisModes` 取值 0~10。
片元里 `横轴 = mod(axisModes, 4)`，`纵轴 = floor(axisModes / 4)`。

**绑定声明**：新增 `NinePatchImageSSBOLayout`，与 `ImageSSBOLayout` 并列
（`src/renderer/resource/ssbo/layouts/`），layout 名 `"image_nine_patch"`：

```cpp
// geomAttr 同 ImageSSBOLayout；color1 / stateAttr / extraAttr 装九宫格参数。
NinePatchImageSSBOLayout::NinePatchImageSSBOLayout() {
    m_layout = makeLayout<UIInstanceData>("image_nine_patch");
    m_layout.fields = {
        makeWorldMatrixField("model", offsetof(UIInstanceData, model)),
        uiSlotField("color0", offsetof(UIInstanceData, color0), defaultColorSlot()),
        uiSlotField("color1", offsetof(UIInstanceData, color1), materialVector4Slot("patchMargins")),
        uiSlotField("geomAttr", offsetof(UIInstanceData, geomAttr), displayGeomSlot()),
        uiSlotField("stateAttr", offsetof(UIInstanceData, stateAttr), materialVector4Slot("patchRegion")),
        uiSlotField("extraAttr", offsetof(UIInstanceData, extraAttr), materialVector4Slot("patchParams"))};
}
```

`materialVector4Slot(name)` 是建议新增的构造辅助（4 个分量取同一个 Vector4 参数的
`materialVectorComponent`），与 `displayGeomSlot()` 同级（`SSBOLayoutBuilder.h:103-106`）。

**实例结构体不改**：`UIInstanceData` 与 `common/instance.glsl` 均为现成定义，
编译期断言已锁定 144 字节（`SSBOLayoutBuilder.h:44-51`）。

**两条路径**：

- SSBO 路径：`fillSSBOInstance` 按绑定逐实例写入（`src/renderer/resource/ssbo/SSBOFieldBinding.cpp:82-91`），
  批内每个控件携带各自的九宫格参数；
- 标准路径：`packSSBOLayoutUniforms` 按同一份绑定打包成 `u_color1 / u_stateAttr / u_extraAttr`
  （`SSBOFieldBinding.cpp:93-120`，接入点 `BatchManager.cpp:285-293`）。

**参数绑定护栏**：合并批填充时会检测材质里未被绑定表消费的参数并限流告警
（`src/renderer/resource/ssbo/SSBOManager.cpp:53-87`）。九宫格材质设置的每个业务参数
都必须出现在上表的绑定里，否则合并批会输出 `LOG_W` 并静默丢弃该参数。

### 4.4 着色器

映射函数提取为公共块，顶点与片元各新增一个文件。

```glsl
// assets/shaders/common/nine_patch.glsl
// 单轴映射。pixel：控件内像素坐标；drawPx：控件该轴尺寸；srcPx：源区域该轴像素尺寸；
// marginBegin / marginEnd：边框宽度（源图像素，未缩放）；borderScale：绘制侧边框缩放系数；
// mode：0 拉伸 / 1 平铺 / 2 整数平铺。返回源区域内该轴的归一化坐标。
highp float mapNinePatchAxis(highp float pixel, highp float drawPx, highp float srcPx,
                             highp float marginBegin, highp float marginEnd,
                             highp float borderScale, int mode) {
    highp float drawBegin = marginBegin * borderScale;
    highp float drawEnd = marginEnd * borderScale;
    if (pixel < drawBegin) {
        return (pixel / max(drawBegin, 0.0001)) * (marginBegin / srcPx);
    }
    if (pixel >= drawPx - drawEnd) {
        return (srcPx - marginEnd + (pixel - (drawPx - drawEnd)) / max(drawEnd, 0.0001) * marginEnd) / srcPx;
    }
    highp float dstLen = max(drawPx - drawBegin - drawEnd, 1.0);
    highp float tileLen = max(srcPx - marginBegin - marginEnd, 0.0);
    highp float local = pixel - drawBegin;
    if (mode == 0 || tileLen < 1.0) {
        highp float ratio = local / dstLen;
        return (marginBegin + ratio * tileLen) / srcPx;
    }
    highp float ofs;
    if (mode == 1) {
        ofs = mod(local, tileLen);
    } else {
        highp float count = max(1.0, floor(dstLen / tileLen + 0.5));
        ofs = fract(local * count / dstLen) * tileLen;
    }
    ofs = clamp(ofs, 0.5, max(tileLen - 0.5, 0.5));
    return (marginBegin + ofs) / srcPx;
}
```

```glsl
// assets/shaders/image_nine_patch.vert
#pragma morrow ssbo
precision highp float;
precision highp int;

layout (location = 0) in vec3 a_position;
layout (location = 1) in float a_batch;
layout (location = 2) in vec4 a_color;
layout (location = 3) in vec2 a_texCoord;

layout (location = 0) out vec3 v_position;
layout (location = 1) flat out int v_batchID;
layout (location = 4) out highp vec2 v_npPixel;

#include "common/instance.vert.glsl"

void main() {
    gl_Position = projectionView * instanceModel() * vec4(a_position, 1.0);
    v_batchID = instanceBatchID();
    v_position = a_position;
    // 控件局部坐标中心原点、+y 朝上 → 像素坐标左上原点、y 向下
    vec2 drawSize = instanceDisplaySize();
    v_npPixel = vec2(a_position.x + drawSize.x * 0.5, drawSize.y * 0.5 - a_position.y);
}
```

```glsl
// assets/shaders/image_nine_patch.frag
precision highp float;
precision highp int;

layout (location = 0) in vec3 v_position;
layout (location = 1) flat in int v_batchID;
layout (location = 4) in highp vec2 v_npPixel;

#include "common/instance.frag.glsl"
#include "common/rounded_clip.glsl"
#include "common/nine_patch.glsl"

uniform sampler2D u_texture;

layout (location = 0) out vec4 fragColor;

void main() {
    applyRoundedClip(instanceDisplaySize(), instanceRounding(), v_position);

    vec4 margins = instanceColor1();   // L, T, R, B
    vec4 region = instanceState();     // u0, v0, du, dv
    vec4 params = instanceExtra();     // srcW, srcH, axisModes, drawCenter
    vec2 drawSize = instanceDisplaySize();

    // 控件小于边框之和时四角等比压缩
    float scaleH = min(1.0, drawSize.x / max(margins.x + margins.z, 1.0));
    float scaleV = min(1.0, drawSize.y / max(margins.y + margins.w, 1.0));
    int modeH = int(mod(params.z, 4.0) + 0.5);
    int modeV = int(floor(params.z / 4.0) + 0.5);

    // drawCenter 关闭时中心区不绘制，在采样之前丢弃
    if (params.w < 0.5 &&
        v_npPixel.x >= margins.x * scaleH && v_npPixel.x < drawSize.x - margins.z * scaleH &&
        v_npPixel.y >= margins.y * scaleV && v_npPixel.y < drawSize.y - margins.w * scaleV) {
        discard;
    }

    vec2 uv = vec2(
        mapNinePatchAxis(v_npPixel.x, drawSize.x, params.x, margins.x, margins.z, scaleH, modeH),
        mapNinePatchAxis(v_npPixel.y, drawSize.y, params.y, margins.y, margins.w, scaleV, modeV));
    fragColor = texture(u_texture, region.xy + uv * region.zw);
    fragColor.a *= instanceAlpha();
}
```

三个用到的 accessor（`instanceColor1 / instanceState / instanceExtra`）在公共块里已经存在
（`common/instance_accessors.glsl:9-11、21-23、27-29`）。`a_color / a_texCoord` 保留声明
以与 `image_normal.vert` 的顶点输入保持一致，本 shader 不使用。

说明（相对 Godot 的四处调整）：

- **尺寸不足时等比压缩**：Godot 不处理控件小于边框之和的情况。本方案让边框始终传
  **未缩放的源像素**，shader 按 `displaySize / (marginBegin + marginEnd)` 推导绘制侧宽度，
  绘制侧 `[0, drawBegin)` 线性映射到源侧 `[0, marginBegin)`，四角整角压缩、不裁切；
- **可平铺长度不足 1 像素时退回拉伸**：此时收口区间会上下颠倒，`clamp` 结果未定义；
- **平铺接缝**：线性过滤下，平铺边界两侧的片元会混到相邻那一份平铺的另一头，形成一条
  混合色缝。把平铺内的偏移限制在距两端半个纹素之内，边界纹素各加宽不到半像素，
  不再跨份混合。Godot 没有做这一步；
- **`drawCenter`**：直接判断片元是否在中心区并 `discard`。Godot 在映射函数里计数、
  最后把 alpha 写 0（`canvas.glsl:585-592`）；`discard` 不依赖混合函数
  （`Material::setBlendFunc` 是公共接口），且省掉一次采样。评审确认用 `discard`（§0.2）。

**include 与内嵌**：`common/nine_patch.glsl` 落在 `EmbedShaders.cmake` 的 GLOB 内
（`cmake/EmbedShaders.cmake:7-12`）自动内嵌；运行时由同一个解析器展开，无注释误展开的
风险——解析器只匹配**行首**的 `#include "`（`MaterialUtil.h:99-104`），以 `//` 开头的
注释行不会被当作 include。新增 shader 文件无需手工 configure：依赖清单
`MORROW_SHADER_FILES` 带 `CONFIGURE_DEPENDS`（`src/CMakeLists.txt:21-25、27-39`），
文件增删会自动触发内嵌表重新生成。

### 4.5 `MRImage` API 与参数重算

```cpp
// include/morrow/elements/MRImage.h（只加不改）
enum class NinePatchAxisMode : int { STRETCH = 0, TILE = 1, TILE_FIT = 2 };

void setPatchMargins(float left, float top, float right, float bottom);  // 源图像素，全 0 为关闭
void setPatchAxisMode(NinePatchAxisMode horizontal, NinePatchAxisMode vertical);
void setPatchDrawCenter(bool drawCenter);
Vector2 getPatchMinimumSize() const;                                          // (L + R, T + B)
```

setter 返回值与现有 `setRounding / setScissor` 一致（`MRImage.h:26-30`）。枚举放进
`MRImage.h`，不新增公共头，公共入口清单不用改；声明放头文件、实现放 cpp
（`docs/INTEGRATION.md:147-151`）。

**shader 选择**。新增私有 `updateShader()`，两个 `setTexture` 重载都走它
（顺带修掉 §2.5 第 2 条）：

| 条件 | shader | layout |
|---|---|---|
| `ImageType::OES` | `image_oes` | `ImageSSBOLayout` |
| `ImageType::TEXT` | `image_text_debug` | `ImageSSBOLayout` |
| `ImageType::IMAGE`，边框全为 0 | `image_normal` | `ImageSSBOLayout` |
| `ImageType::IMAGE`，任一边框 > 0，源尺寸就绪 | `image_nine_patch` | `NinePatchImageSSBOLayout` |

**重算时机**。以下操作把九宫格参数置为"待重算"并 `requestRender`：设置边框 / 模式 /
中心区开关、两个 `setTexture` 重载、`setScissor`。**控件尺寸变化不需要重算**——边框传
未缩放源像素，绘制侧宽度由 shader 推导，尺寸变化只需既有的 `displaySize` 更新
（`MRImage.cpp:43-48`）。换算放在控件的 `update` 里，只在"待重算"时执行，静止帧没有开销：

1. **取源区域像素尺寸**。整图调用 `texture->prepare()` 后读宽高；`prepare()` 与首次绘制
   时 `Material::apply()` 里的 `texture->render(nullptr)`（`Material.cpp:382`）是同一件事，
   只是把解码从提交阶段提前到更新阶段。图集取 region 的宽高（不依赖解码，§2.3）；
   `setScissor` 取其宽高（为此 `setScissor` 需要把源矩形存下来）。翻转的图集区域
   （v > v2）取 `(u, v2, u2 − u, v − v2)`，上下边框互换；
2. **宽高为 0**（加载失败或格式未启用解码）：打一次日志，保持普通图片显示，
   直到下次设置参数；
3. **写入材质**：三个 `Vector4`，按上表设置 shader 与 layout，`requestRender`。

### 4.6 移除 `MRNinePatch`

评审决定：九宫格是图片的绘制能力，不是一种控件。做成独立控件，每个自带背景图的控件
都得再配一个组件去承载它；能力落在 `MRImage` 上，内嵌 `MRImage` 的控件自然获得，
自身画图的控件只需接入 shader（§4.9）。因此 `MRNinePatch` 不保留兼容封装，直接移除。

**移除范围**：

| 位置 | 改动 |
|---|---|
| `include/morrow/elements/MRNinePatch.h`、`src/ui/elements/MRNinePatch.cpp` | 删除。UI 源文件清单是 GLOB（`src/CMakeLists.txt:57`），不用改 CMake |
| `cmake/morrow_public_entries.cmake:43` | 删除该行（M3 门禁的入口清单） |
| `editor/scene/NodeTypeCatalog.cpp:57-58` | 删除节点；`MRImage` 条目（`:53`）随之具备九宫格能力 |
| `editor/scene/NodePropertySchema.cpp:113-116、184-185` | 删除 `ninePatch` 属性表及其分派；`image` 属性表（`:109-112`）增加九宫格属性 |
| `editor/scene/SceneInstantiator.cpp:39、236-237、621-645` | 删除 include、创建分派与属性处理；`MRImage` 属性块（`:648` 起）增加九宫格属性 |

**编辑器旧场景**：场景文件按 `type` 字符串实例化节点，未知类型直接报
`unsupported scene node type`（`SceneInstantiator.cpp:211、346`）。移除后在 `createNode`
里保留一个类型别名：`type == "MRNinePatch"` 创建 `MRImage`，旧属性 `inset` 转为
`setPatchMargins(inset, inset, inset, inset)`，`texture_asset` 走现有的 `MRImage` 分支。
仓库内未发现引用 `MRNinePatch` 的场景文件，受影响的只有用户侧保存的场景。

**应用代码迁移**：

```cpp
// 之前
auto patch = MRNinePatch::create();
patch->setTexture(texture);
patch->setInset(12.0f);

// 之后
auto patch = MRImage::create();
patch->setTexture(texture);
patch->setPatchMargins(12.0f, 12.0f, 12.0f, 12.0f);
```

**公共 API 政策**：删除公共类是破坏性变更。`docs/INTEGRATION.md:150-153` 一方面规定
删除只出现在大版本，另一方面给出 0.x 条款："如需破坏性变更随 minor 释放并更新本指南
迁移表"，且已有先例（`Shader` 类与句柄接口的删除，`docs/INTEGRATION.md:129-130`）。
因此移除随 minor 版本释放：`version.h` 由 0.1.0 升到 0.2.0（`include/morrow/version.h:5-9`），
迁移对照表（`docs/INTEGRATION.md:116`）增加一行。

迁移后可见的行为差异：文件纹理从"不生效"变为"生效"；控件小于边框之和时从"各边独立
钳制"变为"等比压缩"；不再产生 9 个子节点。

### 4.7 图集 `split` 元数据

- `AtlasParser` 解析帧内的 `split` 与 `pad` 字段，以 name / value 形式存入
  `AtlasFrame::names / values`。解析器需要区分"页头字段"与"帧字段"：`atlas_` 行之后、
  第一个帧名之前是页头，其余带冒号的行属于当前帧。键名 `"split"` / `"pad"` 沿用
  libGDX `AtlasRegion.findValue` 的约定，同时接通了本引擎 `findValue` 这条预留管道；
- 字段顺序按 Spine atlas 格式文档：**left, right, top, bottom**（`pad` 同序）；
- `TextureRegion` 暴露 `hasSplit()` 与 `getSplitLeft / Right / Top / Bottom()`，
  `getPad()` 只提供读取、不参与渲染；
- `MRImage::setTexture(atlas, name)` 发现 region 带有 `split` 时自动启用九宫格
  （文件顺序转为 API 的 left, top, right, bottom）；之后显式调用 `setPatchMargins`
  以用户值为准；
- 解析器不读 `rotate` 字段，经 `.atlas` 装配的 region 不会带旋转标记，旋转修正不做。

图集边缘的串色（线性过滤混入相邻精灵的纹素）是图集绘制的既有现象，九宫格没有加重它。
如果切图四周没有留白，可以按 Godot 的做法把 UV 钳在区域内半纹素。这一步先不实现，
视实际素材情况再加。

### 4.8 与现有机制的交互

| 机制 | 影响 | 说明 |
|---|---|---|
| 合批 | 规则不变 | 参数不参与 `isEqual`；shader 名与 layout 名已覆盖 |
| draw call | 九宫格图片之间不变 | 支持 SSBO 的平台上，连续、同纹理的九宫格图片仍是 1 次实例化绘制 |
| 批次数 | 普通图片与九宫格图片交错时增加 | 每处交错多 1 个批次。九宫格背景通常先于内容绘制，实际影响有限 |
| 圆角 `setRounding` | 可叠加 | 圆角按位置 discard，与 UV 重映射无关 |
| `setScissor`、图集区域 | 可叠加 | 作为九宫格的源区域，边框相对该区域计算 |
| 按需渲染 | 需要覆盖 | 所有会改变九宫格状态的操作都 `requestRender` |
| 背景模糊的判脏签名 | 自动覆盖 | 结构签名已纳入材质的 uniform 修订号（`src/ui/effects/BackdropBlurManager.cpp:333`），换 shader 与改参数都会递增它 |
| `Shadow`、`BackdropBlur` | 不受影响 | 复用属主几何，用各自的 shader |
| 多线程渲染 | 无新增负担 | 参数在主线程写入材质，经既有路径编码，没有新的命令 payload |
| `Texture`、`GLRenderDevice` | 不改动 | 不涉及 wrap、sampler、mipmap |
| 普通图片 | 不改动 | 两个 shader 文件与 `ImageSSBOLayout` 都不动 |

### 4.9 其他控件的接入方式

按"不新增控件类型"的原则，控件分三类：

| 类别 | 控件（现状） | 接入方式 |
|---|---|---|
| 内嵌 `MRImage` | `MRVideoStreamPlayer`（`src/ui/elements/MRVideoStreamPlayer.cpp:19`）、`MRSegmentedButton`（`src/ui/elements/MRSegmentedButton.cpp:71`） | 无需改动，能力随内部的 `MRImage` 到位；需要对外可配时转发 setter |
| 自身画图，着色结果与普通图片等价 | `MRTextureButton`（只做一次采样再乘 alpha，`assets/shaders/texture_button.frag:10-13`） | 不新增 shader，材质直接切到 `image_nine_patch`；现布局只传 alpha（`src/renderer/resource/ssbo/layouts/TextureButtonSSBOLayout.cpp:9-19`），切换时同步换 layout 并补控件尺寸监听 |
| 自身画图，带专属着色逻辑 | `MRButton`（底色 × 纹理，`button.frag:15-22`）、`MRProgressBar`（轨道 / 填充 × 进度） | 各加一个具名 shader 与一份绑定声明，引入 `common/nine_patch.glsl`，映射函数只有一份拷贝 |

`MRButton` 有一处需要先处理：它的背景网格内缩了边框宽度（`MRButton.cpp:245-250`），
映射应以**网格尺寸**而非控件尺寸为基准，需要一个独立的尺寸来源，Phase 3 实施时定。

槽位预算：`button` 已占用 `color0`、`geomAttr`、`stateAttr.x`，空闲 11 个分量
（`color1`、`stateAttr.yzw`、`extraAttr`），刚好够用。`MRTextureButton` 的五态贴图
需要同尺寸，否则边框随状态错位。

## 五、硬性约束与性能预算

### 5.1 硬性约束（G 系列）

| 编号 | 约束 |
|---|---|
| G1 | `image_normal.vert / .frag` 与 `ImageSSBOLayout` 零改动，普通图片的绘制行为与改动前一致 |
| G2 | 不修改 `Material::isEqual`、`getBatchCompatibilityHash` 与 `BatchBuilder`；隔离由 shader 名与 layout 名保证 |
| G3 | 不修改 `UIInstanceData` 与 `common/instance.glsl`；实例大小保持 144 字节 |
| G4 | 九宫格的坐标计算使用 highp；像素坐标 varying 两侧显式 `highp` |
| G5 | 边框单位为源图像素；API 参数顺序为 left, top, right, bottom |
| G6 | 控件尺寸小于边框之和时，边框按比例缩小；不裁掉四角，不产生除零 |
| G7 | 不改动 `Texture` 与 `GLRenderDevice`；平铺由着色器实现 |
| G8 | 圆角、`setScissor`、图集区域可与九宫格叠加 |
| G9 | 边框、模式、开关等 11 个值全部经 SSBO layout 绑定表进实例槽，不进入材质状态 hash、mesh 顶点或新 shader 变体（不变量 22） |
| G10 | 公共 API 只加不改，不新增公共头；唯一例外是评审决定的 `MRNinePatch` 移除——随 minor 版本释放并登记迁移表（`docs/INTEGRATION.md:150-156`） |
| G11 | 九宫格材质设置的每个业务参数都被绑定声明消费，合并批不触发参数绑定护栏 |
| G12 | 九宫格不新增控件类型；其他控件按 §4.9 接入 |

### 5.2 性能预算（B 系列，QNX 目标板）

| 编号 | 项目 | 阈值 |
|---|---|---|
| B1 | 普通图片：GL 调用、实例大小、批次数 | 均无变化（shader 文件不动） |
| B2 | 九宫格图片：SSBO 实例大小 | 144 字节，与普通图片相同，无增量 |
| B3 | 九宫格图片：标准路径每次绘制的参数上传增量 | +3（三个业务参数按名上传，GLSL 中无同名 uniform，被驱动忽略；其余打包值普通图片本来就会上传）——推算，待实测 |
| B4 | 连续同纹理的 64 张九宫格图片（支持 SSBO） | 1 个批次，1 次绘制 |
| B5 | 静止帧 | 无参数重算；相对同布局的普通图片无 GL 调用增量 |
| B6 | 1920×1080 的九宫格背景（默认窗口尺寸，`include/morrow/WindowInfo.h:56-57`），片元着色耗时增量 | ≤ 0.5 ms（暂定值，台架实测后复核） |
| B7 | 1920 宽面板的边框边界 | 与设计位置的误差不超过 1 个物理像素 |
| B8 | 每个材质的程序数量 | 不超过 2 个（标准与 SSBO 各一），与现状一致；记录首个九宫格材质的首次编译耗时 |
| B9 | 64 个九宫格控件满屏场景，相对同布局的普通图片 | 帧耗时增量 ≤ 1% |
| B10 | 原先由 `MRNinePatch` 承担的场景改用 `MRImage` 九宫格后 | 每个控件每帧 `RenderItem` 由 9 个降为 1 个，Widget 由 10 个降为 1 个 |

B8 的补充：QNX 上 shader 二进制缓存默认开启（`include/morrow/RenderDeviceOptions.h:24-29`，
键为驱动标识 + 完整源码的内容哈希，`src/renderer/device/GLRenderDevice.cpp:587-609`），
新 shader 首次编译后落盘，之后的冷启动直接加载二进制。

## 六、风险与对策

| 风险 | 等级 | 对策 |
|---|---|---|
| `setShader` 不重建 program，九宫格开关后仍用旧 program | 高 | Phase 0 先修（§2.5 第 1 条）；验收覆盖"运行期开 → 关 → 再开" |
| 绑定声明写错槽位，且没有 reflection 校验兜底 | 中 | G11；用非对称切图逐槽位目视核对；DebugDemo 批次统计确认无护栏告警 |
| 目标板驱动编译新 shader 失败（highp 声明、`discard`） | 中 | 实施第一步先在台架上编译并运行该 shader（Phase 0）；新增的 GLSL 特性只有精度声明与一个 varying，实例结构体未变、无位运算 |
| mediump 精度导致边框边界偏移或抖动 | 中 | G4；B7 |
| 惰性纹理的尺寸尚未就绪就换算参数 | 中 | 换算前 `prepare()`；宽高为 0 时退回普通图片并只报一次 |
| 移除 `MRNinePatch` 后存量业务代码与旧场景失效 | 中 | 应用侧按 §4.6 迁移；编辑器保留类型别名；随 minor 版本释放并登记迁移表 |
| `setScissor` 存下源矩形后与现有 UV 写入不一致 | 低 | 同一次调用里同时写 UV 与源矩形，保持同一组数值 |
| 平铺接缝出现混合色线 | 低 | 半纹素收口（§4.4） |
| 图集切图无留白时边缘串色 | 低 | 素材四周留白；必要时对 UV 做区域内的半纹素钳制（§4.7） |
| 图集页纹理为最近邻采样，九宫格边区拉伸有锯齿 | 低 | 存量行为，普通图集图片同样如此，不是回归；单独评估（§2.5 第 4 条） |
| 缩小显示时中心区有锯齿 | 低 | 引擎没有 mipmap，普通图片同样如此，不是回归 |

## 七、实施步骤与验收

### 7.1 分阶段计划

| 阶段 | 内容 | 预估 |
|---|---|---|
| Phase 0 前置修复与台架验证 | 修 §2.5 第 1、2 条；在目标板上编译并运行 `image_nine_patch` 骨架，确认 highp 声明、`discard`、新增 varying 可用 | 1~1.5 人日 |
| Phase 1 核心能力 | `common/nine_patch.glsl` 与 `image_nine_patch.*`；`NinePatchImageSSBOLayout`；`MRImage` API 与参数重算；移除 `MRNinePatch`（引擎、公共入口清单、编辑器三处、旧场景别名）；编辑器为 `MRImage` 增加九宫格属性；ImageDemo 新增九宫格卡片；DebugDemo 补批次断言 | 4.5~6.5 人日 |
| Phase 2 平铺与图集 | TILE / TILE_FIT 用例；`AtlasParser` 解析帧字段；`TextureRegion` 元数据；图集区域自动启用 | 2~3 人日 |
| Phase 3 控件接入 | `MRTextureButton`、`MRButton` 接入 | 2~3.5 人日 |

合计 9.5~14.5 人日。TILE 与 TILE_FIT 的算法随 Phase 1 的公共块一起落地，Phase 2 只补
用例与图集部分。`MRNinePatch` 的移除与 `MRImage` 九宫格能力放在同一阶段落地，
避免中间出现没有九宫格可用的版本。

### 7.2 验收方式

仓库内没有单元测试工程，验收分三层：

- **批次统计**：DebugDemo 的 `--report-json` 输出 `BatchStatistics` 并断言批次验收
  （`samples/DebugDemo.cpp:5-7`），覆盖 B1、B4、B10；
- **目视核对**：ImageDemo 卡片覆盖拉伸、压缩、平铺、中心区开关与叠加；
- **目标板实测**：B3、B5~B9 在 QNX 目标板上记录，格式对齐各设计文档的回归记录。
  台架探针可放 `probes/`（`CMakeLists.txt:147`，默认构建）。

### 7.3 验收清单

评审待确认项已全部落定（§0.2），本节只列验收清单：

- [ ] 普通图片回归：ImageDemo 现有 6 张卡片显示不变；B1 成立；
- [ ] 运行期开关：九宫格开 → 关 → 再开，每次显示正确（§2.5 第 1 条的修复验证）；
- [ ] 拉伸：四角不变形，边区单向拉伸，中心区双向拉伸；尺寸动画过程中无闪烁；
- [ ] 尺寸不足：控件小于边框之和时四角等比缩小，无裁切（G6）；
- [ ] 平铺与整数平铺：两种模式显示正确，接缝处无混合色线；
- [ ] 中心区开关：关闭后中心区透明，边框正常；
- [ ] 叠加：圆角 + 九宫格、`setScissor` + 九宫格、图集区域 + 九宫格均正确（G8）；
- [ ] 合批：64 张同纹理九宫格图片为 1 个批次（B4）；交错时批次数符合 §4.8；
- [ ] 实例化批次：批内多个九宫格控件且参数各不相同时，每个控件显示正确；
- [ ] 变体隔离：同一纹理既用于九宫格图片又用于普通图片时，两者互不影响；
- [ ] 惰性加载：`setImageUrl` 的纹理首次显示即为九宫格效果；
- [ ] 宽面板精度：1920 宽面板左右边框边界满足 B7；
- [ ] 编辑器：`MRImage` 节点可设置九宫格属性并正确显示；节点目录里不再有 `MRNinePatch`；
- [ ] 旧场景：含 `MRNinePatch` 节点的场景文件仍能加载，显示符合 §4.6 的行为差异；
- [ ] 公共面：M1 / M3 门禁通过；`docs/INTEGRATION.md` 迁移表与 `version.h` 已更新；
- [ ] 参数绑定护栏：合并批日志里没有九宫格相关的 `LOG_W`（G11）；
- [ ] 性能：B3、B5~B10 在目标板实测并记录。

### 7.4 落地后的文档同步（已完成）

- `docs/road_map/GODOT_2D_COMPONENT_GAP.md`：九宫格一行已更新为新实现；
- `docs/design/GODOT_2D_EDITOR_GAP.md`：阶段四实施记录处已补移除注记（记录本身保留）；
- `docs/INTEGRATION.md`：迁移对照表已增加 `MRNinePatch` 一行；`include/morrow/version.h` 已升到 0.2.0；
- `docs/ARCHITECTURE.md`：SSBO 路径的 layout 清单已补 NinePatchImage / ButtonNinePatch；
- `docs/samples/ImageDemo.md`、`docs/road_map/README.md`（待验证登记）：已同步。

## 八、实施记录（2026-12-17）

Phase 0 ~ 3 按 §7.1 分四笔提交落地（`880bb6c` / `70189f1` / `8083807` / 本笔）。

### 8.1 与评审稿的实现差异

1. **着色器统一（§4.9 的收窄）**：评审稿计划 `MRButton` 单独新增 shader。
   实施时发现 `image_nine_patch.frag` 乘 `instanceColor()` 后即为按钮语义——
   普通图片绑定默认 (1,1,1,1)（无变化），按钮绑定状态底色（悬停 / 按下 /
   禁用染色照常生效）。因此**只有一个九宫格 shader**，映射函数与采样路径
   全引擎一份拷贝；layout 两份：`NinePatchImageSSBOLayout`（MRImage /
   MRTextureButton）与 `ButtonNinePatchSSBOLayout`（MRButton，color0 绑定
   材质参数 `color`），layout 名不同（image_nine_patch / button_nine_patch）
   天然不混批。
2. **`Material::removeVector` / `removeFloat`（新增）**：控件回退到非九宫格
   路径时清理 patch* / displaySize / useTexture 等不再适用的参数——SSBO
   合批参数绑定护栏只认绑定表消费的参数，残留参数会告警（G11 的配套）。
3. **`MRTextureButton` 的 `displaySize` 仅在九宫格激活时写入**：`texture_button`
   布局的 geomAttr 只绑 alpha，静态写入 displaySize 同样会触发护栏。
4. **`MRButton` 九宫格激活时背景网格不内缩**（§4.9 遗留的"映射基准"问题按
   此落地）：网格改为全尺寸，`displaySize` 即网格尺寸，与
   `image_nine_patch.vert` 的像素坐标推导对齐；回退普通路径时恢复 borderWidth
   内缩。九宫格激活期间还会移除 `useTexture` 参数（该变体必有纹理）。
5. **编辑器属性**：`MRImage` 节点增加 `inset`（四边同值，默认 0）；轴向模式
   与中心区开关未入编辑器（需要时再加）。旧场景 `MRNinePatch` 节点按别名
   实例化为 `MRImage`，`inset` 转四边边框。
6. **ImageDemo 按评审意见重排**：五卡集中展示（一张卡片多个功能点），整体
   排版压回 1920×1080（两行 330 高能力卡 + 一行 210 高平铺卡）；九宫格素材
   用 `bg_toast.png`（436×120，边框 8px，拉伸卡片垫深色 `MRColor` 面板保证
   浅色描边可见）；平铺卡片用程序化圆点切图（24px 周期，四角纯色确认不变形）。

### 8.2 桌面验收（Windows / GLFW，mingw）

- 基础基准：DebugDemo `--report-json` 保持 14 items / 5 batches / 1 SSBO /
  5 draws，普通图片路径零变化（G1）；
- 九宫格批次：`DebugDemo --nine-patch` 64 张参数各异的九宫格图片
  → 1 个批次 / 1 次 draw（B4 达标）；
- 抓窗核对：拉伸 / 空心（中心区丢弃）/ 14×14 退化压缩 / 横纵平铺与双轴 /
  图集 split 自动启用（与手动 API 显示一致）/ 控件接入（MRTextureButton
  五态同图、MRButton 底色染色背景）；运行日志 0 error；
- 运行期 shader 切换（开 → 关 → 再开）依赖 Phase 0 的 `setShader` 程序
  重建修复，验证通过。

### 8.3 待办（QNX 台架，随硬件执行）

- Phase 0 台架项：`image_nine_patch` 变体（highp 声明、`discard`、新增
  varying）在目标板驱动上编译运行；
- B3 / B5 ~ B10 实测，B6 暂定值（0.5 ms）复核；
- 已登记 `docs/road_map/README.md` §2 待验证。

## 附录 A：未采用的方案

**延续 9 图拼合并补齐能力（方案 A）**：见 §3。对象数与每帧 CPU 开销是现有实现固有的，
补齐平铺、中心区开关都要回到子控件排列上解决。

**保留 `MRNinePatch` 作为兼容封装（第 1 版的取舍）**：内部由 9 个子控件改为 1 个，
API 不变。评审否决：九宫格是 `MRImage` 的能力，保留独立控件等于让每个自带背景图的
控件都要再配一个组件。

**在 `image_normal` 内做 uniform 分支**：见 §3.1。普通图片每个片元多一次分支判断，
且要改动全部图片共用的 shader 文件，回归面是整个图片路径。

**材质变体（宏开关）**：见 §2.4 第 1 条。需要新增宏的写入点，并改造 `isEqual` 与 hash，
否则只差宏的材质会错批；公共 API 也要随之开口。

**片元内用 `textureSize()` 取源尺寸**：省去 CPU 侧的 `prepare()`，但压缩纹理
（basis / ktx2 转码为 ETC2）上的返回语义依赖驱动，且 CPU 侧无法校验边框是否越界。

**wrap mode 设为 REPEAT 实现平铺**：设备层有三处硬编码的 `GL_CLAMP_TO_EDGE`
（`GLRenderDevice.cpp:411-412、525-526、1061-1062`），且 wrap 是纹理级状态，
同一张纹理既平铺又整图使用时会互相影响。着色器内取模没有这些问题。

**新增专用的实例结构体**：统一布局下实例仍是 144 字节；若为九宫格单列结构体，
实例会增大到 192 字节，还要破坏"全部 UI 组件共用一个结构"的约定。

## 附录 B：术语

| 术语 | 含义 |
|---|---|
| 边框（margin） | 以源图像素表示的四条边框宽度，四角由它圈定 |
| 源区域 | 参与映射的纹理范围：整张纹理、图集 region 或 `setScissor` 的矩形 |
| STRETCH | 边区与中心区按比例拉伸 |
| TILE | 边区与中心区按源图尺寸重复平铺，末尾一份可能被截断 |
| TILE_FIT | 平铺份数取整，每份略微缩放，不出现截断 |
| `drawCenter` | 是否绘制中心区 |
| 槽位 | 统一实例布局里的一个 `vec4` 字段（`color0 / color1 / geomAttr / stateAttr / extraAttr`） |
| 绑定声明 | 一份 `SSBOLayout` 字段表，描述"哪个材质参数填哪个槽位的哪个分量"，SSBO 填充与标准路径打包共用 |
| 纹素（texel） | 纹理的一个像素 |
