# 路线图

本目录只放尚未实施的内容。本页把各文档里**明确标注为未实施或待验证**的条目汇到一处，只做指路：状态与细节以原文为准，这里不新增规划。

## 1. 路线图文档

未完成条目直接看这三篇：

| 文档 | 范围 | 状态怎么看 |
|---|---|---|
| [OPTIMIZATION_DIRECTIONS.md](OPTIMIZATION_DIRECTIONS.md) | 性能优化方向清单第 1~19 条 | ✅ 已完成；🔜 近期推进（第 19 条）；⏸️ 需求驱动的候选，不属于短期计划 |
| [PERFORMANCE_OPTIMIZATION_ROADMAP.md](PERFORMANCE_OPTIMIZATION_ROADMAP.md) | 启动速度与小规模场景运行速度 | §4 总览表逐项标注状态；§12 是实施顺序建议 |
| [GODOT_2D_COMPONENT_GAP.md](GODOT_2D_COMPONENT_GAP.md) | 对照 Godot 2D 的组件缺口 | §5 表格的“已完成 / 未完成”；§7 是建议落地顺序 |

## 2. 待验证

代码已合入，缺目标板、硬件或人工验收：

| 事项 | 待做什么 | 出处 |
|---|---|---|
| QNX 关停阶段 5 | `terminate()` 修复的上板验收 | [THREADING §8 第 0' 项](../design/THREADING_RESOURCE_HANDLE_ASSESSMENT.md) |
| 帧深度默认领先 1 帧 | 目标板拖动跟手性对比 | [THREADING §8 第 9 项、§9 决策点 2](../design/THREADING_RESOURCE_HANDLE_ASSESSMENT.md) |
| 镜像模式的 RT 绑定栈 | 上板确认 | [THREADING §8 第 11 项](../design/THREADING_RESOURCE_HANDLE_ASSESSMENT.md) |
| 字形图集分页与异步生成 | 性能阈值校准、工线程优先级（§8）；屏幕空间 AA 带宽（fwidth）与 `font.frag` 显式 highp（附录 C） | [FONT_ATLAS_PAGING_ASYNC](../design/FONT_ATLAS_PAGING_ASYNC_PROPOSAL.md) |
| OES 外部纹理 fence | OES 硬件验证 | [OES_TEXTURE_FENCE_DESIGN §1](../design/OES_TEXTURE_FENCE_DESIGN.md) |
| 毛玻璃刷新解耦 | 带「估算 / 待实测」标记的数字未在目标板验证 | [BACKDROP_BLUR_VIDEO_DECOUPLING 抬头](../design/BACKDROP_BLUR_VIDEO_DECOUPLING_PROPOSAL.md) |
| QNX 事件线程 | 目标机交叉构建，触摸延迟与空闲功耗验收 | [QNX_EVENT_SYSTEM_COMPARISON §6 R1](../analysis/QNX_EVENT_SYSTEM_COMPARISON.md) |
| 编辑器六个阶段 | 功能验证待人工测试 | [GODOT_2D_EDITOR_GAP 抬头](../design/GODOT_2D_EDITOR_GAP.md) |
| 九宫格纹理 | QNX 台架编译 `image_nine_patch` 与 B3 / B5~B10 实测（B6 暂定值复核） | [NINE_PATCH_TEXTURE_PROPOSAL §8](../design/NINE_PATCH_TEXTURE_PROPOSAL.md) |

## 3. 已评审、暂不实施

结论已定，条件变化时再评估：

| 事项 | 结论 | 出处 |
|---|---|---|
| `ResourceRegistry` 槽位复用 + generation | 未立项，维持观察；建议先量目标板上的句柄增长速度再定 | [THREADING §5.4、§8 第 6 项、§9 决策点 3](../design/THREADING_RESOURCE_HANDLE_ASSESSMENT.md) |
| GPU 资源生命周期方案 B 的剩余增量（generation 校验、显式 destroy 模型） | 维持不实施；若改为支持同进程重建或句柄 ID 复用，需重新评估 | [GPU_RESOURCE_LIFECYCLE 抬头](../design/GPU_RESOURCE_LIFECYCLE_PROPOSAL.md) |
| GPU 资源生命周期方案 C | 由“长期方向”降级为可选重构 | [GPU_RESOURCE_LIFECYCLE 抬头](../design/GPU_RESOURCE_LIFECYCLE_PROPOSAL.md) |
| 渲染侧诊断指标（`ResourceRegistryDiagnostics`、`RenderMemoryDiagnostics` 等） | 不并入 ObjectRegistry；若重新引入，做成独立的 RenderDiagnostics | [OBJECTDB_ANALYZER_DESIGN 抬头](../design/OBJECTDB_ANALYZER_DESIGN.md) |
| QNX 事件 R2：`POINTER` / `KEYBOARD` 映射 | 按“车机触摸屏、无鼠标键盘”的定位不排期 | [QNX_EVENT_SYSTEM_COMPARISON §6 R2](../analysis/QNX_EVENT_SYSTEM_COMPARISON.md) |
| QNX 事件 R5：触摸→鼠标仿真开关 | 同上，不排期 | [QNX_EVENT_SYSTEM_COMPARISON §6 R5](../analysis/QNX_EVENT_SYSTEM_COMPARISON.md) |

## 4. 已落地方案里未做的部分

方案主体已实施，下列部分未做，按需推进：

| 事项 | 原文口径 | 出处 |
|---|---|---|
| 毛玻璃 S3 第 4 项：方案 C 多分段点 | 维持按需 | [KAWASE_BACKDROP_BLUR 抬头](../design/KAWASE_BACKDROP_BLUR_PROPOSAL.md) |
| 毛玻璃与视频流刷新的时间解耦 P2 | 未实施 | [BACKDROP_BLUR_VIDEO_DECOUPLING 抬头](../design/BACKDROP_BLUR_VIDEO_DECOUPLING_PROPOSAL.md) |
| UI 阴影 S2（重叠感知组合并）、S3（shadow SSBO 变体）、备选 Behind 模式 | 未实施 | [UI_SHADOW_DESIGN 抬头](../design/UI_SHADOW_DESIGN_PROPOSAL.md) |
| SSBO Layout P4：代码生成 | 建议方案，暂未实施 | [SSBO_LAYOUT_AUTOMATION 抬头](../design/SSBO_LAYOUT_AUTOMATION.md) |
| SSBO 等价帧跳过重传（第二阶段） | 待做 | [GODOT_CANVAS_BATCHING_COMPARISON §6 B2](../analysis/GODOT_CANVAS_BATCHING_COMPARISON.md) |
| 编辑器暂缓项：Basis 编码导入、远程调试 IPC、多文档 Tab、曲线编辑 / 动画事件轨、动画编辑撤销、编辑器 i18n、StyleBox 独立资源体系 | 明确不做 / 暂缓 | [GODOT_2D_EDITOR_GAP 抬头、§6、§7](../design/GODOT_2D_EDITOR_GAP.md) |

## 维护

方案从本目录迁入 `design/` 时，把它抬头里仍标注未实施或待验证的条目登记到本页。
