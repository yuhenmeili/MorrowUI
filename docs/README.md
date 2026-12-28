# MorrowUI 文档索引

`docs/` 按文档性质分四类，与主题无关。一篇文档放哪里，看它回答的是哪个问题：

| 目录 | 回答的问题 | 收录范围 |
|---|---|---|
| [`road_map/`](road_map/) | 接下来做什么 | 尚未实施的方向、缺口与候选项 |
| [`design/`](design/) | 为什么这样建 | 已落地的设计与提案，以及催生它们并留有实施记录的评估 |
| [`analysis/`](analysis/) | 别人怎么做、我们现在怎么样 | 对标、调研与现状分析 |
| [`samples/`](samples/) | 某个 demo 怎么跑、用了哪些组件 | 每个 demo 一篇使用介绍 |

维护约定：新方案先进 `road_map/`，主体实施后迁入 `design/` 并在抬头写明实施状态。已落在 `design/` 里的方案若还有未做或待验证的部分，由 [road_map/README.md](road_map/README.md) 汇总指路。

## 顶层文档

| 文档 | 内容 |
|---|---|
| [ARCHITECTURE.md](ARCHITECTURE.md) | 架构：分层、帧循环、合批、GPU 资源模型、线程边界与不变量 |
| [INTEGRATION.md](INTEGRATION.md) | 对外集成指南：公共 API 契约、构建选项、迁移与兼容承诺 |

## road_map/ — 路线图

| 文档 | 内容 |
|---|---|
| [README.md](road_map/README.md) | 路线图汇总：各文档里明确未实施、待验证的条目 |
| [OPTIMIZATION_DIRECTIONS.md](road_map/OPTIMIZATION_DIRECTIONS.md) | 性能优化方向与决策标准（第 1~19 条）。✅ 已完成、🔜 近期推进、⏸️ 需求驱动的候选 |
| [PERFORMANCE_OPTIMIZATION_ROADMAP.md](road_map/PERFORMANCE_OPTIMIZATION_ROADMAP.md) | 车载轻量化专项路线图：启动速度与小规模场景运行速度。§4 总览表按 O / S / R / T / M / Q 编号并标注状态 |
| [GODOT_2D_COMPONENT_GAP.md](road_map/GODOT_2D_COMPONENT_GAP.md) | 对照 Godot 2D 的组件缺口与建议落地顺序。§5 标注已完成 / 未完成 |

## design/ — 已落地的设计与提案

| 文档 | 内容 |
|---|---|
| [BACKDROP_BLUR_VIDEO_DECOUPLING_PROPOSAL.md](design/BACKDROP_BLUR_VIDEO_DECOUPLING_PROPOSAL.md) | 毛玻璃与 OES 视频流刷新解耦：背景直绘，模糊链按区域按需重算（已实施，实施记录见 §8） |
| [DEMO_MERGE_PROPOSAL.md](design/DEMO_MERGE_PROPOSAL.md) | samples Demo 合并与精简：新旧 Demo 的合并映射（已完成） |
| [DUAL_DISPLAY_FEASIBILITY.md](design/DUAL_DISPLAY_FEASIBILITY.md) | QNX 双屏（两个 displayId）可行性调研，以及多屏渲染开关 Mirror / Independent 的实现记录（§8） |
| [EDITOR_DESIGN_PROPOSAL.md](design/EDITOR_DESIGN_PROPOSAL.md) | MorrowEditor 的定位、架构与分阶段设计建议 |
| [EVENT_DRIVEN_ARCHITECTURE_ASSESSMENT.md](design/EVENT_DRIVEN_ARCHITECTURE_ASSESSMENT.md) | 分层事件驱动架构适配性评估（P0–P4 已落地，见 §9） |
| [FONT_ATLAS_PAGING_ASYNC_PROPOSAL.md](design/FONT_ATLAS_PAGING_ASYNC_PROPOSAL.md) | 字形图集固定分页、脏矩形上传与工线程异步生成（已实施） |
| [GODOT_2D_EDITOR_GAP.md](design/GODOT_2D_EDITOR_GAP.md) | 编辑器对标 Godot 2D 的差距分析，以及六个阶段的实施记录（§6） |
| [GPU_RESOURCE_LIFECYCLE_PROPOSAL.md](design/GPU_RESOURCE_LIFECYCLE_PROPOSAL.md) | GPU 资源生命周期治理：资源域 `GPUResourceDomain` 与显式关停协议（已实施，实施记录见 §9） |
| [KAWASE_BACKDROP_BLUR_PROPOSAL.md](design/KAWASE_BACKDROP_BLUR_PROPOSAL.md) | Kawase 共享背景模糊链：分段渲染、三级半径、tint 降级（S1–S3 已实施） |
| [OBJECTDB_ANALYZER_DESIGN.md](design/OBJECTDB_ANALYZER_DESIGN.md) | 运行时对象登记、快照与差异分析（轻量版已实施） |
| [NINE_PATCH_TEXTURE_PROPOSAL.md](design/NINE_PATCH_TEXTURE_PROPOSAL.md) | 九宫格纹理：片元侧 UV 重映射。具名 shader `image_nine_patch` + `MRImage` 九宫格 API，`MRNinePatch` 移除（已实施，实施记录见 §8；QNX 台架项待硬件） |
| [OES_TEXTURE_FENCE_DESIGN.md](design/OES_TEXTURE_FENCE_DESIGN.md) | OES 外部纹理 buffer 的生命周期设计（初版已实施，待硬件验证） |
| [PUBLIC_API_ENCAPSULATION_PROPOSAL.md](design/PUBLIC_API_ENCAPSULATION_PROPOSAL.md) | 对外接口封装：隐藏 OpenGL ES / EGL，公共面门禁与演进契约（Phase 1–3 已完成） |
| [PUBLIC_API_LEAK_BASELINE.md](design/PUBLIC_API_LEAK_BASELINE.md) | 公共 API 泄漏基线（Phase 0 的记录） |
| [RESOURCE_HANDLE_REFACTOR.md](design/RESOURCE_HANDLE_REFACTOR.md) | GPU 资源统一为整数句柄 `ResourceHandle`，后端由 `ResourceRegistry` 管理（已实施） |
| [SHADER_SOURCE_ORGANIZATION_PROPOSAL.md](design/SHADER_SOURCE_ORGANIZATION_PROPOSAL.md) | Shader 源码组织与统一 Instance 布局（P0–P3 已实施） |
| [SSBO_LAYOUT_AUTOMATION.md](design/SSBO_LAYOUT_AUTOMATION.md) | SSBO Layout 注册与属性填充（P0–P3 已实施，P4 代码生成未做） |
| [TEXT_SHADOW_DESIGN_PROPOSAL.md](design/TEXT_SHADOW_DESIGN_PROPOSAL.md) | 文字阴影：SDF 图集与单一参考字号（已实施） |
| [THREADING_RESOURCE_HANDLE_ASSESSMENT.md](design/THREADING_RESOURCE_HANDLE_ASSESSMENT.md) | 主线程与渲染线程的数据交互、资源句柄映射评估（对标 Filament / Godot），以及建议路线与各项状态（§8） |
| [UI_SHADOW_DESIGN_PROPOSAL.md](design/UI_SHADOW_DESIGN_PROPOSAL.md) | UI 阴影演进：层序跟随属主 + SDF 圆角软阴影（S1 已实施） |

## analysis/ — 对标、调研与现状分析

| 文档 | 内容 |
|---|---|
| [GODOT_CANVAS_BATCHING_COMPARISON.md](analysis/GODOT_CANVAS_BATCHING_COMPARISON.md) | 与 Godot 4.8 Canvas 合批策略对比 |
| [BATCH_PERFORMANCE_STRESS_REPORT.md](analysis/BATCH_PERFORMANCE_STRESS_REPORT.md) | P0/P1/P1.5-P2 三笔提交的 Windows 11 动态 HMI 合批压测数据与解读 |
| [QNX_EVENT_SYSTEM_COMPARISON.md](analysis/QNX_EVENT_SYSTEM_COMPARISON.md) | QNX 侧事件系统评估，与 Godot / Unity / UE5 输入架构对比 |
| [RENDER_THREAD_COMMUNICATION_COMPARISON.md](analysis/RENDER_THREAD_COMMUNICATION_COMPARISON.md) | 主线程与渲染线程交互模型评估（对标 Godot / Filament / Unity / UE） |
| [SSBO_BATCHING_ARCHITECTURE_ASSESSMENT.md](analysis/SSBO_BATCHING_ARCHITECTURE_ASSESSMENT.md) | SSBO 合批评估：单批 SSBO 核实、动态 HMI 适配与其他引擎方案对比 |
| [TextFont_Optimization_Status.md](analysis/TextFont_Optimization_Status.md) | 文本与字体优化现状分析（历史记录，建议已落地或转为按需） |
| [VertexArray_Optimization.md](analysis/VertexArray_Optimization.md) | `VertexArray::updateFromMeshes` 性能分析（结论：当前性能充足） |

## samples/

每个 demo 一篇，索引见 [samples/README.md](samples/README.md)。

编辑器专属文档随代码放在 `editor/docs/`，不在本目录。
