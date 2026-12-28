# SSBO 合批架构评估：单批 SSBO、动态 HMI 适配与其他引擎对比

> 评估对象：MorrowUI 当前 SSBO 合批路径（`ARCHITECTURE.md` 第 7 节 + `src/core/`、`src/renderer/resource/ssbo/`、`src/renderer/device/`）。
> 评估场景：车载 HMI——3D GUI 与 2D 控件按需显示/隐藏、状态频繁变化、元素集合每帧可能变化（动态合批），不是以静态界面为主。
> 性质：现状分析、引擎对标与候选方向；候选方向后续按 `docs/README.md` 维护约定进入 `road_map/`。
> 实施状态：§5.1 的 P0-1 / P0-2 / P0-3 与 §5.2 的 P1 已于 2026-12-28 实施（记录见 §5.1 末、§5.2 末）；§5.3 第 2、4 条已实施，第 1、3 条经决策不做。
> 相关文档：[GODOT_CANVAS_BATCHING_COMPARISON.md](GODOT_CANVAS_BATCHING_COMPARISON.md)（Godot 4.8 逐项对标，含 B2/B4/B5 建议）、[PERFORMANCE_OPTIMIZATION_ROADMAP.md](../road_map/PERFORMANCE_OPTIMIZATION_ROADMAP.md)（R-1 SSBO 填充去字符串查找）、[DUAL_DISPLAY_FEASIBILITY.md](../design/DUAL_DISPLAY_FEASIBILITY.md) §9.1（批次池归还时使 VBO 缓存失效的来历）。
>
> 说明：§2–§3 是 P0/P1 实施前的现状核实与评估基线（记录“为什么改”）；当前实现以 `ARCHITECTURE.md` §7.6 与 §5 实施记录为准。

---

## 1. 结论摘要

1. **用 SSBO 承载实例数据是合理的，方向不需要推翻。** UI 每实例 144B（`model` + 5×`vec4` 的 `UIInstanceData`），用 UBO 受 16KB 上限约束（约 113 个实例即满，必然切批）；用材质 uniform 则逐对象 `glUniform*` 或逐对象材质状态，无法做到“同 shader 相邻 N 个控件 1 次 draw”。SSBO 无 16KB 瓶颈、不占顶点属性槽、与「控件差异化参数进实例槽」的不变量 22 天然一致，且目标平台 GL 4.4 / QNX GLES 3.2 都在核心支持范围内。持久映射环形分段 + 每段 fence 的上传实现也是正确方向。
2. **确认：当前是“一个逻辑批次（`RenderBatch`）一个 `ShaderStorageBuffer`”，不是“每帧一个”或“每 shader 一个”。** 批次来自 `RenderBatchPool`（全局单例，键为 `shaderName|isSSBO`），池中每个批次槽位自带独立的 `VertexArray` + `ShaderStorageBuffer`；GPU 侧 SSBO 在首次走 SSBO 路径时惰性创建，批次归还池后**保留**该 GPU 缓冲直到引擎关停。每个 SSBO 有 3 个环形分段、每段独立 fence；帧末按本帧写入逐 SSBO 插入 fence。另有一层语义事实：只有批内实例数 `> 1` 才走 SSBO 路径，单实例批次走标准逐对象路径（`BatchManager.cpp:158`）。
3. **“一批一 SSBO”是合理的起点，但不是动态 HMI 的最终形态。** 问题不在 SSBO 这个载体，而在于把 **GPU 缓冲资源的生命周期绑定到了瞬态 CPU 分批结果**上：批次结构随显示/隐藏变化，池槽位轮换、容量只增不减（按池槽位取历史最大值），每批一个缓冲对象、一次绑定、一次 staging 分配、一条上传命令、一个（组）fence。批次数为个位数时开销可忽略；碎片化到几十上百批或频繁 show/hide 时，对象/同步/绑定数量与批次数线性增长。主流引擎的做法是 **帧级/设备级共享 arena 子分配**，批只记录区间，缓冲生命周期与分批解耦（见第 4 节）。
4. **对动态 HMI，真正的大头排在 SSBO 粒度之前：**
   - **列表一变就整帧重建 + 所有批次 VBO 全量重传。** 任一控件显示/隐藏 → `RenderBatchPool::releaseAll()` 归还全部批次并调用 `VertexArray::invalidateMeshCache()` → 下一帧每个批次 `updateFromMeshes` 都因缓存被清空而重新拼接顶点并 `glBufferData` 上传整批 VBO（含文本字形合并几何）。SSBO 粒度问题相形见绌。
   - **每帧每批全量重填 SSBO + 每材质逐参数名字符串校验。** 即使列表等价、`cacheHit` 帧，SSBO 实例数据仍然全量重填；`validateBatchParamBindings` 对每个多实例批逐材质 `collectParamNames` 构造 `std::string` 并查 `unordered_set`（`SSBOManager.cpp:53-87`）。这与路线图 R-1 指出的“字符串 map 查找是运行时最大单点”是同一主题。
   - **片元着色器按 `v_batchID` 读 SSBO。** `button.frag`、`font.frag` 等在每个像素上多次读取 `instances[v_batchID]`（颜色、geomAttr、stateAttr、extraAttr），在 TBDR/移动 GPU 上比“顶点阶段读一次 + `flat` varying 传给片元”或硬件实例属性代价高，需要目标板 GPU profiling 确认量级。
   - **同帧重复写同一 SSBO 分段。** 背景模糊/多区域路径会对同一批次重复 `drawBatch → renderSSBOBatch → updateSSBO`，同一帧、同一环形分段 memcpy 多次并产生重复 fence 记录（详见 3.4）。
5. **其他引擎没有“每批一个独立 SSBO + 每批 fence”的成熟先例。** Godot 4.8 是 128B 实例数据走带 divisor 的顶点属性 + 约 2MB 分块环形缓冲（满即拆批换缓冲）；Unity 的 SRP Batcher/GPU Instancing、Unreal Slate、Filament、bgfx/Skia/Qt 的共同模式是 **瞬态数据进帧级/持久 arena 子分配、按偏移或批次记录区间**，缓冲对象数不随批次数增长。GPU-driven/indirect 只在大规模开放场景有价值，HMI 不适用（且违反当前非目标）。
6. **建议优先级**（详见第 5 节）：
   - **P0（低风险、动态 HMI 收益最大）**：收窄 VBO 缓存失效粒度（并在双屏用例保护下回归）；SSBO 同帧去重写；校验逻辑按需/按修订执行。
   - **P1（推荐的结构性改动）**：把 SSBO 从“批次从属资源”改为 **帧级实例 arena**（每设备一个持久映射环形缓冲、帧内 256B 对齐子分配、每批只记 offset/count、每帧 1 个 fence、1 条上传命令）。着色器 `instances[]` 相对索引语义不变，`glBindBufferRange` 绑定批区间即可，**无需改 shader 和实例布局**。
   - **P1.5/P2（测量后决定）**：片元不读 SSBO（顶点阶段读 + flat varying）；矩形/九宫格/字形走共享单位四边形 + 硬件实例化（`gl_InstanceID` 直接索引 SSBO）；实例布局压缩（2D 仿射矩阵替换 mat4）。与 Godot 对标文档的 B4/B5 同源。
   - **不做**：改回 UBO、每批 `glBufferData`、GPU-driven indirect / compute culling、全局排序。

| 方案 | 数据正确性/语义 | 动态 show/hide 适配 | GPU 对象/fence 数 | 改动量 | 结论 |
|---|---|---|---|---|---|
| 现状：每批一个 SSBO 环形缓冲 | 一致 | 批次 churn 放大资源 churn | O(批次数) | — | 维持现状可接受，但非长期形态 |
| 仅做 P0（失效粒度/去重/校验门控） | 一致 | 明显改善（少重传 VBO/SSBO） | 不变 | 小 | **立即做** |
| 帧级共享实例 arena | 一致（绑定区间相对索引） | 与批次数解耦 | O(1)/帧 | 中 | **推荐主体改造** |
| 硬件实例化 + 单位四边形/字形实例流 | 需几何抽象调整 | 显示/隐藏只改实例流，零顶点重传 | O(1)/帧 | 大 | 测量 VBO 重传占比后推进 |
| GPU-driven / compute culling | 复杂 | 过度设计 | — | 大 | 不推荐 |

---

## 2. 当前实现核实（源码事实）

### 2.1 资源归属与“一批一 SSBO”

```text
Window → BatchManager（每窗口一个）
            └─ vector<RenderBatch> m_batches
                   └─ RenderBatch
                        ├─ shared_ptr<VertexArray>   合并 VBO（批内所有 mesh 拼接）
                        └─ shared_ptr<ShaderStorageBuffer>   ← 每批一个
                                 └─ HwSSBO → GlSSBO（首次 SSBO 使用时创建）
```

源码依据：

| 事实 | 位置 |
|---|---|
| `RenderBatch` 持有 `std::shared_ptr<ShaderStorageBuffer> ssbo` | `src/core/BatchDataDefine.h:28-42`（`ssbo` 在第 36 行） |
| `RenderBatchPool::acquire(shaderName, isSSBO)`: 池空时**每个 `RenderBatch` 新建一个 `VertexArray` 和一个 `ShaderStorageBuffer`**；池命中则整体复用 | `src/core/RenderBatchPool.cpp:15-31` |
| 池键只有 `shaderName` 与 `isSSBO` 拼接，**不含批次序号/批次身份**；池是 `Singleton<RenderBatchPool>`（全局，跨窗口共享） | `src/core/RenderBatchPool.h:18-43` |
| `ShaderStorageBuffer::resize`: 首次调用才 `createSSBO()` 拿句柄；每次 `resize` 从 `SSBOData` 回收池取 staging、`data.resize(size)`；`update()` 调 `updateSSBO(m_ssbo, m_ssboData, 0)` | `src/renderer/resource/ssbo/ShaderStorageBuffer.cpp:20-36` |
| 批次归还池（`release` / `releaseAll`）时保留 `vertexArray` 与 `ssbo`，只清空 `materials/meshFilters/transforms` 等动态数组；GPU 缓冲直到 `Engine` 关停 `RenderBatchPool::clear()` 才随对象析构删除 | `src/core/RenderBatchPool.cpp:33-76`、`src/core/Engine.cpp:168` |
| 每个 shader 的实例布局统一为 `UIInstanceData`（144B：`mat4` + 5×`vec4`） | `src/renderer/resource/ssbo/SSBOLayoutBuilder.h:32-51` |
| 只有 `frameState->isSSBOSupport && batch.isSSBOShader && batch.materials.size() > 1` 才走 `renderSSBOBatch`；单实例批走标准路径（每对象 uniform + 对象自己的 VertexArray） | `src/core/BatchManager.cpp:156-170, 281-306` |

因此“SSBO 数量”= **曾经进入 SSBO 路径的池槽位数**（每个池槽位一个 `GlSSBO`），活跃绑定数 = 本帧 SSBO 批次数。它随“峰值并发批次数 + 批次碎片化程度”增长，而不是随实例总数或帧数增长；但池槽位的容量按该槽位历史最大负载只增不减。

### 2.2 上传、环形分段与帧隔离

- 填充：主线程 `BatchManager::renderSSBOBatch → SSBOManager::updateSSBO(batch)`（`BatchManager.cpp:266-276`、`SSBOManager.cpp:15-51`），从 `batch.ssboLayout` 取 layout（`shaderName` 仅用于错误日志），`resize(n × elementSize)` 后逐实例 `fillSSBOInstance`，再 `update()` 发一条 `Cmd_UpdateSSBO` 命令（多线程模式下 payload 持有 `shared_ptr<SSBOData>`）。
- GPU 侧（渲染线程）：`GLRenderDevice::updateSSBO`（`GLRenderDevice.cpp:940-987`）在持久映射存储中按 `m_ssboFrameSequence % 3` 选段，写入前等待该段上一次 fence（上限 50ms），memcpy，`glBindBufferRange(binding=0, ...)`，记录 `(ssbo, section)`；容量不足时 `ensureSSBOStorage` 重建 `glBufferStorage` 并把该 SSBO 全部分段 fence 删掉重建（`GLRenderDevice.cpp:847-938`）。
- 帧末：`RenderDeviceProxy::endFrame()`（单线程直通）或渲染线程 `executeFrame` 后调用 `GLRenderDevice::endSSBOFrame()`（`RenderDeviceProxy.cpp:1119-1129, 1233-1262`），对 `m_ssboFrameSectionWrites` 每条记录插入 fence 并推进帧序号。
- 语义正确性：环形分段按“渲染提交帧”隔离，单线程/多线程路径一致；上传失败有 LOG_E，析构汇总 created/recreated/sectionWaits/timeouts。

### 2.3 绘制形态：不是硬件实例化

- `VertexArray::updateFromMeshes`（`VertexArray.cpp:71-234`）把批内所有 Mesh 的顶点/索引**拼接成一个 VBO**，每个顶点多写一个 `float` 属性 `a_batch`（值为批内实例序号），再发 `RENDERINGTHREAD->updateVBO`（`glBufferData(..., GL_STATIC_DRAW)`，`GLRenderDevice.cpp:209-264`）。批内任一 Mesh 的 revision 或列表变化就整批重建重传。
- `VertexArray::draw` 只以 `instanceCount=1` 调 `drawVBO` → 普通 `glDrawElements`（`VertexArray.cpp:237-240`）。并没有使用 `glDrawElementsInstanced`。
- 顶点着色器：`a_batch` → `instanceBatchID()` → 用 `instances[batchID].model` 变换（`instance.vert.glsl:6-21`）；片元着色器：`flat in int v_batchID`，再按同一索引从 SSBO 读颜色/属性（`button.frag:1-24`、`font.frag:42-69`、`instance_accessors.glsl:5-29`）。SSBO 绑定固定 `binding = 0`（`instance.glsl:13-15`）。
- 标准路径用同一份 layout 打包为 `u_color0/u_geomAttr/...` uniform（`packSSBOLayoutUniforms`，`SSBOFieldBinding.cpp:93-120`），两条路径视觉一致由不变量 22 的参数绑定护栏约束。

### 2.4 动态列表变化路径

1. 每帧 `MeshRenderer` 等把 `RenderItem{material, meshFilter, transform, clipRect, displayLayer, batchKey, revision}` 交给 `BatchManager::addRenderable`（`BatchManager.cpp:34-59`）。
2. `renderBatches` 用 `BatchBuilder::areRenderItemListsEquivalent` 逐项比较：指针同一、`displayLayer`、`clipRect`、`BatchCompatibilityKey`（material hash + mesh hash）全等才算未变（`BatchBuilder.h:27-46`）。**任一项加入/删除/换序/改层/改裁剪/换材质或 mesh 兼容状态，都整帧 `buildBatches`**（`BatchManager.cpp:64-75, 200-214`）。
3. `buildBatches` 先 `RenderBatchPool::releaseAll(m_batches)`，再按新分组 `acquire`。`releaseAll` 对**每个**归还的 `VertexArray` 调 `invalidateMeshCache()`（清空网格上传缓存），这是 [DUAL_DISPLAY_FEASIBILITY.md](../design/DUAL_DISPLAY_FEASIBILITY.md) §9.1 为多屏 Independent 模式下“批次池轮换 + weak_ptr 地址复用导致新旧内容闪烁”加的修复。
4. 下一帧绘制时，每个批次的 `VertexArray::needsMeshUpload` 因缓存清空返回 `true`，**所有批次都重新遍历 Mesh、重拼顶点/索引、重传整批 VBO**，与“只有被显示/隐藏的那个控件所属批次变化”无关。文档 §9.1 也明确“仅重建帧强制首帧重传”。
5. SSBO 侧不受缓存翻转影响：`renderSSBOBatch` 每次绘制都 `updateSSBO`，列表未变时也全量重填。动态显示/隐藏场景下，“重建帧”常见，第 4 步是每帧都发生的全量 VBO 重建 + 全量 VBO 上传。

批次分组本身是**相邻合并**：`canBatch` 只比较相邻项的 `displayLayer / clipRect / batchKey`（`BatchBuilder.cpp:5-9`），严格保持 painter's order，不做排序/重排（与 Godot 4.8 一致，正确性优先，维持不变量 7-9）。因此交替显示/隐藏不同材质/层/裁剪的控件会天然产生碎片化批次，这是语义要求而非缺陷；但资源管理必须能承受这种碎片。

---

## 3. 合理性评估

### 3.1 SSBO 选型为什么成立

- **容量与灵活性**：UI 实例数据 144B，UBO 受 `GL_MAX_UNIFORM_BLOCK_SIZE`（GLES/桌面最低 16KB）约束，大批次必须切块；SSBO 无此约束，并按 std430 可数组索引，天然支持“批内任意多实例、每个实例独立参数”。
- **不占顶点属性槽**：顶点属性最低 16 个，合并几何已用 position/batch/color/uv/normal 等；把 144B 实例数据拆成 9 个 `vec4` 实例属性会挤占属性槽（且需要硬件实例化配合），SSBO 用 per-vertex `a_batch` 索引绕开属性预算。
- **符合既有架构准则**：不变量 22 要求控件差异化参数进实例槽而不是材质状态/mesh/新变体；`SSBOFieldBinding` 声明式 layout + 升级护栏让“颜色/进度/状态/动画相位”等值变化不打断合批，这是 UI 合批的灵魂。
- **平台可行**：目标 QNX 为 GLES 3.2（SSBO 核心，持久映射走 `EXT_buffer_storage`），桌面 GL≥4.4；上传路径已是持久映射环形分段，无逐帧 `glBufferData` 重分配，帧隔离有 fence，能力不足有诊断，没有错误地假设桌面/ES 差异。
- **与标准路径同源**：两套路径共用绑定表与实例布局，新增控件只补 layout，不新增 shader 变体，维护成本可控。

结论：**在“实例数据载体”这一层，SSBO 是当前约束下的合理选择；不需要改成 UBO 或退回逐对象 uniform。**

### 3.2 “一批一个 SSBO”的具体代价

它不是说内存浪费或不正确，而是**资源与同步的粒度跟错了对象**：

1. **GPU 缓冲对象数 = 池槽位数**。每个 `RenderBatch` 槽位一个 `GlSSBO` + 一个 `VertexArray`（VAO + 2 个 VBO）。批次数涨，GL 对象数、创建/销毁命令、`ensureSSBOStorage` 重建次数（池槽位轮换到更大批次时容量爬升，遇更大批次就 `glBufferStorage` 重建并删全部 fence）都涨。没有上限诊断的“按池槽位历史最大值 ×3 分段”会让内存驻留高于“单帧峰值总和”。
2. **同步对象按 SSBO 逐批落账**。每帧每个写入过的 SSBO 在 `endSSBOFrame` 各插入一个 fence；有 backdrop/重复绘制时同批同段还会多次 memcpy、多条记录（见 3.4）。共享 arena 后每帧只需 1 个 fence 覆盖全部实例写入（同一帧的所有批次写入同一段，一次 sync 即可判定可复用性）。
3. **每批一次 staging 分配 + 一条上传命令 + 一次 `glBindBufferRange`**。主线程每批从 `SSBOData` 回收池取一块 staging、每批发一条 `Cmd_UpdateSSBO`；渲染线程每批 memcpy + 绑定。批次数为 10 量级时这些是微秒级噪声；碎片化到 60~100 批时，绑定/命令/fence 对象管理开始与实例填充本身同量级。
4. **容量对齐浪费**：每批独立按 256B 对齐并 3 倍分段，小批次（2~5 实例）浪费比例显著；单实例批不走 SSBO 路径，2 实例批按 144B×2=288B→对齐 512B/段→1.5KB/SSBO，而实际数据仅 288B×3=864B。属于小头，但方向明确。
5. **耦合导致动态 show/hide 的 churn 传导到 GPU**：批分组是帧内瞬态结果；把 GPU 缓冲挂在批对象上，使“显示/隐藏导致的分组变化”变成“池槽位轮换 + 容量重估 + 潜在重建”。在动态 HMI 里这是反模式：资源生命周期应该跟设备/帧走，批只描述“用哪段数据”。

数量级举例（300 个 UI 控件、144B/实例、批次数 12）：

| 项 | 当前（每批一 SSBO） | 共享 arena |
|---|---|---|
| 单帧实例数据总量 | 300×144 = 43.2KB | 同左 |
| GPU 驻留 | Σ各池槽位 3×align(历史最大 n×144) | 3×align(峰值单帧总字节) |
| 绑定的 SSBO 对象 | 12 个 | 1 个 |
| 每帧 `glBindBufferRange` | 每 SSBO 批 1 次 | 每 SSBO 批 1 次（绑定区间），对象不变 |
| 每帧 fence | 12 个（写入批次数） | 1 个 |
| 每帧 staging 分配/上传命令 | 12 次 | 1 次（整帧 arena） |
| 池槽位容量重建 | 随轮换可能多次 | 仅 arena 扩容时 1 次 |

数据量本身很小，所以**不要用“内存爆炸”描述现状**；真正的理由是对象/同步/命令数量随批次数增长，且与动态批次结构强耦合。

### 3.3 动态 HMI 下比 SSBO 粒度更优先的问题

按对“频繁 show/hide + 状态变化”场景的预期影响排序：

1. **VBO 失效粒度（最大项）**：如 2.4 所述，列表一变 → 全批次 `invalidateMeshCache` → 整批 VBO 重拼 + `glBufferData` 上传。UI 控件几何很小但**文本 Label 是把整串字形烘焙进 Mesh**，隐藏一个控件可能触发同批其它文本的整批重拼。show/hide 频繁时等于每帧重走静态 UI 最贵的一段。
   - 注：§9.1 的修复是为真实多屏 bug 加的，不能简单删除；需要以该双屏用例为回归基线，确认根因（weak_ptr 地址复用/池槽位轮换）并把失效粒度收窄到“组合实际变化”或“仅失效被复用的 VAO 且由 `needsMeshUpload` 的精确比对兜底”。`needsMeshUpload` 当前已比较网格指针 + revision + program，必要时补充结构签名（顶点数/属性集合/索引数）而不是全池清空。
2. **每帧全量重填与字符串工作**：`fillSSBOInstance` 每个字段经 `materialProperty` 字符串查 Material 的 `unordered_map`（R-1 已立项：每帧数千次 map + 临时字符串）；`validateBatchParamBindings` 每帧逐材质 `collectParamNames` 构造字符串并查 set（仅在批内材质数 >1 时，但动态 UI 几乎全是多实例批）。动态 HMI 里很多控件颜色/进度只在变化时改，但当前每帧全填。缓解路径：P0 校验门控 + P1 arena 上传一次 + R-1 槽位化 + 按实例槽来源 revision 聚合签名跳过未变批次（B2 第二阶段）。
3. **片元阶段 SSBO 读取**：`instanceDisplaySize/instanceRounding/instanceColor/instanceUseTexture/instanceAlpha/instanceState` 都是独立的 `instances[instanceBatchID()]` 读取（`instance_accessors.glsl`），在片元里对每个像素执行。对 TBDR（QNX 车机典型为 Adreno/Mali 类）来说，片元阶段的动态索引全局内存读会增加 L1/L2 往返；且 `a_batch` 作为逐顶点浮点属性还使顶点数随实例数线性膨胀（每矩形 4 顶点 × 1 float，文本整串字形也一样）。Godot 4.8 的做法是实例数据走 `divisor=1` 顶点属性、片元只消费 varying，不读 storage buffer（见 §4）。
4. **整帧重建的 O(N) 合批扫描**：低优先级。300 节点下收集/合批扫描本身 <0.2ms（`PERFORMANCE_OPTIMIZATION_ROADMAP.md` §7 估算），先解决上面的重传更划算；不要为此引入复杂增量分组。

### 3.4 正确性与风险观察（待验证，不改变本次结论）

- **同帧重复写同一分段**：`renderBatchToBackdrop` 按刷新区域循环 `drawBatch`，随后屏幕路径再次 `drawBatch`；每次 `renderSSBOBatch → updateSSBO` 都对同一 SSBO、同一 `sectionIndex` 再 memcpy、再 `glBindBufferRange`、再 `emplace_back(ssbo, section)`。帧内 `m_ssboFrameSequence` 不变，理论上同一帧内容相同所以幂等，但在 GPU 尚未消费前一次 draw 时再次写同一映射内存属于数据竞争，且 `endSSBOFrame` 对重复记录多次 `glFenceSync`/删前一个 sync（浪费且诊断失真）。共享 arena 后“每批每帧写一次、draw 绑定同一区间”自然消除；在现状下也应加“本帧已上传”标记跳过重复写。
- **每帧校验护栏成本**：`validateBatchParamBindings` 是正确性护栏（不变量 22），但当前每次 `updateSSBO`（每帧每多实例批）都全量跑，未按材质/参数修订缓存。动态场景下应当按“材质修订 / 首次见到该材质组合”执行，或降级到调试档，同时保留限流告警能力。
- **池归还即全量失效**：见 3.3 第 1 条，是动态场景的最大隐性成本，且与“VBO revision 缓存跳过上传”的设计初衷冲突。
- **单实例批走标准路径**：显示/隐藏使某些批次退化为单实例时会切到标准路径（每对象 uniform + 对象自带 VAO/VBO），与相邻批次的 SSBO 路径交替会多出 program/uniform 切换；阈值本身不是错误，但动态场景下批次尺寸在 1↔2 间抖动会放大路径切换成本，P0/P1 落地后用统计面观察。
- **未做视口剔除**：当前按项目决策不做（见 Godot 对标 §6 B1）；动态 HMI 若出现屏外隐藏元素再评估，此处维持现状。

### 3.5 什么时候现状已经足够

如果实测场景满足：批次数稳定在个位数~十几、显示/隐藏集合低频变化、目标板 GPU 对片元 SSBO 读不敏感——那么现状 SSBO 路径的额外对象/同步开销可忽略，**只需要 P0（尤其 VBO 失效粒度）即可**，P1 arena 作为节点数上千或 show/hide 高频时的前置改造。这与项目“需求驱动抽象”的原则一致：不要把第 5 节的 P1 当成无条件重构。

---

## 4. 其他引擎怎么做

| 引擎 | 实例数据载体/下发 | 缓冲资源与生命周期 | 合批形态 | 对 MorrowUI 的启示 |
|---|---|---|---|---|
| **Godot 4.8**（Canvas GLES3/RD，本地源码对标见 [GODOT_CANVAS_BATCHING_COMPARISON.md](GODOT_CANVAS_BATCHING_COMPARISON.md) §4） | 128B `InstanceData` 走 **带 `divisor=1` 的顶点属性**（locations 8..15），片元只读 varying；全场共享单位四边形索引，**顶点缓冲零重传** | `DataBuffer` 按 16384 实例 ≈2MB 分块，persist-mapped + 3 帧 fence；满则拆批换下一块缓冲；帧首检查 fence，超 2 帧等待 | 严格相邻合并（z 桶/ysort 除外），item/command 级断批；文本是**字形级实例** | 资源缓冲与“批次”解耦；实例数据用硬件属性+ring；动态只改实例流，几何不重传 |
| **Unity**（UGUI + SRP Batcher / GPU Instancing） | UGUI 把顶点色/UV 等烘焙进动态顶点流（无 SSBO）；GPU Instancing 用逐实例属性缓冲 + `DrawMeshInstanced`/间接路径 | SRP Batcher 把材质 CBUFFER 持久驻留 GPU，减少逐 draw 常量上传；实例属性按 draw 的实例缓冲组织 | 同 shader 变体/同材质状态合批；动态合批做顶点变换合并（有限规模） | 两条路：小数据进顶点流、逐实例数据可用实例缓冲；持久材质常量缓冲避免每帧重复提交（MorrowUI 已有实例槽+材质持久化，差异不大） |
| **Unreal**（Slate/UMG） | 每帧把元素顶点/索引写入池化动态缓冲；实例化层用实例数据流（按 view 收集实例数据再提交） | 帧级瞬态缓冲池/子分配，不按元素建 GPU 对象；draw 以“批元素区间”描述 | 状态/裁剪/材质断批，元素批量提交 | **帧级缓冲池 + 区间描述** 与本文 P1 同构；UMG 未为每个批次建独立缓冲 |
| **Filament** | 逐 draw 常量走**环形动态 UBO + 绑定偏移**；实例变换走逐实例结构化数据（按实例索引） | 每帧环缓冲分段，fence 帧隔离；无 per-draw 新建 UBO | 无 2D UI 合批，但“动态偏移绑定环缓冲”是渲染器通用范式 | 用 **绑定区间/偏移** 共享缓冲，而不是让每个批拥有缓冲 |
| **bgfx / Skia(Ganesh/Graphite) / Qt RHI** | transient vertex/index/instance buffer 采用帧级 pool/arena 子分配；批次记录 offset/size；Skia 的 draw op 按 instanced/批处理，避免逐 draw 上传大块数据 | buffer 对象按帧池/chunk 复用，超过 chunk 再分配；fence 按帧/槽位而非按批 | 状态排序/相邻合并，批次只是描述 | “批 = 区间描述 + 状态”是 UI/2D 渲染器的共同选择；每批独立 GPU buffer 罕见 |
| **Dear ImGui** | 每帧单份顶点/索引缓冲（按窗口/纹理分段），draw cmd 只记录区间与 scissor/纹理；**不用实例化/SSBO** | 单缓冲帧级复用，顶点直接写 CPU 可见环形/一次性 buffer | 按纹理+裁剪合并，极少 draw | UI 规模小、状态简单时“单帧 arena + 区间”已足够；但 ImGui 无每控件独立材质/变换模型，不能照搬其“无实例数据”做法 |
| **Unity Entities Graphics / GPU-driven 类** | GPU 持久实例表 + 间接绘制/剔除，CPU 不逐帧写实例数据 | 持久 GPU buffer + 双缓冲槽位 | 大规模场景 | 仅当实例数上万、需要 GPU 驱动剔除时才有价值；HMI 不引入 |

**提炼出的共同模式：**

1. **缓冲资源生命周期与逻辑批次解耦**：buffer 属于“帧/设备/池 chunk”，批次只记录 offset/count（或直接绑定区间）。没有主流引擎以“一个逻辑批次一个独立 GPU 缓冲”作为常态。
2. **帧级环形/池化 + 少量 fence**：fence 按帧槽位/chunk，而不是按批次数；写满再分配新 chunk，稳态零阻塞。
3. **实例数据尽量走顶点阶段可缓存路径**：divisor 顶点属性或“顶点阶段读一次 + flat varying”，片元阶段不反复动态索引 storage buffer（Godot 最具代表性；Filament/Unity 的实例数据同样服务于顶点阶段）。
4. **动态 UI 只改动实例流**：几何（单位四边形/字形图集）与实例数据分离，显示/隐藏/换色只更新实例区间；MorrowUI 当前把几何烘焙进 VBO 并在列表变化时整批重传，是动态场景最大差异点。
5. **简单场景不过度设计**：ImGui 级别的数据规模用单帧顶点 arena 即可；GPU-driven 只在超大场景成立。

---

## 5. 建议方案与优先级

总体原则：**保留 SSBO 与现有 144B 实例布局/绑定表体系；先修正“资源生命周期绑定批次”和“动态变化放大重传”两件事，再按测量决定是否走向硬件实例化几何流。** 所有改动保持不变量 7/8/9/21/22：不改绘制顺序语义、不改两路径视觉一致性、补峰值/扩容诊断（不变量 13/20）、遵守关停协议（不变量 23/24）。

### 5.1 P0：低风险、针对动态场景的高收益修正

#### P0-1 收窄 VBO 缓存失效粒度（优先做）

- 现状：任一列表变化 → `releaseAll` 对池内每个批次 `invalidateMeshCache()` → 所有批次 VBO 重拼重传（`RenderBatchPool.cpp:46-48, 64-66`；`DUAL_DISPLAY_FEASIBILITY.md` §9.1 记录了为多屏闪烁问题引入）。
- 方向：以双屏 Independent 的最小复现为回归用例，确认 §9.1 的根因是否已被 `needsMeshUpload` 的“指针 + revision + program + 属性集合”精确比对覆盖；把“批次结构变化”与“VAO 内容失效”解耦——只有 `VertexArray` 实际被另一套网格组合复用时才失效（或在 `updateFromMeshes` 入口比对组合签名，不匹配即上传），而不是整池清空。若地址复用仍是风险，用“网格唯一 ID/内容 revision 组合签名”替代裸指针判断，保留强校验。
- 收益：显示/隐藏仅改变批次分组时，未变的批次（大量静态控件/文本）不再重拼 VBO、不再 `glBufferData`；这是动态 HMI 最直接的一笔。
- 验收：新增可复现“显示/隐藏单个控件”的自动化场景，统计 cache-miss 帧的 VBO 上传次数/字节：修复前 O(所有批次)，修复后 O(受影响批次)；双屏 Independent 用例不重现闪烁。

#### P0-2 SSBO 同帧去重写

- 现状：同一批次同帧可多次 `renderSSBOBatch`（backdrop 区域循环 + 屏幕路径；见 3.4），每次 `updateSSBO` 重填 staging + memcpy + `glBindBufferRange` + 记录 fence 条目。
- 方向：批次记录 `uploadedFrameSerial`（或复用现有 revision 机制），同帧二次绘制只做绑定不重填；`endSSBOFrame` 对 `(ssbo, section)` 去重后只插一个 fence。若随后 P1 落地为 arena，此条自然并入“每批每帧只写一次”。
- 验收：backdrop 场景下每批次每帧 SSBO 上传计数 ≤1，fence 数与 SSBO 写入批次数一致；时间线/画面不变。

#### P0-3 参数绑定护栏按需执行

- 现状：`validateBatchParamBindings` 每帧对每个多实例批、每个材质调用 `collectParamNames`（vector<string> 构造）并查 `unordered_set`。
- 方向：按 `Material` 修订 + `unordered_set`/layout 消费集合缓存校验结果，只有材质参数集变化（或开发调试开关打开、或首次见到该材质指针 + 修订组合）时全量校验；保留限流 LOG_W 与 `m_droppedParamHits` 统计，不改变不变量 22 的发现能力（丢参数仍会在参数集合变更时命中；如担心组合变化漏检，可把校验粒度降到“材质修订变化，或该 layout 下首次出现未消费参数组合”）。与路线图 R-1（SSBO 填充去字符串查找）共用“槽位化/缓存”基础设施，避免做两遍。
- 验收：稳态动态场景每帧校验成本≈0；引入新的未登记参数仍产生限流告警并有测试覆盖。

**实施记录（2026-12-28）**：

- **P0-1**：`VertexArray` 网格上传缓存改存 `Mesh` 唯一 ID（`Mesh::getId()`，进程内单调递增不复用）+ `getRevision()`，删除 `RenderBatchPool` 归还池时的全池 `invalidateMeshCache()`。池槽位轮换到不同网格组合时由既有的 `needsMeshUpload` 精确比对识别并重传；组合等价的批次（显示/隐藏只改变分组时大量存在）继续跳过 VBO 重建。多屏 Independent 的原修复场景由“ID 不复用”严格覆盖（比 weak_ptr 地址判断更强）。
- **P0-2**：`SSBOManager` 增加上传纪元（`BatchManager::renderBatches` 开头推进），`RenderBatch` 记录 `ssboUploadEpoch`；同帧重复绘制跳过 staging 填充/上传，仅经新命令 `Cmd_BindSSBO`（设备接口 `bindSSBO`）重新绑定当前帧已写入的环形分段区间。`GLRenderDevice` 记录每 SSBO 本帧最后写入的分段与字节数，拒绝跨帧/未写入时误绑。单线程与多线程路径均已实现，backdrop 多区域重绘不再重复 memcpy 与 fence 记录。
- **P0-3**：`Material` 增加参数名集合修订号（`m_paramNameRevision`，仅在参数名新增/删除时递增，参数值变化不递增；经 `MaterialInternal::paramNameRevision` 内部访问）；`validateBatchParamBindings` 按 `(material 身份, layoutName, paramNameRevision)` 缓存校验结果，仅在集合或 layout 变化时重扫，过期材质记录超过阈值时回收。不变量 22 的告警与 `m_droppedParamHits` 统计保持不变。
- **验证**：`DebugDemo --frames 5 --report-json`（单线程与 `--multithread`）及 `BackblurDemo --report-json --frames 5`（backdrop 重复绘制 + 默认多线程）回归通过；M1/M3 公共头门禁通过。

### 5.2 P1：帧级共享实例 arena（推荐的结构性改造）

**目标**：让 GPU 实例缓冲的数量与批次数无关；批只描述本帧在 arena 中的区间（`offset` + `count` + `layout`），不再持有 `ShaderStorageBuffer`。

**设计要点**（最小改动面版本）：

1. **每个渲染设备一个实例 arena**（由 `GLRenderDevice`/Proxy 持有，归属资源域并纳入关停协议阶段 2/3；不是全局单例。多窗口共享同一图形上下文时共享 arena；独立上下文则每设备各自实例）。
2. **持久映射环形 3 段不变**：`glBufferStorage(WRITE|PERSISTENT|COHERENT)` + 3 个分段 + 每段 fence；区别是 fence 从“每个 SSBO 每段一个”变为“**每个 arena 每段一个**”。容量不足时整体重建并记录 recreate/超时诊断（不变量 13/20）。
3. **帧内子分配**：main thread 的 `BatchBuilder` 产出分组后，按分组顺序为每个 SSBO 批预留 `alignUp(n × elementSize, ssboOffsetAlignment)`（布局仍 144B；layout 不同也不冲突，因为 shader 只看到自己绑定区间内的相对索引）。`glBindBufferRange(binding=0, arena, batchOffset, n × elementSize)`——**GLSL 的 `instances[0]` 就是绑定区间的起点，现有 shader 与布局零改动**。对齐偏移只需 `GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT`（当前已在 `ensureSSBOStorage` 查询）。
4. **上传合并**：主线程把本帧所有批的实例数据写入一块 staging arena（连续 vector 或帧槽位缓冲），发一条 `Cmd_UpdateSSBOArena(offset, bytes)`；渲染线程 memcpy 到当前段并记录段 fence；帧末一个 fence。`SSBOData` 回收池从“每批一块”变为“每帧一块”（保留有界池与峰值诊断）。
5. **批次与绘制解耦**：`RenderBatch` 删去 `shared_ptr<ShaderStorageBuffer>` 字段，改为 `{instanceOffset, instanceCount, layout}`；`SSBOManager::updateSSBO(batch)` 不再“为批次上传”，而是把批次实例追加进当前帧 arena（或由 BatchManager 收集后一次提交）。`RenderBatchPool` 只保留 `VertexArray`（若 P2 不走合并 VBO，则进一步简化）；GPU 缓冲生命周期不再受批次池峰值影响。
6. **边界与诊断**：
   - 单帧超限：arena 按高水位/倍增扩容并 LOG_I recreate；若设硬上限，明确降级策略（例如拆到第二块 arena 或回退标准路径）并计数，禁止静默截断（不变量 13）。
   - 同帧重复绘制：批数据只写一次，多次 draw 绑定同一区间——自然消除 3.4 的重复写/fence。
   - 关停：arena 在资源所有者释放阶段经 `GPUResourceDomain` 删除，顺序与现有协议一致。
   - 关停阶段 5 的现有 `EndSSBOFrame` / 统计接口同步调整；测试用现有单线程/多线程一致性与离屏/backdrop 视觉回归覆盖。

**预期收益**：SSBO 对象数、帧末 fence 数、上传命令/staging 分配数由 O(batches) 降到 O(1)/帧；GPU 驻留从“各池槽位历史峰值之和 ×3”降到“单帧峰值 ×3”；批量 show/hide 导致的池槽位轮换不再触发 `glBufferStorage` 重建。**着色器、实例布局、合批语义、绘制顺序均不变**，改动集中在 `BatchDataDefine/RenderBatchPool/BatchManager/SSBOManager/ShaderStorageBuffer/GLRenderDevice/Proxy` 的资源归属一圈。

**风险**：缓冲区所有权与关停协议变动（中等，已有 `GPU_RESOURCE_LIFECYCLE` 体系可遵循）；多窗口/多上下文下 arena 实例归属要明确（每设备、非全局）；`glBindBufferRange` 区间绑定需在单线程/多线程两条路径一致（现已在用，风险低）；arena 扩容时机若在帧内有挂起 fence，需要沿用当前“同线程顺序 + fence 重建”规则。

**实施记录（2026-12-28）**：

- **归属与生命周期**：arena 改为 `GLRenderDevice` 设备成员持有（单个持久映射 SSBO，3 分段 + 每段 fence），不进入 `ResourceRegistry`；关停阶段 2 由 `SSBOManager::releaseResources()` 经 `RenderDeviceProxy::releaseSSBOArena()` 入队删除命令（多线程在阶段 3 sync 执行，单线程直通），设备析构时不再有存活 GL 缓冲。`SSBOManager` 只保留 CPU staging 与偏移分配；`RenderBatch` 删除 `ssbo` 字段，只存 `ssboArenaOffset/ssboArenaSize`；`ShaderStorageBuffer` 类与 `GPUResourceDomain::deleteSSBO` 移除（`SSBOData`/`SSBOLayout` 保留）。
- **提交模型**：`BatchManager::renderBatches` 在提交开始调 `SSBOManager::beginSubmission()`，所有 SSBO 批（`materials.size()>1`）按 `GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT` 顺序打包进整次提交的 staging，再 `submitArena()` 发**一条** `Cmd_UpdateSSBOArena`；绘制时每批只 `bindSSBOArenaRange(0, offset, size)`（`glBindBufferRange` 绑定分段基址 + 批偏移），shader 相对索引不变。提交末尾 `endSubmission()` 发 `Cmd_EndSSBOArenaSubmission`：当前分段落 fence 并推进分段索引，fence 数 O(1)/提交；多窗口 Independent 下每个窗口的 `renderBatches` 各占一个分段。
- **对齐查询**：新增 `getSSBOOffsetAlignment()`，在既有启动期 `warmupTextureFormatCache()` 命令中顺带查询并缓存（不新增同步往返）；`GLRenderDevice::ensureSSBOArenaStorage` 按分段高水位增长并输出 created/recreated/sectionBytes/submissions/waits/bindRejects 汇总；`SSBOManager::releaseResources()` 输出 maxFrameBytes/batches/submissions/alignment 汇总。
- **验证**：`DebugDemo --frames 5 --report-json`（单线程与 `--multithread`）、`BackblurDemo --report-json --frames 5`（backdrop 重复绘制 + 多线程）通过断言；关停审计无 SSBO 残留；M1/M3 门禁通过。

### 5.3 P1.5 / P2：按测量推进的实例下发与几何形态优化

这些不是“SSBO 合批是否合理”的必答题，而是动态 HMI 场景把 P0/P1 做完后继续降本的候选，优先级取决于目标板 profiling：

1. **片元不读 SSBO（不做）**：顶点阶段已读 `instances[batchID]` 的 `model`；再把片元需要的 `color0/color1/geomAttr/stateAttr/extraAttr` 也在顶点阶段读出，用 `flat out` varying 传给片元（颜色/alpha/状态），片元 accessor 改读 varying。代价是 4~5 个 `flat` varying（16~20 个分量），GLES3 最低片元输入分量 60，现有 shader 加 pos/uv 仍在预算内，但需逐 shader 核对并保留标准路径分支。收益：片元不再做动态索引 SSBO 读取，TBDR 上通常明显；风险：varying 数量、驱动对不同 `flat` 类型兼容。放在 P1 后以 GPU 时间线实测决定。**本次决策：不做。**
2. **共享单位四边形 + 硬件实例化（对应 Godot B4 / 合并 VBO 的替代路径）**：对矩形/圆角/九宫格/渐变类控件，用固定 4 顶点 + 6 索引的共享网格，`glDrawElementsInstanced(count=N)`，顶点着色器用 `gl_InstanceID` 直接索引 SSBO（或实例属性），实例数据带 rect/uv/圆角/margin。UI 几何不再每批拼接 VBO，show/hide 只改变实例流；与 P1 arena 天然契合（`gl_InstanceID` 是批内相对索引，正好对应绑定区间内的 `instances[]`）。文本可进一步走字形级实例（B5），只对动态文本收益明显，需测量实例数膨胀与静态首帧成本。此项改动大，需先量出 P0 修复后 VBO 重建仍占 CPU 的比例。
3. **实例布局压缩（不做）**：2D UI 的 `model` 可压缩为 2×3 仿射（24B 替代 64B，Godot 即如此），144B → 约 104B；但需要第二套 layout/字段与 shader 宏，且 3D GUI（透视/任意旋转矩阵）不能直接用仿射，收益仅在带宽/填充受限时可见。先用目标板测量再定，不建议与 P1 混做。**本次决策：不做。**
4. **R-1（已立项）**：`fillSSBOInstance` 的字符串查表槽位化。与 P1 的“一次上传”叠加后，CPU 侧每帧成本从“每批逐字段 map + 每批 staging”收敛为“每帧连续写入 + 一次 memcpy”；这是动态场景 CPU 帧时间的主要可优化面。

**实施记录（2026-12-28，第 2、4 条；第 1、3 条不做）**：

- **第 2 条（共享单位四边形 + 硬件实例化）**：顶点 shader 以 `#pragma morrow instanced_quad` 标记矩形/圆角/九宫格/渐变类 shader（default_color、image_normal、image_oes、image_text_debug、image_nine_patch、button、progress_bar、gradient、check_mark、eye_icon、texture_button）。`GLRenderDevice` 持有共享单位四边形 VAO/VBO/EBO（位置属性 0，UV 同时供属性 2/3），新增 `drawInstancedUnitQuad`（经 Proxy 命令到 GL 线程 `glDrawElementsInstanced`）；实例化变体由 `MaterialInternal::buildShader(..., instancedQuad=true)` 加 `MORROW_INSTANCED_QUAD` 编译，顶点阶段用 `gl_InstanceID` 直接索引 arena 绑定区间、按 `displaySize` 还原局部坐标，`instanceQuadPosition/instanceQuadTexCoord` 公共帮助函数保持非实例化路径原样。`BatchCompatibilityKey` 增加 `instancedQuad` 字段，`MeshFilter::isStandardCenteredQuad()` 校验 mesh 是与 Transform 尺寸匹配的居中矩形（4 顶点/6 索引/矩形 UV，按 mesh 修订号与尺寸缓存）；不满足（如 `borderWidth>0` 的普通按钮、自定义网格、文本字形）自动回退合并 VBO + `a_batch` 路径。layout 增加 `MeshUVRect` 字段来源，Image/Button/ProgressBar/TextureButton 布局把网格 UV 矩形写入 `stateAttr`/`extraAttr`；TextureButton 布局的 `geomAttr` 改为 displayGeomSlot 并保持 `displaySize` 常驻材质。
- **第 4 条（R-1 去字符串查找）**：新增内部 `SSBOMaterialPlan`（字段偏移 + 指向 Material 参数节点的稳定指针），Material 的 GpuState 缓存 plan；`SSBOManager::appendBatch` 按 `(layout 名, paramNameRevision)` 判定失效/重建，重建时执行参数绑定护栏，填充阶段走 `fillSSBOInstanceResolved` 直接读指针，不再逐实例构造字符串或查 `unordered_map`；`m_consumedPropertiesCache` 改按 layout 名共享。plan 随 Material 生命周期释放，无额外全局 map/清理。
- **验证**：全量构建与 M1/M3 门禁通过；`DebugDemo --frames 5 --report-json`（单线程与 `--multithread`）与 `BackblurDemo --report-json --frames 5`、`BackblurDemo --avm-layout --report-json --frames 5` 断言通过；实例化路径计数（如 DebugDemo 5 帧 5 次、AVM 5 帧 25 次）与截图渲染正确；ControlsDemo/RangeControlsDemo 冒烟无 shader 错误。

### 5.4 明确不建议

| 方向 | 原因 |
|---|---|
| 把 SSBO 换成 UBO / 逐实例 uniform | UBO 16KB 上限强制切批；per-draw uniform 串行提交增加 API 往返；两者都不解决资源粒度问题，还要重写 shader 双路径 |
| 每批恢复 `glBufferData` / 逐帧新建 SSBO | 持久映射环形已解决重分配；回退会重新引入驱动同步与分配开销，且违背不变量 13/20 的诊断方向 |
| 每 shader 固定大小 SSBO 静态池 | 无法适配动态批次数与碎片化；容量估算硬编码在引擎里会变成新的脆弱点；arena 才是正确的“池” |
| GPU-driven / indirect / compute culling | 实例规模与 HMI 定位不匹配；违反非目标（不引入通用大型引擎设施）；单线程/多线程与 QNX 验证成本高 |
| 全局排序 / 跨元素重排来减少断批 | 违反不变量 7/8 与 painter's order 语义（Godot 文本 presort 当天回退是前车之鉴） |
| 引入完整 RenderGraph / ECS 渲染世界 | 与 ARCHITECTURE 非目标和当前痛点无关 |

---

## 6. 验收与测量建议

**新增/补齐诊断（`BatchStatistics` 或独立诊断汇总，按不变量 13/20 有峰值与溢出口径）**：

- 批次：`batchCount`（已有）、SSBO 批次数/标准批次数（已有）、cache miss 帧比例、批大小分布（1/2~8/9~32/>32）。
- 几何上传：每帧 VBO 上传次数与字节数、`invalidateMeshCache` 触发次数、重建批次时未变网格却被重传的批次数（P0-1 直接验收指标）。
- 实例上传：每帧 SSBO 写入字节数、SSBO 缓冲对象数、arena 高水位/扩容次数/等待超时（沿用现有 `ssboPersistent*` 口径）、每帧 fence 数、同帧重复上传被跳过的次数（P0-2）。
- CPU：`badParam` 校验耗时/调用次数（P0-3）、SSBO 填充耗时、字符串查找次数（R-1 复用）。
- GPU：目标板用厂商 GPU profiler 或 GLES 计时查询（EXT_disjoint_timer_query_es3）测片元 SSBO 读取 vs flat varying 两版本的片元耗时；不要用桌面 GL 结果代替 QNX 结论。

**测试场景（动态 HMI 代表性）**：

1. 300 节点仪表 + 持续动效（既有 Performance Roadmap 基线）；
2. 场景 1 上每帧随机显示/隐藏 10% 控件（验证 P0-1 后未变批次零 VBO 重传）；
3. 交替显示两种不同材质/层的控件（制造相邻碎片化批，观察批次数与 fence/对象开销）；
4. 背景模糊面板 + 视频 + 模糊区域内变化（验证 P0-2 同帧去重与 P1 arena 绑定区间）；
5. 双屏 Independent（回归 DUAL_DISPLAY §9.1 闪烁用例）；
6. 3D 视图（`MR3DSceneView`）按需显示/隐藏，与 2D 控件交错；
7. 单线程与多线程渲染模式逐像素/统计一致（不变量 14）。

**验收门槛**：

- 视觉与顺序语义不变：SSBO 路径与标准路径画面一致、backdrop 分段/underlay/裁剪顺序不变（不变量 7-9/21）。
- 动态 show/hide 场景：稳态 VBO 上传次数与“实际变更几何的批次数”同阶（P0-1）；每帧 fence 数 = O(1)（P1）；GPU 驻留 ≤ 峰值单帧实例字节 ×3 + 对齐余量（P1）。
- 诊断有界：arena 扩容/超限、回收池峰值有计数有 LOG（不变量 13/20）。
- 关停无泄漏：资源审计存活 GPU 对象 = 0，五阶段协议不被破坏（不变量 23/24）。

---

## 7. 代码与文档索引

| 主题 | 位置 |
|---|---|
| `RenderBatch`（含每批 `ssbo` 字段） | `src/core/BatchDataDefine.h:28-42` |
| 批次池按 shader 池化 `VertexArray + ShaderStorageBuffer`、归还时失效 VBO 缓存 | `src/core/RenderBatchPool.cpp:11-72`、`src/core/RenderBatchPool.h:18-43` |
| 增量合批判定、重建、路径选择（`materials.size()>1`） | `src/core/BatchManager.cpp:64-75, 156-170, 200-245, 266-306` |
| 相邻合批键与 `RenderItem` 等价比较 | `src/core/BatchBuilder.cpp:5-64`、`src/core/BatchBuilder.h:17-46` |
| SSBO staging 与逐帧填充 / 参数绑定护栏 | `src/renderer/resource/ssbo/SSBOManager.cpp:15-87`、`ShaderStorageBuffer.cpp:20-36` |
| 统一 144B 实例布局、字段绑定与标准路径打包 | `src/renderer/resource/ssbo/SSBOLayoutBuilder.h:23-51`、`SSBOFieldBinding.cpp:55-120` |
| 合并 VBO + 逐顶点 `a_batch` + 非实例化 draw | `src/renderer/resource/VertexArray.cpp:71-240`、`GLRenderDevice.cpp:209-264, 270-295` |
| 持久映射三段环形、fence 等待/重建、帧末 fence | `src/renderer/device/GLRenderDevice.cpp:826-1007`、`GlResourceObjects.h:112-136` |
| SSBO 上传命令与帧边界 | `src/renderer/device/RenderDeviceProxy.cpp:938-968, 1119-1129, 1233-1262` |
| 实例 SSBO 访问（VS/FS）与片元读取 | `assets/shaders/common/instance.glsl`、`instance.vert.glsl`、`instance_accessors.glsl`、`button.frag:13-24`、`font.frag:42-69` |
| 动态列表变化导致 VBO 全量重传的来历与边界 | [DUAL_DISPLAY_FEASIBILITY.md](../design/DUAL_DISPLAY_FEASIBILITY.md) §9.1 |
| Godot 4.8 对标（B2/B4/B5、实例属性与 ring） | [GODOT_CANVAS_BATCHING_COMPARISON.md](GODOT_CANVAS_BATCHING_COMPARISON.md) |
| 运行时 CPU 热点（R-1、R-2）与启动同步项 | [PERFORMANCE_OPTIMIZATION_ROADMAP.md](../road_map/PERFORMANCE_OPTIMIZATION_ROADMAP.md) |
| 架构不变量（顺序、SSBO 实例槽、关停协议） | [ARCHITECTURE.md](../ARCHITECTURE.md) §7.6、§14 |
