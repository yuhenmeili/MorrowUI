# MorrowUI 编辑器与 Godot 2D 编辑器的功能差距分析

> 状态:规划文档,不改动任何代码。结论基于 2026-10-31 的 `dev` 分支代码核查(文件:行号均以当日工作区为准)。
>
> **状态更新(2026-10-31 实施至 11-01,分阶段提交)**:六个阶段全部推进完毕(每阶段一次本地提交)。阶段四收尾补齐九宫格(MRNinePatch)与场景切换器;阶段五二期补轨道插值缓动;阶段六落地命令面板(Ctrl+P)、快捷键清单、Output 过滤。**明确不做/暂缓**(见第 7 节与各期实施记录):Basis 编码导入(extern 仅有 transcoder)、远程调试 IPC、多文档 Tab(以会话缓存切换器替代)、曲线编辑/动画事件轨、动画编辑撤销、编辑器 i18n、StyleBox 独立资源体系(以 .theme + 控件属性覆盖替代)。功能验证待人工测试。
>
> 关联文档:
> - `docs/road_map/GODOT_2D_COMPONENT_GAP.md` —— 运行时**组件**层面对照 Godot 2D 的缺口(本文不重复其内容);
> - `docs/design/EDITOR_DESIGN_PROPOSAL.md` —— 编辑器整体架构设计提案(本文在其之上做功能级差距细化);
> - `docs/ARCHITECTURE.md` —— 引擎与编辑器架构上下文。

## 1. 文档目的

回答两个问题:

1. MorrowEditor 目前**已经有什么**(以代码为准,不凭印象);
2. 相比 **Godot 编辑器的 2D 部分**(2D 视口 + Control/UI 编辑 + 相关编辑器基础设施),还缺什么、按什么优先级补、落点在哪些文件。

每个差距项给出:Godot 的行为 → MorrowUI 现状(代码证据)→ 实现建议(落点文件)→ 优先级(P0/P1/P2)与粗估工作量。

## 2. 对比范围与前提

- 对比对象是 **Godot 4.x 的 2D 编辑器**:2D 视口编辑、Control/CanvasItem 编辑、Inspector、场景树、动画编辑器、主题系统、资源导入、多分辨率预览等;
- MorrowUI 是 HMI/UI 引擎,因此 Godot 的 **TileMap、2D 物理、Skeleton2D/Bone2D、Navigation2D** 等游戏向能力不纳入差距(见第 7 节);
- 脚本系统遵循 `EDITOR_DESIGN_PROPOSAL.md` 的前提:逻辑语言是 C++,走"改代码 → 重新编译 → 重启预览"工作流,第一阶段不做运行时脚本,Godot 的脚本编辑器/调试器只作为远期参考;
- 工作量为**粗估人日**(单人,含自测,不含跨平台适配)。

## 3. 现状总览:MorrowEditor 已具备的能力

编辑器约 9,900 行,无第三方 UI 框架,全部用本库控件自绘。面板布局为:顶部工具栏 + 左 Scene 树 + 中 Viewport + 右 Inspector + 底部 FileSystem/Output/Build。

| 能力域 | 已实现内容 | 证据 |
|---|---|---|
| 视口点选 | 左键命中检测(逆序取最上层),Ctrl 加选 | `editor/panels/ViewportPanel.cpp:164-179,308` |
| 选中反馈 | 橙色边框(随缩放补偿线宽)+ 8 个圆形手柄 | `ViewportPanel.cpp:57-104` |
| 8 向缩放 | `ResizeHandle` 8 方向,命中半径检测,拖拽改 position+size(最小 1px) | `ViewportPanel.cpp:200-219,335-373` |
| 拖拽移动 | 位移除以 zoom;多选整体移动 | `ViewportPanel.cpp:374-384`;`editor/scene/EditorSession.cpp:104-120` |
| 视口导航 | 滚轮缩放(0.2~5.0,光标锚定),中键平移 | `ViewportPanel.cpp:264-287` |
| 属性面板 | 固定集(position/rotation/scale/size/visible 等)+ 节点自带属性;bool→复选框,Vector/Color→分量输入,数值校验;资产引用选择器;Material 资产可编辑 shader 与属性;多选 `<mixed>` 占位 + 批量写入;资产拖放指派 | `editor/panels/InspectorPanel.cpp:281-452,524-531`;`editor/EditorShell.cpp:445-537` |
| 场景格式 | 类 INI 文本格式:`[node]` + `property = 值`,支持 Vector/Color/Rect/Enum/`resource()`/`sub_resource()` 引用 | `editor/scene/SceneDocument.cpp:173-342` |
| 场景树 | 行内重命名、拖拽改父级(环检测)、右键菜单(Add/Rename/Delete) | `editor/panels/SceneTreePanel.cpp:151-216`;`EditorShell.cpp:246-258` |
| 新建节点 | 搜索 + 分类树 + 描述对话框,45+ 类型 6 分类 | `editor/ui/CreateNodeDialog.cpp`;`editor/scene/NodeTypeCatalog.cpp:44-104` |
| 撤销/重做 | 命令模式,7 种命令,拖拽/连改自动合并 | `editor/commands/CommandHistory.cpp:213-282` |
| 资源管理 | 文件树/网格切换、过滤、排序、缩略图(LRU)、监视器轮询、`.import` 元数据、右键新建 Material/Shader/文件夹 | `editor/panels/FileSystemPanel.cpp`;`editor/assets/AssetDatabase.cpp:49-67,226-288` |
| 构建/运行 | Windows CreateProcess + cmake 配置/构建/运行,Job Object 强杀,诊断正则解析,BuildPanel 状态机,运行前自动存场景 | `editor/build/BuildQueue.cpp:77-270`;`editor/panels/BuildPanel.cpp:26-69` |
| 界面布局 | Dock 比例 + Tab 顺序持久化(`.morrow/editor.layout` v3),Tab 跨区拖放 | `editor/layout/EditorLayoutController.cpp:31-153` |

一句话评价:**"面板框架 + 单场景静态编辑"已成型,"编辑手感、布局表达、动画、主题、真实导入"是五大空洞**。

## 4. 差距总览表

| # | 领域 | 与 Godot 2D 的差距 | 优先级 | 粗估 | 状态 |
|---|---|---|---|---|---|
| 1 | 视口编辑手感 | 旋转 gizmo、方向键微调、框选、锁定、F 聚焦、点击穿透选择 | **P0** | 5~7 人日 | ✅ 已实施(除 Alt 穿透选择) |
| 2 | 吸附与参考线 | 网格吸附、智能对齐线、标尺、可拖参考线(钩子已有死代码) | **P0** | 6~8 人日 | ✅ 已实施 |
| 3 | 复制粘贴 | Ctrl+C/V/D、右键菜单(副本命令已写好未接 UI) | **P0** | 2~3 人日 | ✅ 已实施(含 Ctrl+X) |
| 4 | Inspector 控件 | 颜色选择器、滑块、枚举下拉、重置默认、属性搜索、折叠记忆 | **P0** | 8~10 人日 | ✅ 已实施(2026-12-02 取色器升级为 Godot 式 MRColorPicker,复选框改描边框+对勾) |
| 5 | 锚点与自适应布局 | anchors/margins/pivot/grow 全套缺失(最大结构差距) | **P0(分阶段)** | 20~30 人日 | ✅ 主体已实施(A 运行时 + B 编辑器 + C 可视化;grow 方向未做) |
| 6 | 节点属性覆盖面 | 45+ 控件只有 3 个能在编辑器改自有属性 | **P1** | 10~15 人日 | ✅ 已实施(17 类控件 50+ 属性;特效组件参数未覆盖) |
| 7 | 多选对齐/分布 | 对齐左右上下/居中、等距分布工具栏 | P1 | 2~3 人日 | ✅ 已实施 |
| 8 | 多场景/实例化 | 多文档 Tab、场景嵌套实例化(instance 子场景) | P1 | 8~12 人日 | ✅ 已实施(实例化 + Godot 式场景页签:Open/页签"+"/FileSystem 双击打开、脏标记、关闭确认;2026-12-03 新建场景改为未落盘页签 + Ctrl+S 系统原生"另存为"对话框) |
| 9 | 主题与样式 | Theme/StyleBox/九宫格/覆盖体系缺失 | P1 | 15~20 人日 | ✅ 已实施(.theme 主题+基类继承+MRNinePatch 九宫格;独立 StyleBox 资源体系暂缓) |
| 10 | 动画时间线 | 无关键帧/时间线/dope sheet(库已有 Tween) | P1 | 20~30 人日 | ◐ 一期已实施(轨道/键帧/播放头/实时预览/运行时播放;曲线/事件轨/easing 待做) |
| 11 | 分辨率/安全区预览 | 设备预设、安全区叠加、横竖屏(车机刚需) | P1 | 4~6 人日 | ✅ 已实施(6 预设含横竖屏;安全区为固定百分比红条,自定义配置待做) |
| 12 | 真实资源导入 | 目前导入=逐字节拷贝;Basis/字体/图集转换未做 | P1 | 10~15 人日 | ⏸ 暂缓(extern 仅含 basisu transcoder 无 encoder,需引入编码器库) |
| 13 | 日志与诊断 | Output 仅 6 行上限、无过滤、无跳转 | P1 | 2~3 人日 | ◐ 部分(500 行环形 + Clear + 子串过滤;诊断跳转待做) |
| 14 | 远程调试 | 运行中场景树/属性检视(Godot Remote) | P2 | 8~12 人日 | ⏸ 暂缓(IPC 方案需单独设计) |
| 15 | 编辑器基础设施 | 命令面板、快捷键自定义、编辑器设置、UTF-8、i18n | P2 | 6~10 人日 | ◐ 部分(命令面板 Ctrl+P+快捷键清单+UTF-8 已做;自定义/设置/i18n 暂缓) |

## 5. 分领域差距与建议

### 5.1 视口编辑手感(P0)

| Godot 行为 | MorrowUI 现状 | 差距 |
|---|---|---|
| 工具栏 Select/Move/Rotate(/Scale) 模式切换(Q/W/E/R) | 无模式概念,移动与 8 向缩放常驻 | 缺**旋转 gizmo**;rotation 只能 Inspector 数值改(`SceneInstantiator.cpp:296-303`) |
| 方向键微调,Shift+方向键大步进(= 网格步长) | 键盘只处理 Esc/F3/Delete/Enter/Ctrl+S/Z/Y(`EditorShell.cpp:627-703`) | 缺方向键微调 |
| 拖框橡皮筋多选(rubber band) | 只有点选 + Ctrl 加选 | 缺框选 |
| Lock/Unlock(锁定后在视口不可选中,场景树仍可选)、Group | 无 | 缺锁定/分组 |
| F / Shift+F 聚焦选中节点,使视口居中缩放 | 无 | 缺聚焦 |
| Alt+右键(或点击重叠时)弹出该位置节点列表选择 | 无,逆序取最上层(`ViewportPanel.cpp:164-179`) | 缺穿透选择 |
| Ctrl+拖拽临时禁用吸附 | 无吸附,自然无 | 随 5.2 一起做 |

**实现落点:**

- 旋转 gizmo:在 `ViewportPanel` 的手柄体系上新增第 9 个手柄(控件上方圆形,拖拽绕 pivot 计算角度),写入 `SetNodeRectCommand` 或新增 `rotation` 合并命令;多选时对各自 pivot 旋转。世界矩阵已含旋转(`ViewportPanel.cpp:107-158`),渲染侧无障碍;
- 方向键微调:扩展 `EditorShell::handleKeyEvent`,方向键对选中集发 `SetNodeRectCommand`(可合并),Shift 步进取网格步长(依赖 5.2);
- 框选:`ViewportPanel` 左键点空白进入 rubber band 绘制(用 previewCanvas 画半透明矩形),抬键时与各节点世界矩形求交;
- 锁定/分组:节点文档加 `locked`/`grouped` 标志位(场景格式新增 property 即可,`SceneDocument` 读写天然支持),命中检测跳过 locked;场景树行画锁图标;
- F 聚焦:把视口 pan/zoom 目标设为选中节点并集矩形(现有滚轮缩放已支持任意 zoom 值,复用即可)。

### 5.2 网格、吸附、标尺与参考线(P0)

现状:**完全缺失,且留有死代码**——`ViewportPanel::refreshGuides()` 只移除 previewCanvas/previewGrid 从不创建(`ViewportPanel.cpp:221-233`),`gizmoSnap` 字段声明后从未使用(`editor/scene/SceneEditorModel.h:30`)。说明原设计预留了位置但未实施。

| Godot 行为 | 建议的 MorrowUI 对应 |
|---|---|
| 网格吸附(Snap to Grid)+ 可配置步长 | 视口工具栏:吸附开关 + 设置弹出(grid step 默认 10px);拖拽/缩放/微调时对 position/size 取模吸附 |
| 智能对齐线(Smart Snap):吸附到其他节点边缘/中线/顶点,显示紫色对齐线 | 拖拽时收集同父与相邻节点的边缘/中线候选,差值 < 阈值(约 6px/zoom)时吸附并画线(previewCanvas) |
| 标尺(Rulers):视口上/左边缘像素刻度 | 视口绘制层画刻度,数值随 pan/zoom 换算 |
| 参考线(Guides):从标尺拖出,橙色线,随场景保存;Clear Guides | `refreshGuides()` 补上创建逻辑;参考线存到 `.scene` 文件新增 `[guides]` 段(格式向后兼容:无段不报错) |
| Snap Relative / 旋转步进 / 缩放步进 | 二期再加,先做位移吸附 |

**建议顺序:**网格吸附(最小可用)→ 参考线 → 标尺 → 智能对齐线(工作量最大,体验收益也最大)。

### 5.3 锚点与自适应布局(P0,最大结构差距)

这是与 Godot Control 体系的**根本性差距**,不只是编辑器问题:

- 现状:布局表达只有 `position + size`,世界矩形 = 父级 position 累加(`SceneEditorModel.cpp:161-189`);HBox/VBox/Margin 等容器虽存在于库中(`include/morrow/layout/`),但**编辑器侧没有锚点/边距/枢轴概念**,控件不随画布尺寸自适应;
- Godot:Control 有 anchors(0~1 四边锚点)+ offsets(margins)+ pivot_offset + grow 方向 + size_flags(expand/fill/shrink),编辑器提供锚点预设下拉(Full Rect / Center / Top Left…)、视口内锚点手柄拖拽、容器选中时的间距手柄;配合容器实现任意分辨率自适应;
- 车机场景多分辨率/横竖屏是刚需,没有这套系统,"预览不同分辨率"也无从谈起(见 5.11)。

**分阶段建议:**

1. **阶段 A(运行时,先行)**:Widget/Transform 增加 anchors + offsets 计算:父尺寸变化时按锚点重算自身 rect;先支持非容器父级下的锚点布局(容器内仍由容器管);
2. **阶段 B(编辑器)**:
   - Inspector 新增 Layout 分组:锚点预设下拉(枚举控件,依赖 5.4)+ 四边 offset 数值;
   - 视口选中节点画锚点指示(父矩形内绿色锚点标记,Godot 风格),锚点预设按钮放视口工具栏;
   - `SceneDocument` 序列化 anchors/offsets(纯新增 property,格式兼容);
3. **阶段 C**:容器属性(间距、对齐、margin)进 Inspector,选中容器时视口显示间距 gizmo(Godot 选中 HBox 会显示间距手柄)。

**注意**:`GridContainer` 目前是空壳类(`include/morrow/layout/GridContainer.h:9-14`),若要做布局系统增强,建议库侧先补齐该容器。

### 5.4 Inspector 属性编辑(P0)

现状痛点:Color 是 4 个文本框(`InspectorPanel.cpp:373-419`),无数值滑块,无枚举下拉(只有资产选择菜单)。

| Godot 行为 | MorrowUI 现状 | 建议 |
|---|---|---|
| 颜色选择器弹出(HSV/色板/十六进制/吸管) | ~~4 个 RGBA 文本框~~ ✅ `MRColorPicker` + `MRColorPickerPopup`(公共层,编辑器与业务都能用):SV 方块 + 明度条、RGB/HSV 通道滑块 + 数值输入、HEX、新旧预览、预设 + 最近使用;吸管未做 |
| Range 属性显示滑块 + 数值(可设 min/max/step) | 纯文本输入 + 数值校验 | 属性 schema 增加 min/max/step 元数据,渲染 `MRSlider`+`MRLineEdit` 组合 |
| 枚举属性下拉(int with enum hints) | 无 | 复用 `MROptionButton` 做属性下拉;`SceneDocument` 的 Enum 值格式已支持(`SceneDocument.cpp:68-79`) |
| 属性值"重置为默认"按钮 | 无 | 属性 schema 记录默认值,偏离时显示 ↺ 按钮,点击发 SetNodePropertyCommand |
| 属性搜索过滤 / 分类折叠(记忆状态) | 固定 4 组分组,无折叠 | 折叠状态存 `.morrow/editor.layout` 或独立 UI 状态文件 |
| 属性右键:复制/粘贴属性值 | 无 | `applyValue` 已支持批量写,补剪贴板序列化即可 |
| Pin Inspector(切换选中不换面板) | 无 | 二期 |
| 属性旁钥匙按钮(插关键帧,配合 AnimationPlayer) | 无动画系统 | 随 5.8 一起 |

**属性 schema 是核心改造点**:当前 schema 由 `SceneEditorModel.cpp:27-45` 硬编码返回,建议演化为"节点类型注册属性描述符表"(名称/类型/范围/枚举值/默认值/分类),Inspector 与 `SceneInstantiator` 共用同一张表,一次性解决 5.4 与 5.11 两个问题。

### 5.5 场景树与多文档编辑(P1)

| Godot 行为 | MorrowUI 现状 | 差距与建议 |
|---|---|---|
| 多场景多 Tab 编辑、最近文件 | ~~单场景单文档,`--scene` 参数指定~~ ✅ 视口顶栏场景页签(2026-12-03):工具栏 Open / 页签"+" 选场景,FileSystem 双击 .scene;会话缓存含撤销历史,脏标记 + 关闭二次确认 | 最近文件菜单未做 |
| 新建场景 = 未保存场景,Ctrl+S 弹"另存为"选目录与文件名 | ~~"+" 直接落盘为 `NewSceneN.scene`,Ctrl+S 静默覆写~~ ✅ 2026-12-03:新场景为页签 `(unsaved) *`,Ctrl+S 弹 **Windows 原生保存对话框**(IFileSaveDialog);Ctrl+Shift+S / 命令面板 "Save Scene As..." 另存为 | — |
| 场景实例化:instance 子场景为节点,引用而非拷贝 | 无(只有平铺节点树) | `.scene` 已有 `external_resource`,可扩展 `instance_node path="xxx.scene"`;实例节点只读、可"打散"(detach 为副本);编辑器打开子场景新 Tab。这是做大型 UI(多页面复用)的必要能力 |
| 远程树(Debugger→Remote,运行时检视) | 无 | P2,见 5.14 |
| 场景树过滤、批量折叠/展开 | 无 | 小改进,顺手做 |
| Save Branch as Scene | 无 | 依赖实例化做完后自然获得 |

### 5.6 复制/粘贴/副本(P0,成本最低收益最快)

`DuplicateNodeCommand` 和 `EditorSession::duplicateNode` **已经写好但没有任何调用点**(grep 全编辑器无引用,`CommandHistory.h:126-138`、`EditorSession.cpp:144-149`)。建议:

- Ctrl+C/X/V + Ctrl+D 快捷键(`EditorShell::handleKeyEvent`);
- 场景树右键菜单加 Cut/Copy/Paste/Duplicate 项;
- 跨场景粘贴:剪贴板存节点子树序列化文本(直接复用 `SceneDocument` 的 writer 输出),粘贴时重新分配 id;
- 粘贴位置偏移(8,8)避免完全重叠。

粗估 2~3 人日,是全表性价比最高的一项。

### 5.7 主题与样式系统(P1)

现状:**无 Theme/StyleBox 概念**(全库 grep 无匹配);控件外观由各控件 setter 硬编码;场景格式里虽有 `[sub_resource type="Style"]` 但只对 MRButton 生效且仅 `background_color`/`corner_radius` 两个键(`SceneInstantiator.cpp:428-453`),Inspector 无 Style 编辑 UI。

Godot 对照与建议:

| Godot | 建议的 MorrowUI 路线 |
|---|---|
| Theme 资源(项目级默认主题 + 类型变体) | 新增 `.theme` 资产:类型→属性表(颜色/常量/字体/字号/圆角/九宫格图),项目 `.morrow` 文件引用默认主题 |
| StyleBox(Flat/Texture 九宫格/Line) | Style 对象两种:FlatStyle(色+圆角+边框)+ NinePatchStyle(纹理 + 九宫格 inset);**九宫格是 UI 皮肤刚需**,对应 `GODOT_2D_COMPONENT_GAP.md` 里列的缺口 |
| 控件级 theme_override | 场景 property 直接覆盖主题键(现有 property 机制可表达) |
| Theme Editor 面板 | 新 Dock 面板:类型列表 + 属性表 + 实时预览控件农场;一期可先做"主题资产在 Inspector 可编辑 + 视口实时生效",面板二期 |

主题系统与 5.11(属性覆盖面)有耦合:建议先做属性描述符表,再做主题。

### 5.8 动画系统(P1,工作量最大的单项)

现状:编辑器是**纯静态编辑器**,无时间线、无关键帧面板。库侧已有:Tween 补间(`include/morrow/helpers/Tween.h`)、帧动画 `MRFrameAnimation`、GLTF 关键帧控制器(3D 侧)。特效组件(FlowingLight/Bounce/Gears 系)可摆进场景但参数不可调。

Godot 的 AnimationPlayer 是"属性关键帧 + dope sheet + 曲线 + 方法调用轨"的完整体系。建议按最小可用集分两期:

- **一期(最小时间线)**:
  - 新增 `MRAnimationPlayer` 节点类型 + `.scene` 内动画数据(`[sub_resource type="Animation"]`:轨道 = 节点属性路径 + 时间/值采样点,线性/缓动插值);
  - 编辑器底部新增 Animation Dock:时间轴、播放/暂停/停止、选中节点属性关键帧化(K 按钮)、dope sheet 网格(轨道×时间)、关键帧拖动;
  - 运行时播放:复用 Tween 插值引擎采样属性写入;
  - 播放预览:编辑器内实时循环播放(不进 Build 流程);
- **二期**:曲线编辑(贝塞尔)、动画事件轨(回调帧)、多动画切换/混合。

**切入口建议**:属性描述符表(5.4)先行,因为"哪些属性可关键帧化"由它定义。

### 5.9 资源导入与资产管理(P1)

现状:导入是 **Phase 1 占位**——artifact 只是源文件逐字节拷贝到 `.morrow/imported/<assetId>/<platform>/`,无任何转换(`editor/assets/ImportQueue.cpp:76-95` 注释明示)。资产识别支持 png/jpg/basis/otf/gltf/glsl/mat/wav 等(`AssetDatabase.cpp:49-67`)。

| Godot 行为 | 建议的 MorrowUI 路线 |
|---|---|
| 纹理导入:VRAM 压缩、mipmap、preset | 对接工具链:PNG/JPG → **Basis/KTX2 转码**(库已支持 basis/ktx2 魔数嗅探,见 ARCHITECTURE.md 装配章节),`.import` 里记录 preset;离线调用 basisu 工具进程 |
| 字体导入:烘焙参数 | SDF 字形图集的字体预烘焙参数化(点阵尺寸/spread/字符集);字符集配置对车机(中文大字表)尤其重要 |
| 图集:AtlasTexture 引用 | 库已有 TextureAtlas + 图集生成脚本(tools/),编辑器缺 UI:新建图集资产 → 拖入纹理 → 生成 .atlas + 预览;Inspector 引用图集 region |
| 音频导入 | 格式转码暂缓,先保持拷贝 |
| 重导入/批量重导入 | `.import` 已有元数据与哈希,补"右键→Reimport" |

优先级:**纹理转码 > 图集 UI > 字体烘焙**。

### 5.10 多分辨率与安全区预览(P1,车机刚需)

现状:视口随面板尺寸自适应(`ViewportPanel.cpp:235-248`),无设备预设、无安全区、无安全区叠加;分辨率只影响运行器窗口(`SceneRuntime.cpp:107-108`)。

建议:

- 视口工具栏新增预览下拉:项目基准分辨率 + 常见车机/手机预设 + 自定义;选中后视口内画**固定分辨率画布框**(居中,画布外压暗),实时演示锚点布局效果(依赖 5.3);
- 横竖屏切换按钮(宽高对调);
- **安全区叠加**:按预设(刘海/挖孔/圆角仪表造型)画半红叠加层,并可勾选"将安全区作为锚点参考";`ProjectSettings` 已有 platform 字段可挂安全区配置;
- 依赖关系:无锚点系统时此功能只能"看",有锚点后才能"验",故排在 5.3 之后。

### 5.11 节点属性覆盖面(P1,质量型差距)

现状对比刺眼:可创建 45+ 种节点(`NodeTypeCatalog.cpp:44-104`),但编辑器真正能编辑自有属性的只有 **MRButton/MRLabel(text/font_size)和 MRImage(texture_asset)**,其余控件属性改动会报 "unsupported property"(`SceneInstantiator.cpp:379-492`)。也就是说 Slider 不能调范围、ProgressBar 不能调值、HBox 不能调间距、特效组件参数全部不可调。

建议:

1. 建立"节点类型→可编辑属性"注册表(属性描述符:名称/类型/范围/默认值),Inspector 渲染、场景序列化、SceneInstantiator 应用三处共用;
2. 按高频排序补齐:容器类(间距/对齐/margin)→ 文本类(对齐/自动换行/富文本)→ 滑块/进度/SpinBox(范围/步进/当前值)→ 滚动(滚动条策略)→ 特效组件参数;
3. 未知属性告警降级:未注册属性不再报错,原样保留序列化(向前兼容手工编辑场景文件)。

### 5.12 日志、诊断与调试(P1~P2)

现状:Output 面板只读且**仅保留最近 6 行**(`OutputPanel.cpp:16-22`),Build 与 Output 共用行缓冲;诊断解析已有(gcc 风格正则,`BuildQueue.cpp:218-270`)。

建议(P1,2~3 人日):行数上限提升到千行级环形缓冲、按级别着色(Error/Warning/Info)、文本过滤框、Clear/复制按钮、诊断行点击定位(文件:行已有解析结果,补 UI 跳转——跳内部资源编辑器或外部编辑器)。

远期(P2):运行时日志通过 SceneRuntime 回传编辑器(进程间管道已存在,stdout 轮询即用)。

### 5.13 远程调试(P2)

Godot 运行时可在 Debugger 检视远程场景树并修改属性。MorrowUI 建议:SceneRuntime 加本地 IPC(命名管道/localhost socket),编辑器连接后:远程树浏览(只读)→ 节点属性实时读 → 可写属性下发(调试期热改属性,不热改代码,与 C++ 前提不冲突)。粗估 8~12 人日。

### 5.14 编辑器基础设施(P2)

| Godot 行为 | MorrowUI 现状 | 建议 |
|---|---|---|
| 命令面板(Ctrl+P,4.2+) | 无 | 二期;命令注册表复用快捷键映射 |
| 快捷键自定义(Editor Settings) | 快捷键硬编码(`EditorShell.cpp:627-703`) | 先做"快捷键清单展示",自定义后置 |
| 编辑器设置 UI | 只有 Configure(项目设置) | 字体大小/主题色/外部编辑器路径等常改项 |
| 多语言编辑器界面 | 英文硬编码;`wide()` 逐字符扩展非 UTF-8(`InspectorPanel.cpp:60-67`) | **先修 UTF-8/中文渲染正确性(P1.5,车机中文必经)**,再谈界面翻译 |
| 翻译/伪本地化预览 | 无 | 场景文本抽表 → CSV/po;伪本地化(加长+重音)测布局溢出,车机多语言刚需 |

### 5.15 未尽小项清单(顺手即可做)

2026-12-02 ~ 12-03 全部完成(见下文实施记录):

- ✅ 场景树行显示可见性眼睛图标(点击切换 visible,场景文件已支持);
- ✅ `NodeTypeCatalog` 补漏:`MRSegmentedButton` 阶段三已入目录、GridContainer 已是完整实现,本次补入 `MRColorPicker`;
- ✅ FileSystem 面板双击 `.scene` 作为页签打开(配合 5.5 多 Tab);
- ✅ 视口右下角显示当前 zoom 百分比与指针画布坐标;
- ✅ 新建节点对话框记住上次分类。

## 6. 优先级路线图

按"手感 → 布局 → 质量 → 资产/主题 → 动画 → 调试/生态"排序:

| 阶段 | 内容 | 条目 | 粗估合计 | 状态 |
|---|---|---|---|---|
| **一:编辑手感** | 让日常摆放控件达到 Godot 基线 | 5.6 复制粘贴(2~3d)→ 5.1 视口手感(5~7d)→ 5.2 吸附参考线(6~8d)→ 5.4 Inspector 控件升级 + 属性描述符表(8~10d) | **21~28 人日** | ✅ 已实施(2026-10-31;2026-12-02 取色器升级为 MRColorPicker) |
| **二:布局表达** | 多分辨率自适应的根本 | 5.3 锚点系统 A/B/C(20~30d)→ 5.10 分辨率/安全区预览(4~6d)→ 5.7 多选对齐分布(2~3d) | **26~39 人日** | ✅ 主体已实施(2026-10-31;grow 方向与安全区自定义待做) |
| **三:内容质量** | 属性与序列化覆盖面 | 5.11 属性覆盖面(10~15d)→ 5.12 日志诊断(2~3d)→ UTF-8 修复 | **12~18 人日** | ✅ 主体已实施(2026-11-01;Output 过滤/跳转与特效参数待做) |
| **四:资产与主题** | 皮肤与管线 | 5.7 主题/StyleBox/九宫格(15~20d)→ 5.9 真实导入(10~15d)→ 5.5 多场景/实例化(8~12d) | **33~47 人日** | ✅ 已实施(2026-11-01;主题+继承+九宫格+实例化;2026-12-03 会话切换器升级为场景页签;Basis 编码导入暂缓) |
| **五:动画** | 让 UI 动起来 | 5.8 动画一期(20~30d) | **20~30 人日** | ✅ 一二期已实施(轨道/键帧/播放头/预览/运行时播放/插值缓动;曲线/事件轨暂缓) |
| **六:调试与生态** | 提效与全球化 | 5.13 远程调试(8~12d)→ 5.14 基础设施(6~10d) | **14~22 人日** | ◐ 部分已实施(命令面板/快捷键清单/Output 过滤;远程调试与 i18n 暂缓) |

### 阶段一实施记录(2026-10-31,dev 分支,已通过 MSYS2 clang64 构建、未提交)

- **5.6 复制/剪切/粘贴/副本**:`DuplicateNodeCommand` 升级为整棵子树克隆;新增 `AddNodesCommand`(批量添加)、`MacroCommand`(组合单步撤销)、`MoveSelectionCommand`(整组平移,多选拖拽/方向键共用,连续合并);`EditorSession` 增加 `copySelection/cutSelection/pasteClipboard/duplicateSelection`(粘贴根偏移 8,8、id 全量重映射);Ctrl+C/X/V/D 快捷键(新增 `TOUCH_KEY_V/X/D/F` 键码与 WGL 映射)与场景树右键菜单接入。
- **5.1 视口手感**:旋转 gizmo(第 9 手柄,绕选中中心,Shift 15° 步进);方向键微调(步长=吸附步长,Shift ×10,长按重复合并为单条撤销);F 聚焦(选中并集适配居中);橡皮筋框选(含 Ctrl 累加,空白点击清选);锁定/解锁(`locked` 属性 + 右键 Toggle Lock + 场景树 `[L]` 标记 + 视口命中跳过)。
- **5.2 吸附系统**:网格吸附(Snap 开关按钮 + Step 循环 1/2/5/10/20/50 + Ctrl 拖拽临时禁用 + 自适应网格显示);参考线(顶/左标尺拖出、拖动重定位、拖回标尺删除、`[guides]` 段随场景保存);标尺刻度(随 pan/zoom 重建);智能对齐线(与未选中/未锁定节点的边/中线及参考线匹配,6px 阈值,品红辅助线)。原 `refreshGuides()` 死代码与 `gizmoSnap` 未用字段被真正启用/取代。
- **5.4 schema + Inspector**:新增 `editor/scene/NodePropertySchema`(common/meshRenderer/per-type 三层描述符,Inspector 展示与默认值的单一事实源);Inspector 增加属性搜索过滤框(复用 legacy 编辑通道,Enter 生效)、分组折叠(可点击表头,会话内记忆)、偏离默认值行的 R 重置按钮;`locked` 进入属性面板。
- **附带修复**:`SceneInstantiator` 对 `locked` 元数据属性静默跳过;`EditorSession::clearGuides/markDirty`。
- **实施中发现并规避的坑**:`ViewportPanel::handlePointer` 内局部变量 `x/y` 遮蔽同名成员会诱发 clang 对成员表达式 `panel->getWorldSpaceAABB()` 的名称查找失败(报"no member"),已改名 `canvasX/canvasY` 并留注释。

### 阶段二实施记录(2026-10-31,dev 分支,已通过 MSYS2 clang64 构建、未提交)

- **5.4 尾巴(Inspector 控件补全)**:schema `PropertyDescriptor` 增加数值范围(min/max/step);带范围的 number 属性(font_size 8~72)渲染为 MRSlider + 数值输入,拖动经 `applyValue(continuous=true)` 连续合并为单条撤销;Color 行增加当前色色板,点击弹出**取色器**(MRPopup + 16 色预设色板 + 当前色预览 + 最近使用 8 色,点击外部自动关闭),保持 alpha 不变。枚举下拉待 5.11 带来真实枚举属性后接入。
- **5.7 对齐/分布**:视口顶栏 8 按钮(L/C/R/T/M/B + ≡H/≡V,选中 ≥2 可见),基于选中并集的世界矩形计算逐节点位移,`EditorSession::setNodePositions`(MacroCommand)单条撤销;分布需 ≥3 节点,按主轴排序等距。
- **5.3 锚点系统**(运行时 + 编辑器贯通):
  - **A 运行时**:`Transform` 既有 Anchor 半成品修复——预设语义统一为**左上原点、Y 向下**(原 TopLeft=(0,1) 与引擎 UI 坐标系相反,零调用方故安全修正);新增 `m_anchorEnabled` 开关(默认关,保持既有绝对布局 100% 兼容)与 `setAnchorOffset/getAnchorOffset`;`updateAnchoredPosition` 重写为 `getComponentInParent<Transform>` 父查找 + point/stretch 两态公式(位置=锚点+边距,尺寸=锚点跨度-左右/上下边距)+ 值相等早退 + size 变化级联 `notifySizeChange`(mesh 重建/孙代);挂在每帧 `Transform::update`(父 Widget 先于子更新,树序保证父尺寸就绪);删除依赖永空 `m_parent` 的 `updateFromParent` 死代码。
  - **B 编辑器**:场景三键 `anchor_min`/`anchor_max`(Vector2)+ `anchor_offset`(Vector4,Godot 边距语义),`SceneInstantiator::updateNode` 先于逐键循环组合应用(三键齐备才启用,缺失显式关闭);视口顶栏 **Anchor Preset 下拉**(12 预设)按"保持当前视觉矩形"换算 offsets 批量写入(`EditorSession::setNodeProperties` 通用批量,单条撤销);**锚定节点的 gizmo 改写边距**——单选锚定节点拖拽/8 向缩放不再写 position/size(会被锚点覆盖)而是换算 `anchor_offset` 写回;Inspector 自动出现 Layout 分组(anchor_min/max 走 Vector2 分量编辑)。
  - **C 可视化**:选中锚定节点时父矩形上显示 4 个绿色锚点角标(锚点矩形四角,point 锚点时聚合为一点)。
  - 已知边界:容器(HBox 等)父级下锚点会被容器每帧整排覆盖(与 Godot 容器优先语义一致,建议容器内用容器属性);grow 方向未做;多选拖拽含锚定节点时锚定者仍走 position 路径(会被覆盖,建议单选调整)。
- **5.10 分辨率/安全区预览**:视口顶栏 Canvas 下拉(Fit / 1920x1080 / 1280x720 / 800x480 / 480x800 竖屏 / 1920x720 仪表条);固定画布 = previewRoot 真实改为预设尺寸并整体缩放居中(**容器与锚点真实重排**,不是贴图缩放),白边框标示画布 + 安全区红条(左右 3%/上 6%/下 9% 固定模拟);固定画布下禁用滚轮缩放/平移/F 聚焦以保持 fit 视图。

### 阶段三实施记录(2026-11-01,dev 分支,已通过 MSYS2 clang64 构建、未提交)

- **5.11 属性覆盖面**(schema + SceneInstantiator 双侧同步扩表,17 类控件 50+ 属性,全部"编辑器能改=运行时生效"):
  - **枚举下拉(5.4 收官)**:`PropertyDescriptor.enumOptions`(序列化小写值 + 显示名),Inspector 渲染 MROptionButton,选项 id 复用下标;四张枚举表(水平/垂直对齐、进度方向、分割方向)。
  - **按钮系**(MRButton 及 CheckBox/CheckButton/Toggle/Radio/Menu/Option 共享):text、font_size(滑块)、background/hover/pressed/text/border 五色、corner_radius/border_width、text_align_h/v(枚举)、auto_wrap;可选中类另加 checked。
  - **MRLabel**:text、font_size、font_color、align_h/v、auto_wrap、max_lines、line_spacing。
  - **进度/滑杆**(MRProgressBar/MRSlider 共享):progress(0..1 滑块)、direction(4 向枚举)、track/fill 色。
  - **MRSpinBox**:value/min/max/step/decimals/prefix/suffix;min/max 任一变更按文档双键组合 setRange。
  - **输入类**:MRLineEdit(text/placeholder/password_mode/read_only)、MRTextEdit(text/placeholder/read_only/auto_wrap)。
  - **容器类**:HBox/VBox(spacing)、GridContainer(columns/rows/spacing)、MarginContainer(四边 margin)、MRSplitContainer(split_ratio/handle_width/orientation 枚举)、MRSpacer(flex)。
  - **其它**:MRImage(rounding)、MRColor 及分隔线(color/rounding)、MRScrollContainer(scroll_step)。
  - 组合 setter(两轴对齐、SpinBox 区间)通过 `siblingPropertyValue` 读兄弟键解决"单键应用需要双值"的问题。
  - **属性覆盖原则**:schema 只登记 SceneInstantiator 真正分发的键——不留"能改但不生效"的假属性。
- **库侧 GridContainer 补齐**:原空壳类(连 Widget 都不继承)实现为完整容器——columns/rows(自动行数)/spacing,每帧 layoutChildren 单元格均分容器减间距,子节点写 position+size;进 NodeTypeCatalog(默认 columns=2/spacing=8)与 SceneInstantiator createNode。同批补 MRSegmentedButton 进目录(注:它继承 UIWidget 而非 MRButton,不在按钮属性表内)。
- **5.12 日志(Output)升级**:6 行上限 → 500 行环形缓冲(OutputPanel.append 与 EditorShell::setStatus 两处);Output 标题右侧 Clear 按钮(同时清 m_outputLines 共享缓冲)。
- **UTF-8 修复**:EditorShell::addLabel、InspectorPanel(资产菜单路径/分量回填/初始值)、OutputPanel(refresh 逐行)等处无条件逐字符 `std::wstring(begin, end)` 内联转换全部改走 codecvt 的 wide();中文路径/文案在面板不再乱码。

### 阶段四首批实施记录(2026-11-01,dev 分支,已通过 MSYS2 clang64 构建、未提交)

- **5.5 场景实例化(MVP)**:新增 `MRSceneInstance` 节点类型(Core 分类,"Scene Instance"),属性 `scene_path`(相对父场景文件目录);`SceneInstantiator::instantiate` 检测到该类型即加载子场景文档并递归实例化到组节点下——**实例链(instanceChain)阻止 A→B→A 递归引用**;`SceneDocument` 新增 `sourcePath()` 作为相对路径解析基准;子场景内容对主文档只读(不在文档中的节点不可点选,同 Godot"需 editable children"语义);编辑器与 SceneRuntime 共用同一实例化路径,运行时预览天然支持。配套:FileSystem 面板右键 **Open Scene** 把任意 .scene 装入当前编辑会话(单会话切换,非多 Tab)。
- **5.7 主题 MVP**:新增 `ThemeAsset`(.theme,类 INI:节点类型 → 属性默认值表);`.morrow` 项目文件加 `theme = <相对路径>` 即启用;`SceneInstantiator::instantiate` 增加可选 theme 参数,实例化时**先注入主题默认值再应用节点属性**(节点显式值优先,等同 Godot theme/override 关系);主题向子场景递归传递;主题属性即 5.11 的 50+ 属性全集(五色/对齐/圆角/行距等皆可主题化)。CreateAssetDialog 新增 Theme 资产类型(含 MRButton/MRLabel 示例模板)。
- 限制(后续):主题按类型精确匹配(MRButton 表不自动作用于 CheckBox 子类——applyProperty 的 cast 实际兼容,待显式支持基类继承表);StyleBox/九宫格未做;多文档 Tab 未做。

### 阶段四补充 + 阶段五一期实施记录(2026-11-01,dev 分支,已通过 MSYS2 clang64 构建、未提交)

- **主题基类继承表**:`ThemeAsset::applyDefaults` 先精确类型再基类回落(MRButton→按钮子类、MRProgressBar→Slider、MRColor→分隔线、MRTextEdit→LineEdit),均不覆盖节点显式属性。
- **5.8 动画一期**(数据→播放→编辑器→运行时全链路):
  - **数据模型**:动画存为 `[sub_resource type="Animation"]`(duration/loop/track_count/track_N_target/_property/_keys,keys 用 `t=v;t=v` 打包);`MRAnimationPlayer` 节点(animation_id/autoplay/speed)驱动;新增 `SceneDocument::upsertSubResource` 支持写回。
  - **播放引擎**:`AnimationService`(编辑器与 SceneRuntime 共用)——reload 扫描播放器节点、tick 由引擎 `onFrameBegin` 驱动(内部计时 dt)、数值/Vector/Color 分量线性插值(字符串阶梯保持)、循环回绕、play/pause/stop/previewAt;采样经 `SceneInstantiator::applyRuntimeProperty`(新增公开接口,临时记录走与文档属性完全相同的分发路径)**直写运行时 Widget,不动文档**——编辑器内实时预览所见即运行时所得。
  - **Animation Dock**(底部新页签,旧布局自动迁移补齐):传输条(Play/Pause/Stop/Loop/Duration/时间标签)+ 轨道行(node.property 标签 + 菱形键帧)+ 橙色播放头;**Key Selected** 一键建轨(选中节点在播放头时刻打 position/rotation/scale 三键,取文档当前值;场景无播放器时自动创建 MRAnimationPlayer+空片段);键帧点击选中(橙)/拖动改时刻(松手写回并重排序);播放头点按/拖动即时预览采样;Del Key 删除选中键。
  - **运行时播放**:SceneRuntime 实例化后 reload + onFrameBegin tick,autoplay=true 的片段开窗即播。
  - 限制(后续二期):动画编辑不进撤销命令历史;easing/曲线/动画事件轨/多片段切换未做;锚定节点的 position 轨道会被锚点每帧覆盖(与 Godot 容器优先同理,建议动画非锚定节点或动画 offset)。

### 阶段四收尾 / 阶段五二期 / 阶段六实施记录(2026-11-01,各阶段一次本地提交)

- **阶段四收尾**:① `MRNinePatch` 九宫格——9 个 MRImage 象限复合实现(四角固定/边缘拉伸/中间填充),单纹理不同 UV 切片,**零渲染层改动**;进目录/schema/实例化器(texture_asset+inset),公共头登记 `cmake/morrow_public_entries.cmake`(M3 门禁要求)。② 场景切换器——视口顶栏 Scene 下拉,`m_openScenes` 会话缓存(上限 8)按规范化路径复用 EditorSession(含撤销历史),切回不丢状态;FileSystem Open Scene 共用该缓存。③ Basis 编码导入**暂缓**:src/extern 仅含 basisu transcoder(解码),PNG→Basis 压缩需引入 encoder 库。(2026-12-17 注:`MRNinePatch` 控件已随九宫格纹理方案移除,九宫格并入 `MRImage`,编辑器 Image 节点 inset 属性,旧场景按别名加载;见 [NINE_PATCH_TEXTURE_PROPOSAL.md](NINE_PATCH_TEXTURE_PROPOSAL.md) §4.6、§8)
- **阶段五二期**:轨道插值缓动——`AnimationTrack.interpolation`(linear/ease_in/ease_out/ease_in_out,序列化 track_N_interp,缺省不写),`sample` 对相邻键比例施加缓动;Dock 增加 Interp 循环切换按钮(作用于选中键帧所在轨道)。
- **阶段六**:`CommandPalette`(Ctrl+P,新增 TOUCH_KEY_P)——中央弹出、过滤搜索(复用 legacy 键盘通道 "__palette__")、Enter 先过滤再执行首条、Esc/背景点击关闭、模态守卫(打开时吞掉指针与其余按键);命令集覆盖 Save/Undo/Redo/Build 系列/Import/吸附开关/清参考线/锁定/Focus/画布 Fit/调试覆盖层/快捷键清单。`printShortcuts` 完整快捷键清单输出到 Output。Output 子串过滤框("__logfilter__" 通道)。`InspectorPanel::cancelLegacyEdit` 公有化取消逻辑。

### 2026-12-02 ~ 12-03 实施记录(dev 分支,逐功能各一次提交)

- **Inspector 复选框**(`40a54db`):`MRCheckBox` 指示器改为 Godot 式描边框 + SDF 对勾(新增 `check_mark` shader),悬停/按下提亮描边。
- **Godot 式取色器**(`cdb1271`):新增可复用公共组件 `MRColorPicker`(`include/morrow/elements`:SV 选色区 + 明度条、RGB/HSV 可切换的 4 行通道滑块 + 数值输入、HEX、新旧颜色预览、预设 + 最近使用;`onColorChanged` 区分拖动中/提交,便于宿主合并撤销)与 `MRColorPickerPopup`(铺满父容器拦截外部点击自动关闭,按锚点下方弹出、越界夹回);新增 `gradient` shader(线性/色相/SV/透明度棋盘/圆环光标)与 `GradientSSBOLayout`。Inspector 的 Color 色板接入:拖动过程合并为单条撤销、面板重建(选中变化)时关闭、打开期间吞掉编辑器指针手势、Esc 关闭。Platform:焦点控件随弹层隐藏后不再接收按键(避免文字落进不可见输入框)。
- **多场景页签**(`f0ea6bc`):视口顶栏新增首行场景页签(页签按钮 + 关闭钮 + 末尾"+"弹出 .scene 列表),替换原 Scene 下拉切换器;工具栏新增 **Open** 按钮(现扫文件系统列出项目内 .scene 相对路径);页签脏标记跟随会话(`name *` + 实心圆点,保存后复原);关闭:干净场景直接关、脏场景首次只提示再点才丢弃、至少保留一个、关当前页切相邻页。会话缓存上限 8 → 24 且不淘汰脏会话(原实现会静默丢弃未保存修改)。顶栏多一行,`kViewportTopInset` 68 → 94。
- **FileSystem 双击 .scene 打开**(`1a063eb`):树/网格同一项 400ms 内再点视为双击,通知宿主作为页签打开;面板头部由 4 行压成 2 行(150px 底部停靠区里文件树从 10px 变为 ~90px 可用)。
- **场景树可见性眼睛**(`cc6d0d5`、`f094af7`):行尾眼睛按钮切换 `visible`(走 `EditorSession::setProperty` 可撤销,单节点同步运行时预览),不改变选中;隐藏节点名字变暗。新增 `eye_icon` SDF shader(杏仁眼睑 + 瞳孔 / 斜杠)与 `EyeIconSSBOLayout`;切换推迟到事件派发结束后执行(行重建会销毁触发中的按钮)。
- **视口状态栏**(`86632f6`):右下角缩放百分比 + 指针画布坐标(layer 15,无 Interaction 不拦截点击;文案缓存避免每帧重排)。
- **新建节点对话框记住上次分类**(`625463b`):记录上次创建的分类与类型(会话内),再次打开只展开该分类并预选该类型。
- **NodeTypeCatalog 补漏**(`51fad31`):补入 `MRColorPicker`(目录/schema `color` 属性/实例化三处同步);核对 MRSegmentedButton 已在目录、GridContainer 已是完整实现。
- **工具栏 / 场景标题栏微调**(`a4a4c39`、`71a9e33`,2026-12-03 用户要求):工具栏去掉 MorrowEditor 文本、按钮从左边缘起排列;场景树标题栏 "+" 改为**新建空场景并切换过去**(文件落在当前场景同目录,`NewScene.scene`/`NewScene2.scene`…,仅一个以文件名命名的 SceneNode3D 根节点,打开后选中根节点),新增节点仍走节点右键菜单 "Add Child Node..."。
- 验证:MSYS2 clang64 全量构建 + `DebugDemo --frames 30 --report-json` 基准不变;GUI 以真实输入驱动 MorrowEditor(项目副本)逐项截图核对。
- 实施中规避的坑:①Inspector schema 签名若计入"值是否偏离默认",首次改值会在拖动途中重建面板、销毁正在交互的滑块——偏离状态不能进签名;②编辑器文本输入走平台焦点派发,`MRLineEdit` 自带 CHARACTER/KEY_DOWN 处理,弹出层内的输入框只要可见即可直接输入。

### 2026-12-03 新建场景 / 另存为实施记录(dev 分支,逐功能提交)

用户诉求:新建场景后 Ctrl+S 应像 Godot 一样弹出保存对话框选位置,并可自定义场景名(原实现"+"直接落盘为 `NewSceneN.scene`,Ctrl+S 静默覆写,名字不可控)。

- **流程对齐 Godot**:场景树标题栏 "+" 新建场景**不再落盘**——会话无路径(`EditorSession::createUntitled`,恒为脏),页签显示 `(unsaved) *`;Ctrl+S / 工具栏 Save / 命令面板 / 运行前自动保存统一收口到 `EditorShell::saveCurrentScene`:无路径或 saveAs = true 时弹系统对话框选位置与文件名,否则静默写盘;Ctrl+Shift+S 与命令面板 "Save Scene As..." 为另存为。运行前自动保存沿用(Build & Run 遇到未保存场景先另存,取消则不运行)。
- **系统原生对话框**(`editor/platform/NativeFileDialog`):Windows `IFileSaveDialog`(`FOS_OVERWRITEPROMPT` 覆盖确认、`.scene` 默认扩展名与类型过滤、`FOS_NOCHANGEDIR` 不改进程 CWD),以编辑器窗口为 owner 模态弹出(嵌套消息循环阻塞帧循环,关闭后恢复;按钮 click 在指针抬起时触发、GLFW 失焦自动释放按键状态,故在点击/快捷键回调里直接弹是安全的)。起始目录 = 上次保存目录 → 当前场景目录 → 任一已落盘场景目录 → 项目根;预填名 = 已落盘场景的当前文件名 / 新场景已改名的根节点名。
- **引擎**:`Window::nativeHandle()`(公共门面,`PlatformWindow::nativeOsWindowHandle` 虚接口;WGL 返回 `glfwGetWin32Window` 的 HWND,QNX/EGL 暂返回 nullptr)——公共头只透出 `void*`,不触及 GL 门禁。
- **另存为语义**(`EditorSession::saveAs`):写盘后切换会话路径、清除脏标记、更新文档来源路径(`SceneDocument::setSourcePath`,子场景实例相对路径按新位置解析)。扩展名规整为 `.scene`,若因此指向对话框未确认过的已有文件再补一次覆盖确认;目标已被别的页签打开时——对方有未保存修改则拒绝,干净则保存后丢弃其页签(避免同一路径两个页签);首次保存时根节点仍是默认名 `Node` 则改为文件名(Godot 语义,用户改过名则保留)。
- **页签缓存改为按会话索引**:`m_openScenes` 持 `shared_ptr<EditorSession>`,页签/关闭回调弱引用会话——未保存场景没有路径可做键,另存为改路径后也无需同步任何键;`openScene` 去掉 upsert 分支,初始场景路径改在构造时规范化(会话持有关键路径,FileSystem 双击不会开出重复页签)。
- 验证:MSYS2 clang64 全量构建 + `DebugDemo --frames 30 --report-json` 基准不变 + QNX 交叉编译(`--target morrow`)通过;GUI 实机(`run.ps1` 驱动项目副本):"+" 新建 → 页签 `(unsaved) *`、根节点 `Node` → 工具栏 Save 弹出系统对话框(起始目录 = 当前场景目录) → 填名保存 → 页签改名、根节点随文件名改名、FileSystem 条目 +1、落盘内容正确;取消 → 页签保持未保存。Ctrl+S / Ctrl+Shift+S 按键路径与命令面板、运行前自动保存由用户手工验证(测试脚本投递不了 Ctrl 组合键)。
- 已知边界:关闭脏页签仍是"再点一次确认"(未做 Godot 式 保存/丢弃/取消 对话框,现已有原生对话框基础设施可顺手补);未保存场景内的子场景实例按 CWD 解析相对路径(落盘后按新目录);Ctrl+N 未绑定(键码表无 N 键)。

依赖链:属性描述符表(阶段一)→ 属性覆盖面(阶段三)与关键帧化(阶段五)都靠它;锚点(阶段二)→ 分辨率预览(阶段二)与主题覆盖(阶段四)都受它约束;实例化(阶段四)建议在主题之前或并行,大型项目早受益。

## 7. 明确不建议做的部分

| Godot 能力 | 不做/缓做的理由 |
|---|---|
| TileMap/2D 物理/骨骼/导航 | 游戏 HMI 引擎无此需求,`GODOT_2D_COMPONENT_GAP.md` 同口径 |
| 内置脚本编辑器 + 断点调试器 | 与 `EDITOR_DESIGN_PROPOSAL.md` 的 C++ 工作流前提冲突;外部编辑器 + 构建面板已覆盖 |
| GDScript 插件生态 | 无脚本运行时,不做编辑器插件系统;扩展点用 C++ 编译期注册(节点/属性/资产类型目录已经是这个模式) |
| 导出/发布预设(publish) | 车机交付走客户构建链,MorrowEditor 只负责场景/资产产物 |
| 可视化着色器编辑器 | 已有 .glsl 资产 + 材质 Inspector,文本工作流够用 |

## 8. 与现有文档的关系

- `GODOT_2D_COMPONENT_GAP.md`:组件(Widget)层缺口 → 本文 5.11 的属性覆盖面与它互补(它是"缺哪些控件",本文是"已有控件在编辑器里调不了");
- `EDITOR_DESIGN_PROPOSAL.md`:其阶段划分中的属性编辑/资产引用/预览运行已基本落地,本文可视作其后续版差距验收单;
- `ARCHITECTURE.md`:编辑器豁免使用 `src/` 私有头的约定(155、174 行)在新增 ColorPicker/Timeline 等编辑器控件时继续适用——新控件应沉淀到 `include/morrow` 公共层。
