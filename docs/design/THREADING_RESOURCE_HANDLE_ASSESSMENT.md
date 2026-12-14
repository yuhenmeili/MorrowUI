# 多线程数据交互与资源句柄映射评估（对标 Filament / Godot）

> **状态**：建议路线已实施（2026-12-12，dev 分支逐项提交 47da596…2cad321；
> 各项状态见第 8 节，落地摘录见下方"实施记录"）。QNX 目标板验证（0' 阶段 5、
> 4.5 帧深度跟手性、镜像模式 RT 栈）仍待上板。
> **实施后复核**：2026-12-14 复核当前 HEAD，后续优化见第 10 节；其中 10-2~10-8
> 已实施，10-1 按车机 Cluster 场景（<100 字）暂缓（不改变第 8 节已落地项的结论）。
> **日期**：2026-12-11。初版基线 `dev` @ `3ac99a8`；**同日复核修订**，复核基线 `dev` @ `759f0c3`
> （已含 `444416d` "GPUResourceDomain 单一出口 + 显式关停协议"，以及 `b851ac7`~`70f0000` 的字形图集
> R8 分页 / 脏矩形上传 / 工线程异步生成）。复核之后又合入 `ee38afa`~`d898dd6`（字体特效、uniform
> location 缓存），不涉及本文引用的行号；受其影响的两处结论已就地更新（第 3 节结论 3、5.1 观察 3），
> 实测数据仍为 `759f0c3` 口径。
> 对照 Filament @ `8acd17e46`、Godot @ `b05456ca64`（均为 2026-12-10 的本地源码，逐行核实）。
> **定位约束**：轻量 3D GUI 渲染引擎，极致启动速度与性能，Windows / Linux / QNX（及 Android）。
> **证据标注**：【代码】= 源码走读（附 文件:行号，行号以复核基线为准，标注"初版"的除外）；
> 【实测·初版】= 初版基线上的测量（MSYS2 clang64，Intel 核显驱动 31.0.101.4502）；
> 【实测·复核】= 复核基线上的测量（MinGW GCC 13.1，Debug 与 RelWithDebInfo 各一份，驱动
> 32.0.101.6881；仓库外临时目录构建，方法见附录 B）。两批口径不同，只看量级，QNX 目标板需复测。
> **关联文档**：命令流形态与各引擎的同构性已在
> [RENDER_THREAD_COMMUNICATION_COMPARISON.md](../analysis/RENDER_THREAD_COMMUNICATION_COMPARISON.md) 结论，本文不重复；
> 句柄体系见 [RESOURCE_HANDLE_REFACTOR.md](RESOURCE_HANDLE_REFACTOR.md)；资源域与关停协议的设计及
> 实施记录见 [GPU_RESOURCE_LIFECYCLE_PROPOSAL.md](GPU_RESOURCE_LIFECYCLE_PROPOSAL.md) §3、§9；
> 字形图集分页与工线程见 [FONT_ATLAS_PAGING_ASYNC_PROPOSAL.md](FONT_ATLAS_PAGING_ASYNC_PROPOSAL.md)；
> 性能条目编号见 [PERFORMANCE_OPTIMIZATION_ROADMAP.md](../road_map/PERFORMANCE_OPTIMIZATION_ROADMAP.md)；
> 公共面契约见 [INTEGRATION.md](../INTEGRATION.md) 与
> [PUBLIC_API_ENCAPSULATION_PROPOSAL.md](PUBLIC_API_ENCAPSULATION_PROPOSAL.md)。

---

## 0a. 实施记录（2026-12-12）

| 项 | 提交 | 落地摘要 |
|---|---|---|
| 0（4.1 R3） | `47da596` | 工线程 t_fonts / EDT 工作区改 WorkerLoop 栈上对象；`encodeGlyphSdf` 增加 `EdtWorkspace&` 入口 |
| 0'（4.1 R2） | `21dfd6d`+`1f58aa5` | 阶段 5 解绑/排空责任方重排：多线程渲染线程退出路径先排空后解绑，单线程代理析构排空后解绑；EGLWindow::terminate 判空 |
| 2（第 7 节） | `1fd35f5` | 直绑纹理后同步单元缓存；GLStateCache 增加 activeTextureUnit 追踪 |
| 3（4.4-1/2/5） | `288783e` | m_quit 原子量；checkSSBOSupport / reflectSSBOBlock 溢出保护；syncRenderThread 返回 bool，阶段 3 失败跳过阶段 4 审计（R4）；~CommandBuffer 调 clear() |
| 5（4.3） | `44bf5f8` | 默认 2MB×3 槽（决策点 1 取高端，QNX 启动帧留余量）；unique_ptr 不清零分配；高水位关停汇总 |
| 8（4.1 R1） | `1f58aa5` | 待回收帧排空移入渲染线程退出路径（实测排空 queue=3、主线程析构 queue=0） |
| 9（4.5） | `9d30a96` | RenderDeviceOptions::maxFramesAhead（默认 1），上板量跟手性 |
| 10 | `0b4ee3f`/`f94ca94`/`a618c65`/`6435681`/`c8e5dd9` | 线程命名（morrow-render/glyph/gltf/input）；格式查询渲染线程真实查询+缓存；GLTF 可 join 并阶段 2 汇合；删 RingBuffer/Thread/ShaderReflection/无调用方接口（-834 行）；DebugDemo --multithread、probes 入 CMake、审计断言 Debug 构建默认开启 |
| 11（5.7） | `f008a60`/`d2b50de`/`2cad321` | Material 句柄进 pimpl + MaterialInternal；Texture 同型 + TextureInternal；设备侧 RT 栈替代 FrameState::screenRenderTarget；ResourceHandle.h 迁回实现层；M1 门禁加 Hw* 禁用词 |

未立项：6（ResourceRegistry 槽位复用 + generation）——决策点 3 维持"先在目标板
观察句柄增长速度再定"。决策点 4 / 5 已落地（10 批次内）。

---

## 0. 结论速览

| 问题 | 结论 |
|---|---|
| **多线程数据交互有没有问题？** | 骨架正确：命令流 + 环形槽 + fence 回收 + worker→主线程派发，稳态热路径**没有性能瓶颈**（第 3 节：句柄查表 1~2ns、线程交接约 1µs、命令编码 4~50ns/条）。问题全部集中在**边界路径**。初版最严重的**关停顺序**（P0）已由 `444416d` 的五阶段关停协议修复，【实测·复核】删除命令在渲染线程、上下文存活时执行，渲染线程 join 之后才销毁窗口，关停审计为 0（4.1）。但复核发现四个残余，其中两个仍是 P0：**字形工线程的 `thread_local` 析构在开发机工具链上崩溃，带文字的场景 `~Engine` 走不到阶段 3**；QNX 路径阶段 5 的 `terminate()` 按代码会解引用已置空的渲染线程服务（未上板验证）。 |
| **有没有更好的优化方案？** | 有，但都不需要换架构。按收益排序：修字形工线程 `thread_local` 崩溃（否则关停协议在开发机走不完）→ 核实并修 QNX 阶段 5 `terminate()` → 命令缓冲改惰性分配并下调默认值（S-3 增量，默认配置下启动花 12~16ms 且常驻 48MB）→ 帧深度做成可配置（R-7 第 3 条，改一行即可）。初版排第二的**字形图集脏矩形上传已实施**（4.2）。状态缓存同步（第 7 节）是正确性修复，与上述各项独立，应尽早。 |
| **句柄→资源映射够不够？要不要像 Filament？** | 结论不变：**映射方式够用，而且比 Filament 更轻**——`ResourceRegistry` 是数组下标直取，无哈希无锁，与 Godot RID 式查表没有差别，比一次 GL 调用小三个数量级，**不建议**照搬 Filament 的地址编码 arena。值得借的 Godot RID 三件事里，**退出泄漏报告已落地**（关停协议阶段 4 审计 + `~ResourceRegistry` 兜底报告）；槽位复用与失效检测未做，是否要做取决于"句柄 ID 单调不复用"这个既定前提（第 5 节）。另有两处句柄值进了公共面（Material 的程序句柄、FrameState 的 RT 句柄），与 `INTEGRATION.md` §3 等既有表述相悖，调用方全在引擎内，收敛方案与三项决策已定（5.7）。 |

复核对照（逐条见对应章节）：

| 初版条目 | 状态（`759f0c3`） | 说明 |
|---|---|---|
| 4.1 关停顺序（P0） | ✅ 已修复 | `444416d` 五阶段协议；残余 R1~R4 见 4.1 |
| 4.2 字形图集整图上传（P1） | ✅ 已修复 | T-1 于 2026-12-10 实施（`b851ac7`、`fbb4c14`） |
| 4.3 命令缓冲默认容量（P1） | 未改 | 代码未变 |
| 4.4-1 `m_quit` 普通 `bool` | ✅ 已修复 | `std::atomic<bool>`（`288783e`） |
| 4.4-2 同步往返溢出保护 | ✅ 已修复 | `checkSSBOSupport` 补齐（`288783e`）；`reflectSSBOBlock` 无调用方随遗留清理删除（`6435681`） |
| 4.4-3 多线程下格式查询恒真 | ✅ 已修复 | 命令到渲染线程真实查询 + 缓存（`f94ca94`） |
| 4.4-4 GLTF 线程 detached | ✅ 已修复 | 登记 + 阶段 2 joinPending（`a618c65`） |
| 4.4-5 `CommandBuffer` 析构不调 `clear()` | ✅ 已修复 | `~CommandBuffer { clear(); }`（`288783e`） |
| 4.4-6 SSBO 没有删除路径 | ✅ 已修复 | 设备接口补 `deleteUBO` / `deleteSSBO` 及对应命令；另补齐 Material、UniformBuffer 等 6 处"只建不删" |
| 4.4-7 线程命名 / 优先级 | 部分 | 命名已落（morrow-render/glyph/gltf/input，`0b4ee3f`）；QNX 分区优先级按车机需求另行配置 |
| 4.4-8 遗留代码 | 部分 | `DynamicFont::UploadBitmapToTexture` 已随字体重构删除；其余仍在 |
| 4.5 帧深度配置化 | ✅ 已修复 | `maxFramesAhead` 默认 1（`9d30a96`） |
| 5.3-4 关停无法审计 | ✅ 已修复 | 阶段 4 审计 + `~ResourceRegistry` 兜底报告 |
| 5.3-1~3 槽位复用 / 失效检测 / generation 宏 | 未改 | 维持"未立项、待目标板观察"（决策点 3） |
| 5.7 句柄的公共出口（Material 程序句柄 / FrameState RT 句柄） | ✅ 已修复 | `f008a60`/`d2b50de`/`2cad321`；M1 门禁含 Hw* 禁用词 |
| 7 状态缓存纹理单元不同步 | ✅ 已修复 | 直绑点缓存同步 + activeTextureUnit 追踪（`1fd35f5`） |
| 附带：无头验收只覆盖单线程 | ✅ 已修复 | DebugDemo `--multithread` + probes 入 CMake（`c8e5dd9`） |

问题分级：

| 级别 | 问题 | 证据 | 状态（`759f0c3`） |
|---|---|---|---|
| **P0** | 关停顺序：上下文先于渲染线程销毁；UI 树在设备之后才析构；残留对象在无上下文状态下直删 | 实测·初版 | ✅ `444416d` 五阶段协议（复核实测通过） |
| **P0** | **（新）字形工线程退出时 `thread_local` 析构崩溃，`~Engine` 停在阶段 2** | 实测·复核 | 未修；`dfb097a` / `8bdbc9f` 引入（4.1 R3） |
| **P0** | **（新）QNX 阶段 5 `terminate()` 解引用已置空的渲染线程服务** | 代码 | 未修、未上板验证（4.1 R2） |
| P1 | 字形图集每次 flush 整图上传 | 实测·初版 | ✅ T-1 已实施（复核实测 40MiB → 0.44~0.80MiB） |
| P1 | 命令缓冲默认 3×16MB 启动即清零 | 实测·初版 | 未改（S-3 已可配置，默认未下调） |
| P2 | `m_quit` 跨线程普通 `bool`、同步往返无溢出保护、多线程下格式查询恒真、detached 线程、线程无名字等 | 代码 | 部分（只补齐了 UBO / SSBO 等删除出口） |
| P2 | `ResourceRegistry` 槽位不回收、无失效检测、`MORROW_HANDLE_GENERATION_CHECK` 不可用 | 代码 | 部分（退出审计已具备，其余未改） |
| P2 | 帧深度固定 2 帧超前，交互期间附加输入延迟 | 代码 | 未改（R-7 第 3 条仍"待评估"） |
| P2 | （新）阶段 5 在主线程无当前上下文时处理末帧 fence | 实测·复核 | 未修（4.1 R1） |
| P2 | （新）句柄值经 Material / FrameState 进入公共面，与 `INTEGRATION.md` §3、`ARCHITECTURE.md` §8.1 的表述相悖 | 代码 | 未改，方案已定（5.7） |
| 附带 | GL 状态缓存的纹理单元缓存与直绑路径不同步，会采错纹理 | 实测·初版 | 未修 |
| 附带 | 无头验收只覆盖单线程模式 | 代码 | 部分 |

---

## 1. 评估范围与方法

- **读**：`ARCHITECTURE.md` 全部；`src/renderer/`（句柄、命令流、代理、GL 设备、回收池、资源域），
  `src/core/`（Engine、GlobalObject、MainThreadDispatcher），`src/platform/`（WGL / EGL 窗口与关停），
  `src/fonts/`、`src/gltf/`、`src/ui/helpers/Scene3DAsyncLoader`；全仓同步原语普查。
- **对照**：Filament `backend/`（`Handle.h`、`HandleAllocator`、`CommandStream`、`CircularBuffer`、
  `CommandBufferQueue`、`DriverBase`）与 `details/Engine.cpp` 关停协议；Godot `core/templates/rid*.h`
  与 `servers/rendering/rendering_device.cpp` 的延迟释放。
- **测（初版）**：不修改仓库，在临时目录以 `3ac99a8` 各构建一份 Debug（`-g`）与 RelWithDebInfo 库，链接独立探针
  （复现方法见附录 B）：关停时序、析构顺序、字形上传量、状态缓存轨迹用 gdb 取证；查表/交接/编码/分配成本用微基准。
- **复核**：通读 `444416d` 的完整 diff 及其后的提交，对初版每条结论逐项对照 `759f0c3` 源码；在仓库外临时目录按
  `759f0c3` 重新构建 Debug 与 RelWithDebInfo 库，重跑关停顺序（gdb 断点轨迹）与字形上传量（`FontStatistics`）；
  对新发现的崩溃用不依赖引擎的最小程序定位。
- **未覆盖**：editor 自身的线程（开发工具，不属引擎运行时）；QNX / Android 真机行为；GPU 侧耗时；
  渲染线程 GL 调用效率（路线图 R-2 已由 `84b8d9b` 实施，Q-3 已有条目）；第 3 节微基准与第 7 节状态缓存
  轨迹未在复核基线上重测。

---

## 2. 现状画像

### 2.1 线程清单

| 线程 | 创建点 | 职责 | 与主线程的同步 | 评价 |
|---|---|---|---|---|
| 主线程 | 应用 | 输入、更新、合批、**编码命令**；字形只做度量与装箱 | — | 单生产者 |
| 渲染线程 | `RenderDeviceProxyBase::run`（`RenderDeviceProxyBase.cpp:56-61`） | 执行命令、GL 调用、fence、present | 两个计数信号量（`RenderDeviceProxy.h:234-235`）+ 命令 FIFO | 形态与 Filament / Godot 同构 |
| worker → 主线程派发 | 任意线程 `post()` | 一次性任务 | 互斥锁 + deque，唤醒回调在锁外执行（`MainThreadDispatcher.cpp:21-40`） | 正确、简洁 |
| 字形工线程（`dfb097a` 新增） | `GlyphWorker`（`GlyphWorker.cpp:61-65`）；`EngineOptions::fontGlyphThreads` 缺省 2，0 = 不起线程 | 光栅化 + 距离变换，产出字形位图 | 互斥 + 条件变量的任务队列（`GlyphWorker.cpp:71-87`）；请求帧末一次性入队（`FontManager.cpp:195-218`），结果帧首一次性取走（`:151-184`）；完成后经唤醒回调 `requestRender` | 交接正确：工线程不触碰字体对象与设备，迟到结果按 `layoutEpoch` 丢弃（`DynamicFont.cpp:263-272`）。**但线程退出时 `thread_local` 析构在开发机工具链上崩溃**（4.1 R3） |
| QNX screen 事件线程 | `QNXInputProvider::startEventThread` | 阻塞采集触摸 | 互斥有界队列（256，溢出丢最旧）+ generation 唤醒 | 正确，低频路径 |
| 字体预读 | `FontManager::preloadDefaultFontAsync`（`FontManager.cpp:237-245`，`std::async`） | 读默认字体文件 | future，`initialize()` 时汇合（`:64-65`） | 正确；future 析构会等待，仅发生在关停 |
| GLTF 异步解析 | `GLTFLoader::loadAsync`（`GLTFLoader.cpp:31-37`，**detached**） | 解析模型为纯 CPU 数据 | 结果经 `MainThreadDispatcher` 回主线程，GPU 对象在主线程创建 | 交接正确；detached 见 4.4 |

### 2.2 跨线程数据流

| 数据 | 生产者 → 消费者 | 机制 | 典型体积 / 频率 |
|---|---|---|---|
| 绘制与状态命令 | 主 → 渲染 | `CommandBuffer` 平缓冲，`[8B 头 + 8B 填充 + 16B 对齐 payload]`（`CommandBuffer.h:51-65`） | 每条 32~64B，每帧数百至数千条 |
| VBO / UBO / SSBO 上传数据 | 主 → 渲染 | `shared_ptr` 随命令转移，fence 后回池（`RecyclePool.h`，互斥） | 实例数据每帧数十 KB |
| GPU 删除命令 | 前端对象析构 → 渲染 | 统一经 `GPUResourceDomain` 出口转发设备（`GPUResourceDomain.cpp:18-31`），多线程下编码为 `Cmd_DeleteXxx` | 每条数十字节；运行期随控件增删，关停阶段 2 一次性集中入队 |
| 像素上传 | 主 → 渲染 | `Texture` 路径用 `cpuPixelOwner` 转移所有权（零拷贝，`Texture.cpp:315-318`）；**字形页路径按脏矩形拷进池缓冲**（`FontPage.cpp:114-136`、`RenderDeviceProxy.cpp:504-509`） | 普通纹理整图可达数 MB（所有权转移，不拷贝）；字形页单条不超过一页（1024² R8 = 1MiB），实测见 4.2 |
| 字形位图 | 工 → 主 | 结果队列（互斥 + vector，`GlyphWorker.cpp:89-92`），帧首一次性取走 | 每字形数 KB |
| 句柄分配 | 主（原子自增）/ 渲染（commit、destroy、get） | `std::atomic<uint32_t>` + 按 id 索引的指针数组 | 每次创建资源 1 次 |
| 回收信号 | 渲染 → 主 | fence 完成后 `release` 回池，主线程 `acquire` | 每帧几次 |
| 同步往返 | 主 ⇄ 渲染 | `std::promise` + `submitCurrentBufferAndAdvance()` | 启动期能力探测、窗口重建前同步、关停协议阶段 3 |
| OES 用完回调 | 渲染 → 应用 | fence 后在渲染线程回调（`GpuTypes.h:94-98` 已声明须线程安全） | 每帧 |

### 2.3 句柄体系现状

```text
前端对象 ──持 4 字节 HwXXX──▶ ResourceRegistry（GLRenderDevice 成员，仅渲染线程读写表）
   createXxxSync(): 原子自增取 id（前端线程）
   Cmd_CreateXxx  : new GlXxx + commit（渲染线程）
   Cmd_UseXxx     : get(id) → 越界/空槽返回 nullptr，调用方静默跳过
   ~前端对象      : GPUResourceDomain::deleteXxx(handle)      ← 444416d 起设备层之外的唯一删除出口
                        设备存活：转发设备（单线程直通 / 多线程入队 Cmd_DeleteXxx）
                        设备已关停：计数丢弃，首次告警，总数在关停日志输出（droppedDeletes）
   Cmd_DeleteXxx  : delete GlXxx，槽位置空（不回收 id）；6 类资源（含 UBO / SSBO）均有删除命令
   关停审计       : 阶段 4 逐类型统计存活对象并打印句柄 id（ResourceRegistry.cpp:194-233）
```

---

## 3. 稳态热路径：实测无瓶颈

初版基线上的微基准（clang `-O2`，仅看量级；相关代码在复核基线上未变）：

| 项 | 实测 | 含义 |
|---|---|---|
| 句柄查表：`vector<Obj*>` 按 id 直取（现状） | **1.2~2.4 ns** | — |
| 句柄查表：内联槽位 + validator 校验（Godot RID 式） | **1.2~1.4 ns** | 与现状没有差别 |
| 线程交接往返（同款 mutex + condvar 信号量） | 中位数 **0.9~1.2 µs**，p99 2~6 µs | 每帧两次单向交接，占 16.7ms 预算的 0.02% 量级 |
| 命令编码：平凡 payload（`push<T>`） | **4~6 ns/条**，32B/条 | 每帧 1000 条约 5µs |
| 命令编码：带 `std::string` 参数名（`pushNT<T>`） | **40~50 ns/条**，64B/条 | 约为平凡命令的 10 倍，来自 placement-new、析构链登记与字符串拷贝 |
| 命令缓冲分配：3×16MB 构造即清零 | **12~16 ms** | 见 4.3 |

结论：

1. **句柄→对象映射不是成本项**。一次 GL 调用在微秒级，查表在纳秒级，差三个数量级；换映射方式
   不会有可测收益。第 5 节的建议全部针对正确性与内存有界性，不是为了性能。
2. **信号量背压不是成本项**。QNX / ARM 的唤醒延迟会高于桌面，但相对帧预算仍可忽略。
3. **命令编码不是成本项**，带字符串的 uniform 命令是其中最贵的一类。路线图 R-2（uniform location
   缓存）已由 `84b8d9b` 实施，省的是渲染线程上每次 draw 的驱动侧字符串查询；主线程的编码成本没变
   ——命令 payload 仍带 `std::string` 参数名（`RenderDeviceProxy.cpp:176-188`）。要让这类命令回到
   平凡命令量级，得把参数名换成整数 id，目前未做；按下表的数据，每帧 1000 条这类命令只差约 40µs。

---

## 4. 多线程交互的问题（按严重度）

### 4.1 P0：关停顺序 —— `444416d` 已重构，残余四项

**修复前的事实（初版基线 `3ac99a8`，【实测·初版】）**，留作对照：

```text
① Engine::render() 末尾 Platform::terminate()        ← GL 上下文在渲染线程仍执行最后一帧时被销毁（S1）
② ~Engine：m_platform.reset()                          ← 只减一次引用，平台与 UI 树实际在设备之后才析构（S2）
③ GlobalObject::destroy()：join → tryRecycleAll → ~ResourceRegistry
                                                      ← 无删除命令入队，残留对象在无上下文状态下被主线程直删（S3）
```

**修复后的协议（`444416d`，【代码】`Engine.cpp:146-204`）**：

| 阶段 | 动作 | 位置 |
|---|---|---|
| 1 | 停任务队列，主线程不再产生新的渲染命令 | `Engine.cpp:152-153` |
| 2 | 释放引擎持有的资源所有者，删除命令经资源域出口在设备存活时入队：窗口门面 → 调试覆盖层 → 帧上下文 → `platform->releaseGpuResources()`（窗口 BatchManager / Scene2D、PresentStage 的 RT / VBO）→ 批次池 → 静态图集纹理 → 模糊链 / 字体 / 纹理管理器（含内建白纹理） | `Engine.cpp:161-171`、`PlatformWindow.cpp:67-78`、`GlobalObject.cpp:14-27` |
| 3 | `syncRenderThread()`，在途删除命令全部执行完 | `Engine.cpp:174-179` |
| 4 | 关停审计：注册表逐类型统计存活对象，违规者打印，`MORROW_RESOURCE_AUDIT_ASSERT` 构建下断言 | `Engine.cpp:183-192`、`ResourceRegistry.cpp:194-233` |
| 5 | 销毁设备 → `platform->terminate()` 拆原生窗口与上下文 → `GPUResourceDomain::close()`，此后删除一律计数丢弃 | `Engine.cpp:196-203` |

与初版建议不同的两点：平台关停拆成了"释放 GPU 资源所有者"（阶段 2）与"拆原生窗口 / 上下文"（阶段 5）两步，
`Engine::render()` 末尾不再调用 `terminate()`（`Engine.cpp:440-442`）；`GLRenderDevice` 对 Platform 的强引用
（`GLRenderDevice.h:224`）**没有降级**，改为由 `releaseGpuOwners()` 显式断开 UI 树的父子引用环
（`Widget::detachChildrenRecursive`，`Widget.cpp:111-122`）并释放资源所有者。`444416d` 同时把设备接口补上
`deleteUBO` / `deleteSSBO`，并把只创建、从不删除的出口补齐（见 4.4-6）。

**【实测·复核】** 多线程模式，场景为 10 个 MRImage + 1 个 MRLabel 跑 30 帧，gdb 断点事件（`ctx` 为调用线程的当前 GL 上下文）：

```text
[渲染线程 tid=30, ctx=0x20000] present × 28，每帧一次 deleteFence
main tid=1: ~Engine enter（ctx=nil）
[渲染线程] present + deleteFence                            ← 第 29 帧，主线程此时已在 ~Engine 内
main:      syncRenderThread（阶段 3）
[渲染线程] present + deleteFence                            ← 第 30 帧（最后一帧）
[渲染线程] delete vbo ×2 / ssbo ×1 / gpuProgram ×2 / texture2D ×2；deleteFence   ← 阶段 2 入队的删除命令
main:      stopRenderThread → 渲染线程已 join
main tid=1: tryRecycleAll（ctx=nil）→ deleteFence（ctx=nil）      ← 残余 R1
main tid=1: ~ResourceRegistry（ctx=nil；审计为 0，无可删对象）
main tid=1: WGLWindow::terminate                                  ← join 之后才销毁窗口
进程正常退出（退出码 0）；日志 stage2 platformCount=2 → stage5 device down platformCount=1，droppedDeletes=0
```

三个原始事实的状态：

- **S1 已消除**：最后一次 `present` 在渲染线程完成，`terminate()` 在 join 之后。
- **S2 按另一条路径解决**：平台对象本体仍活到设备拆除之后（`platformCount` 2 → 1），但它的 GPU 资源所有者
  已在阶段 2 释放，UI 树析构触发的删除命令在阶段 3 执行。
- **S3 已消除**：7 条删除命令全部在渲染线程、上下文存活时执行；阶段 4 审计无存活对象；`~ResourceRegistry`
  不再承担实际删除。

**残余**

**R1（P2）阶段 5 仍在主线程无当前上下文时处理末帧 fence。**【代码】`~RenderDeviceProxy` 在 join 之后调用
`tryRecycleAll()`（`RenderDeviceProxy.cpp:344-348`、`:1001-1021`），对仍在待回收队列里、fence 尚未完成的末帧
`glClientWaitSync`（`UINT64_MAX`）与 `glDeleteSync`。【实测·复核】即上面轨迹中的 `tryRecycleAll（ctx=nil）`，
本次为 1 帧。单线程模式没有这个问题（主线程持有上下文）。现在能正常退出，依赖驱动容忍无上下文调用、
且上下文随后即被销毁——与初版 S3 依赖的是同一种运气。建议：join 之前让渲染线程把待回收帧排空
（例如退出前经命令流在渲染线程执行一次 `tryRecycleAll`），主线程析构里只做非 GL 的释放。

**R2（P0，仅 QNX，待验证）阶段 5 的 `terminate()` 会解引用已置空的渲染线程服务。**【代码】`EGLWindow::terminate()`
第一行是 `RENDERINGTHREAD->makeCurrent(nullptr)`（`EGLWindow.cpp:213`），而 `RENDERINGTHREAD` 宏展开为
`GlobalObject::getInstance().getRenderingThread()->getDevice()`（`GlobalObject.h:10`）；阶段 5 先执行
`GlobalObject::destroy()` 把 `m_renderingThread` 置空（`GlobalObject.cpp:34`），随后 `m_platform->terminate()`
→ `QNXPlatform::terminate()`（`QNXPlatform.cpp:166-171`）→ `EGLWindow::terminate()`，此时是空指针解引用。
`~EGLWindow` 同样调用 `terminate()`（`EGLWindow.cpp:36-39`）。多线程模式下上下文原本 current 在已退出的
渲染线程上，`eglDestroySurface` 之前也没有了 `makeCurrent(nullptr)` 这一步。生命周期提案 §9.4 记载 `444416d`
的 QNX 交叉编译未完成，这条路径没有在目标板上跑过。建议：在 `GlobalObject::destroy()` **之前**经设备下发
`makeCurrent(nullptr)` 并 sync（与 `EGLWindow::recreate()` 的前两步一致，`EGLWindow.cpp:55-56`），或让
`EGLWindow::terminate()` 在设备已拆除时跳过该调用；上板时应优先验证这条。

**R3（P0，开发机）字形工线程退出时 `thread_local` 析构崩溃，`~Engine` 停在阶段 2。**【实测·复核】
默认配置（`fontGlyphThreads = 2`）下，只要画面出现过新文字，引擎析构就停在阶段 2：日志止于
`ENGINE_DTOR: begin`，进程以堆损坏（`c0000374`）终止，退出码 127 / 139，阶段 3~5 不执行。复现 13/13
（HEAD 探针的 Debug 与 RelWithDebInfo 构建、多线程与单线程、两个场景，共 12 次；`build/DebugDemo.exe
--frames 30` 一次）；`fontGlyphThreads = 0` 时 17/17 正常退出。调用链：

```text
main:    Engine::~Engine（Engine.cpp:170）→ GlobalObject::destroyResources（GlobalObject.cpp:22）
         → FontManager::shutdown（FontManager.cpp:222）→ GlyphWorker::Shutdown → std::thread::join
工线程:  线程退出 → libstdc++ 登记 thread_local 析构（atexit_thread.cc:98）
         → FontUtils::EdtWorkspace::~EdtWorkspace（FontUtils.h:35）→ free(0xfeeefeeefeeefeee)
         → RtlFreeHeap 报堆损坏
```

工线程里有两个带析构的函数级 `static thread_local`：`t_fonts`（`GlyphWorker.cpp:123`，`dfb097a`）与 `t_ws`
（`FontUtils.cpp:345`，`8bdbc9f`）。**与引擎无关的最小程序可以复现**：同一条 `std::thread` 里使用两个
`static thread_local std::vector`，`join()` 即崩（4/4，调用栈特征一致；换成单线程或只跑一次的两个变体
同样崩溃）；只有一个时不崩（5 种变体全部正常，线程数、迭代次数、是否包进 struct 都不影响）。也就是说，问题出在本机工具链（CLion 自带 MinGW GCC 13.1，
posix 线程模型）对"同一线程内多个带析构的 `thread_local`"的退出处理上，析构执行时对象存储已经失效
（后一句是根据 `0xFEEEFEEE` 堆释放填充值做的推断，libstdc++ / winpthreads 内部的次序未追查）。
QNX（qcc，原生 TLS）与其他工具链未验证。建议：不依赖工具链对 `thread_local` 析构的支持——把 `t_fonts` 与
工作区改成 `WorkerLoop` 的栈上对象（函数返回即析构，早于线程退出），`encodeGlyphSdf` 增加接收
`EdtWorkspace&` 的入口（`encodeSdfFromCoverageFast` 本来就带这个参数）；修复后把"默认配置、带文字、
多线程、五阶段走完、退出码 0"固化为验收用例。

**R4（P3）阶段 3 同步失败时阶段 4 审计读注册表没有保护。**【代码】`syncRenderThread()` 在命令缓冲溢出时
打印错误后直接返回（`RenderDeviceProxy.cpp:580-585`），而 `auditLiveGpuResources()` 的前置条件是"已 sync、
渲染线程空闲"（`:591-595`）。只在溢出这一异常路径出现，属一致性缺口；与 4.4-2 一并处理。

**验收缺口**：【代码】`DebugDemo.cpp:76`、`BackblurDemo.cpp:260`、`MultiScreenDemo.cpp:37`、`TextDemo.cpp:47`
仍把 `multithread` 写死为 `false`。`444416d` 新增的两个探针（`probes/recreate_probe.cpp`、
`probes/static_ort_probe.cpp`）未设置该项（缺省 `true`，`Engine.h:30`），多线程关停协议因此有了自动化覆盖；
但它们不在 CMake 目标里（需手工编译链接），且不带文字，恰好避开了 R3。

### 4.2 字形图集整图上传（路线图 T-1）—— 已实施

**修复前**（【实测·初版】）：`FontTexture::FlushToGPU` 上传整张图集，每个引入新字形的 Label 排版都触发一次。
20 个文案互不重复的 Label：

| 项 | 修复前 |
|---|---|
| 新生成字形 | 68 个，分布在 9 个 Label |
| 首次部署 `updateTexture2D` | 1 次，1024×1024 RGBA = 4MiB |
| 后续 `updateSubTexture2D` | 9 次，每次 1024×1024 = 4MiB |
| **上传总量** | **40MiB**，而实际新增字形数据约 1MiB |
| 多线程模式的额外成本 | 主线程再 memcpy 40MiB 进池缓冲，单线程模式没有这笔 |

**现状**（`b851ac7` + `fbb4c14`，2026-12-10，【代码】）：整图路径已删除。图集改为固定 1024² 单通道 R8 分页；
页纹理首次被绑定时以空数据分配（`bytes = 0`，代理侧不拷贝像素，`FontPage.cpp:96-108`）；有新字形时每页每帧
至多一次脏矩形子区域上传（`FontPage.cpp:109-136`），暂存缓冲按脏矩形整块拷出。多线程下代理再拷一次进池缓冲
（`RenderDeviceProxy.cpp:504-509`），体积等于脏矩形字节数。

**【实测·复核】** 同类场景：20 个文案互不重复的 Label，137 个字形请求 / 136 个就绪，跑 30 帧，RelWithDebInfo：

| 模式 | 主线程生成调用 | 子区域上传次数 | **上传总量** |
|---|---|---|---|
| 同步生成（`fontGlyphThreads = 0`），单 / 多线程 | 136 | 1 | **0.44 MiB**（464,406 B） |
| 异步生成（缺省），多线程 | 0 | 8 / 12 | **0.72 / 0.80 MiB** |
| 异步生成（缺省），单线程 | 0 | 7 | **0.69 MiB**（两次） |

修复前约 620KB/字形，修复后约 3.4~6.0KB/字形。同步模式所有字形在同一帧就绪，一次上传 0.44MiB 是本帧全部
新字形单元包围盒的并集；异步模式字形分几批到达，上传次数等于"有新字形的帧数 × 页数"，单次更小、总量略多。
单条上传命令的体积上限是一页 1MiB，
跨线程传输的单条像素数据里最大的回到了普通纹理整图（MB 级，经所有权转移、不拷贝）。T-1 关闭。

### 4.3 P1：命令缓冲默认容量与分配方式（S-3 的实测增量，未改）

【代码】`commandBufferCapacity` 已可配置，但默认仍是每槽 16MB、3 槽共 48MB（`CommandBuffer.h:46`），
构造期 `std::vector<uint8_t>(capacity)` 值初始化（`CommandBuffer.h:70-73`）。【实测·初版】3×16MB
构造即清零 **12~16 ms**，常驻 48MB；`VirtualAlloc` 只保留提交不触碰页面的等价物是 0.01 ms。

- 容量估算：每条命令 32~64B，1000 批、每批十余条命令的帧约 1MB；像素数据不在命令流里
  （`TextureData` 只带描述与所有权）。16MB 是实际用量的一个数量级以上。
- Filament 的做法可直接对照：默认每帧最小 1MB、共 3MB（`filament/include/filament/Engine.h:90-96`），
  缓冲用 `mmap` / `VirtualAlloc` 申请且**不预先触碰页面**（`CircularBuffer.cpp:69-119`），Debug 构建打印
  高水位（`details/Engine.cpp:651-656`）。
- 建议：① 默认容量下调到 1~2MB（溢出诊断已有）；② 分配改为不清零（`new uint8_t[]` 默认初始化或
  `VirtualAlloc`/`mmap`），页面在首次编码时按需落地；③ 增加高水位统计（不变量 13 要求固定容量缓冲
  提供峰值诊断，目前只有溢出计数）。

### 4.4 P2：一致性与健壮性缺口

| # | 问题 | 位置 | 说明与建议 | 状态（`759f0c3`） |
|---|---|---|---|---|
| 1 | `m_quit` 是跨线程读写的普通 `bool` | 声明 `RenderDeviceProxyBase.h:53`；写 `RenderDeviceProxyBase.cpp:26`；读经 `isQuit()`（`RenderDeviceProxyBase.h:83`）于 `RenderDeviceProxy.cpp:1060,1063` | 形式上是数据竞争（UB），x86/ARM 上实际无害。改 `std::atomic<bool>`，一行 | 未改 |
| 2 | 同步往返没有溢出保护 | `RenderDeviceProxy.cpp:565-573`（`checkSSBOSupport`）、`:597-607`（`reflectSSBOBlock`） | 命令被丢弃时 promise 永不兑现，`result.get()` 永久阻塞。`syncRenderThread` 已有丢弃检测（`:580-585`），其余两处照做。实际风险低：`checkSSBOSupport` 只在缓冲为空的启动期调用 | 未改 |
| 3 | 多线程下纹理格式查询恒返回 `true` | `RenderDeviceProxy.cpp:468-472` | Basis / KTX2 据此选择压缩格式（`src/loader/BasisTextureLoader.cpp:89`、`src/loader/Ktx2TextureLoader.cpp:130`）。单线程会真实查询并可能回退到非压缩格式，两种模式结果可以不同（与不变量 14 相悖）。建议启动时在渲染线程查一次并缓存 | 未改 |
| 4 | GLTF 异步解析线程是 detached | `GLTFLoader.cpp:31-37` | 进程退出时线程可能仍在解析并访问已析构的静态对象。改可 join 的线程或小型加载线程池 | 未改 |
| 5 | `CommandBuffer` 析构不调用 `clear()` | `CommandBuffer.h`（类无析构函数） | 已提交未 `clear()` 的槽里，非平凡 payload 的析构函数不会执行（关停时少量泄漏，仅影响泄漏检测）。加 `~CommandBuffer() { clear(); }` | 未改 |
| 6 | SSBO 没有删除路径 | 原 `ShaderStorageBuffer.cpp:15`（只创建） | — | ✅ `444416d`：设备接口补 `deleteUBO` / `deleteSSBO`（含 `Cmd_DeleteUBO` / `Cmd_DeleteSSBO`，`RenderDeviceProxy.cpp:1226-1235`），`~ShaderStorageBuffer` / `~UniformBuffer` / `~Material`（program ×2 + Scene3D UBO）/ `MeshRenderer3D` 的 `drawUbo` / `SceneDisplayQuad` 的 VBO / `MR3DSceneView` 的 `frameUBO` 均经资源域出口删除 |
| 7 | 线程没有名字与优先级 | 全仓无 `pthread_setname_np` / `SetThreadDescription` | 车机上用 `slay`/`hogs`/tracing 定位时无法区分；QNX 自适应分区需要按线程设优先级。Filament 也给服务线程命名（`backend/src/Driver.cpp:67`） | 未改 |
| 8 | 无调用方的遗留代码 | `src/renderer/resource/RingBuffer.*`、`src/core/Thread.*`、`reflectSSBOBlock` 的命令与接口、`RenderDeviceProxyBase` 的 `m_waitSem[3]` / `waitForPresent` / `signalPresent` / `isCreateResInBlockMode`（对应的 `m_returnResImmediately` 恒为 `false`） | RingBuffer 自带互斥锁与原子量，容易被误认为在用。建议删除，减少"看起来有多条同步路径"的误读。`DynamicFont::UploadBitmapToTexture` 已随字体重构删除；`FontUtils::edt1d` / `edt2d` 已无任何调用方（`edt1d` 只被 `edt2d` 调用） | 部分 |

### 4.5 P2：帧深度与输入延迟（R-7 第 3 条的补充，未改）

【代码】`m_freeSlotsSem` 预置 `kRingSize - 1 = 2`（`RenderDeviceProxy.cpp:338-341`），主线程可以领先
渲染线程 2 帧。在不限帧（`targetFPS = 0`，缺省）且 present 受垂直同步约束时，主线程远快于渲染线程，
稳态下环总是满的：手指位置进入命令流后要等前面两帧画完才上屏，**持续交互（拖动列表、跟手动画）
期间额外 2 帧延迟**，60Hz 下约 33ms。按需渲染门控不能消除它——动画本身就是持续的渲染请求。

- 环深 3 对**吞吐**没有贡献（渲染线程受垂直同步限制，主线程再快也不会更快），贡献的只是主/渲染线程
  帧耗时抖动时的平滑。
- **零成本做法**：环深不动，只把 `m_freeSlotsSem` 的预置数做成配置（1 = 领先 1 帧，2 = 现状）。
  `submitCurrentBufferAndAdvance()` 先拿到空槽再 `clear()` 下一槽（`RenderDeviceProxy.cpp:946-953`），
  预置 1 时写槽始终是渲染线程正在执行的槽的后一槽，时序仍然安全。
- 建议默认 1，把 2 留给"帧耗时极不均匀"的场景；落地前在目标板上量一次拖动跟手性，这属于交互取舍，
  本文只给出机制与成本。

### 4.6 评估过但不建议做的

| 方向 | 不做的原因 |
|---|---|
| 主线程直接写 SSBO 持久映射环，省掉一次 staging memcpy | 省的是每帧数十 KB 的一次 memcpy（微秒级），代价是把"段安全可写"的 fence 等待从渲染线程搬到主线程，引入新的跨线程同步点。等 profiling 指向它再说 |
| 多生产者编码、无锁回收池、换 condvar 以外的信号量实现 | 第 3 节实测这些环节合计不到帧预算的 0.1% |
| 换句柄映射方式（地址编码 arena 等） | 见第 5 节 |
| 降 `GLRenderDevice` 对 Platform 的强引用（初版 4.1 建议 2 的前提） | `444416d` 用显式的 `releaseGpuResources()` / `releaseGpuOwners()` 达到了同一目的，不需要动设备层的持有关系 |

---

## 5. 句柄 → 资源映射评估

### 5.1 三家对照

| | MorrowUI（现状） | Godot RID | Filament Handle |
|---|---|---|---|
| 句柄 | 32 位单调递增 id | 64 位：低 32 位槽位索引 + 高 32 位 validator | 32 位：低 27 位 arena 槽位偏移，bits 27~30 为 age，bit 31 为堆溢出标志 |
| 对象存储 | 各自 `new`，表里存指针 | 内联在 64KB 分块数组 | 内联在 3 个尺寸桶的空闲链池（GL：32/96/184B） |
| 查表 | 数组下标直取 | 槽位数组直取 + validator 比较 | `base + index * align`，即"句柄即地址" |
| 槽位复用 | **无** | LIFO 空闲链表 | 空闲链表 + age |
| 失效检测 | 无（空槽返回空指针，静默跳过） | validator 不符返回空指针 | `handle_cast` 断言 use-after-free / double-free |
| 分配线程与同步 | 前端线程，原子自增，**无锁** | 服务器线程，可选互斥 | 前端线程（`createXxxS`），**arena 带互斥锁** |
| 启动占用 | 空表起步，按需增长 | 按需分配块 | 预留 4MB arena（`OpenGLDriver.h:73-75`，不预先触碰页面） |
| 退出审计 | **已具备**：关停协议阶段 4 逐类型打印，`~ResourceRegistry` 兜底报告 | **析构时报告泄漏数** | 清理泄漏资源并打印；溢出表非空时报告 |
| 与前端的关系 | 引擎实现类直接持句柄（Texture 为 protected 成员；Material 的 getShader / apply 把 HwGPUProgram 作为公共 API 值，收敛方案见 5.7），删除经资源域出口 | RID 是公开 API：server 调用直接传 RID，前端对象也持 RID | 公共 API 只见对象；Handle 存在前端实现对象成员里，仅在后端解引用 |

三点观察：

1. **MorrowUI 的整体形态更接近 Godot**（前端持句柄、后端一张表、命令队列），而不是 Filament
   （前端对象 + 后端句柄两层）。对一个 GL 单后端的轻量引擎，这层已经足够薄。注意比较的层面是
   **引擎内部形态**，不是"应用能否拿到句柄"：句柄在 MorrowUI 与 Filament 都基本不出公共 API
   （Texture 的句柄是 protected 成员，仅引擎内子类可用），把整数 id 公开成 API 的只有 Godot 的
   RID。MorrowUI 的例外有两处：`Material::getShader()` / `getBatchShader()` / `apply()` 把
   `HwGPUProgram` 作为公共返回值 / 参数（`Material.h:99-128`）；`FrameState::screenRenderTarget`
   是 struct 公开成员，经 `Engine::getFrameState()` 可见（`FrameState.h:63`）。这两处与既有契约相悖，
   收敛方案见 5.7。
2. **两阶段创建与 Filament 同构**：Filament 也是在前端线程 `createXxxS()` 取句柄、把真正的创建排到
   驱动线程（`CommandStream.h:230-239` 的 `DECL_DRIVER_API_RETURN`、`OpenGLDriver.cpp:668-804`）。
   MorrowUI 的 `createXxxSync` + `Cmd_CreateXxx` 是同一个结构，而且前端侧用原子量替代了互斥锁。
3. **Filament 的复杂度服务于 MorrowUI 没有的需求**：多后端（Vulkan/Metal 对象更大）、调试 tag、
   arena 溢出到堆的慢路径。MorrowUI 的 GL 对象只是 GLuint 名字的轻量包装，桌面构建下
   `GlVBO` / `GlUBO` 24 字节、`GlSSBO` 最大 72 字节（QNX 上 `GlTexture2D` 另带 EGLImage 映射表，
   约 80 字节），见 `GlResourceObjects.h`。`GlProgram` 原为 4 字节，`84b8d9b` 加上 uniform / attrib
   location 缓存后带两张哈希表，按 libstdc++ 布局推算约 120 字节（与 Filament 最大的 184B 桶同量级）；
   注册表存的是指针，槽位成本不变。

### 5.2 性能：够用

见第 3 节实测：现状查表与 Godot RID 式查表都在 1~2 ns，差异在噪声内。对象内联带来的局部性收益
在本基准里也没有体现。**映射方式不是优化点。**

### 5.3 真正的缺口

仍存在的三项：

| # | 缺口 | 位置 | 后果 |
|---|---|---|---|
| 1 | 槽位只增不减 | `allocate*` 恒 `fetch_add`（`ResourceRegistry.cpp:46-68`），`destroy*` 只置空（`:108-142`） | 每销毁一个资源永久留下 8 字节空槽。按控件增删驱动的长时运行 HMI（列表虚拟化、换页）内存只增不减；量级小，但对需要连续运行数周的车机属于应当消除的增长项 |
| 2 | 失效句柄无诊断 | `get*` 越界或空槽返回 `nullptr`（`ResourceRegistry.cpp:148-176`），调用方静默 `return` | "用了已删除的句柄"表现为元素凭空消失，无任何日志 |
| 3 | `MORROW_HANDLE_GENERATION_CHECK` 不可用 | `ResourceHandle.h:18-28,34` | 宏打开后句柄变成 8 字节且带填充，`operator==` 与 `Hash` 只比较 `id`，注册表也不校验；而该宏位于公共头，各编译单元取值不一致即 ABI 错位。句柄重构文档"后续打开即可"的结论不成立 |

已解决的一项：**关停无法审计**。`444416d` 给 `ResourceRegistry` 加了逐类型存活计数与打印
（`logLiveResources`，`ResourceRegistry.cpp:194-233`），关停协议阶段 4 调用它（`GLRenderDevice.h:168-170`、
`RenderDeviceProxy.cpp:591-595`），`~ResourceRegistry` 在兜底回收之前再报告一次（`ResourceRegistry.cpp:25-40`）。
【实测·复核】正常关停时阶段 4 无存活对象；生命周期提案 §9.3 记录了探针注入泄漏时的报告输出。

这些缺口之间的关联不变：**只要引入槽位复用，generation 校验就从可选变为必需**；而只要做 generation，
第 3 项的伪预留就必须一并修掉。

### 5.4 建议：借 Godot RID，做最小改造（退出审计已落地，其余待定）

目标：槽位有界、失效可测、关停可审计；句柄仍是 4 字节，公共 ABI 不变，调用方不动。
**建议先做 5.7（收敛句柄的公共出口），再做本节**：句柄值目前有两处公共出口（Material 的程序句柄、
FrameState 的 RT 句柄）；若先引入 generation 打包，`Material::getShader()` 的返回值会从"单调 id"变成
"generation + 槽位"的打包值，等于在公共面上留了一个语义会变的返回值。
其中**关停可审计已随 `444416d` 落地**（实现取自注册表逐类型计数，而非资源域登记 / 注销；审计断言开关
`MORROW_ENABLE_RESOURCE_AUDIT_ASSERT` 已就绪，按生命周期提案 §9.4 尚未接入正式测试构建）。以下是剩余部分：

```cpp
// ResourceHandle.h（公共头）：仍是 4 字节；id == 0 为空句柄
// id != 0：[31:20] generation（1..4095） | [19:0] 槽位索引（1..1048575）
// 现有 operator== / operator!= / Hash 都按整个 id 比较，容器与缓存无需改动。

// ResourceRegistry：前端线程只碰 m_highWater 与 m_recycled，从不读写 m_slots
template <typename T>
struct Slot { T* obj = nullptr; uint32_t generation = 1; };
std::vector<Slot<T>> m_slots;        // commit / destroy / get：仅渲染线程
std::atomic<uint32_t> m_highWater;   // 全新槽位的高水位：前端线程
std::vector<uint32_t> m_recycled;    // 可直接使用的完整句柄值：渲染线程入队、前端线程出队，互斥保护
```

**线程分工与保序论证**：

1. **分配在前端**：先从回收队列取现成的句柄，取不到则 `index = ++m_highWater`、`generation = 1`。
2. **释放在渲染线程**：执行 `Cmd_Delete` 时 `delete obj`、`generation++`，并把新的
   `(index, generation)` 打包进回收队列。
3. **FIFO 安全**：索引只有在渲染线程执行完删除命令后才回到前端；此前引用旧对象的所有命令都排在该
   删除命令之前并已执行完。前端之后拿到的 `(index, generation+1)` 只会出现在更晚的命令里，不会与在途
   命令冲突。
4. **关键约束**：不能在前端用"自由列表"直接回收。前端发出删除后立刻再分配会复用同一索引，而旧对象
   的删除命令还在队列里——渲染线程会先建新对象、再把它删掉。句柄重构文档 §3.2 提到的
   `LockFreeFreeList` 选项需要按此修正。
5. **同步**：回收队列用互斥锁保护的 `std::vector` 即可。资源创建与销毁不在逐帧热路径上，不值得上无锁结构。

**generation 校验防的是什么**：不是命令流乱序（FIFO 已保证），而是前端自身的 bug（包装类析构后仍被
使用）。`get*` 发现索引有效但 generation 不符时返回空指针并输出日志（调试构建断言），`destroy*` 对
重复删除同样处理。

**与既定决策的关系（复核新增）**：生命周期提案在"禁止同进程重建 + 句柄 ID 单调不复用"的前提下，评审确认
方案 B（含 generation 校验）维持不实施。这与本节不冲突，但说明剩下的改造**没有必须做的故障模式**：
generation 在这里防的是前端自身 bug，槽位复用换来的是表长有界。是否值得做，取决于长时运行 HMI 的实际
资源增删量——建议先在目标板上观察 `m_next*Id` 的增长速度，再决定立项。

**跨引擎残留**：已无此场景。`444416d` 起同进程重建被明确禁止，全局服务已 `destroy()` 时 `Engine` 构造直接
抛 `std::runtime_error`（`Engine.cpp:36-42`；验收用例为 `probes/recreate_probe.cpp`）。generation 不需要
编入引擎纪元。若将来改为支持重建，须连同跨引擎句柄检测一起重新评估。

改动量：`ResourceHandle.h`、`ResourceRegistry.h/.cpp` 三个文件，约 150 行，无公共 API 变更。
与既有文档的关系：相当于把生命周期文档方案 B 中"generation 校验"的部分单独拆出来；方案 B 的
"设备统一所有权"仍然不必做（兜底回收已随句柄重构成立）。

### 5.5 不建议照搬的 Filament 做法

| 做法 | 不借的原因 |
|---|---|
| 句柄即地址的 arena 分配器 | 为"省一次查表"引入 3 个尺寸桶、arena 溢出慢路径与一把互斥锁；而查表实测只有 1~2 ns |
| arena 带互斥锁 | MorrowUI 前端分配用原子自增，更符合"高频路径避免全局锁"（不变量 10） |
| 预留 arena | MorrowUI 的表空表起步，启动更轻 |
| 命令头存函数指针 | 现有对比文档已评估：当前命令规模下 `switch` 足够 |
| 前端对象 / 后端句柄两层 | MorrowUI 包装类直接持句柄，少一层间接 |

值得借的只有**思想**：失效检测、退出审计（已借）、按需触碰页面的缓冲（4.3）。

### 5.6 对多平台目标的影响

句柄、注册表、命令流、回收池全部是纯 C++ / STL，没有平台相关代码，Android（EGL ES，与 QNX 路径同型）
不需要为它们做任何改动。Android 真正带来的是平台层要求：surface 销毁/重建事件从 UI 线程到达时，
必须先同步渲染线程——`Window::recreate()` + `syncRenderThread()`（`EGLWindow.cpp:48-64`）已经是这个
形态；以及 `wakeEventLoop()` 需要有实际实现（QNX 已有，基础类是空操作，`Platform.cpp:56-57`）。
原生窗口的释放不能早于在途帧，这一点五阶段协议已经保证（阶段 5 在设备拆除之后才拆原生窗口）；
但 EGL 系平台实现时须一并处理 4.1 R2（`terminate()` 不得再经设备取上下文）。

### 5.7 句柄的公共出口：结论与收敛方案（复核新增，决策已定）

**结论**：两处都能收敛，调用方全部在引擎内（`samples/`、`editor/` 无一使用），应用侧零迁移。
而且这两处本来就和项目自己的表述相悖，属于该补的契约缺口：

| 出口 | 相悖的既有表述 |
|---|---|
| `Material::getShader()` / `getBatchShader()` 返回 `HwGPUProgram`，`apply()` / `applyBatch()` / `bindScene3DMaterialUBO()` 以它为参数（`Material.h:99-128`） | `INTEGRATION.md` §3："用户接触不到 GLSL 源码、**program 句柄**、uniform 位置与任何 GL 类型"；`ARCHITECTURE.md` §8.1："公共资源对象不暴露句柄语义" |
| `FrameState::screenRenderTarget`（`HwRenderTarget` 公开成员，`FrameState.h:60-63`） | 封装提案 §6.5："RenderTarget 绑定全部随 `renderer/device/` 隐藏"；同一提案把 `FrameState.h` 定为"只读视图"（§5.1），该字段却由引擎每帧改写 |

它们能留到现在，是因为封装提案 §6.2 写的是"公共头只允许出现自研枚举与 `Hw*` 句柄"，§5.4.2 的保留
清单和泄漏基线的"已知非问题"也都列了 `ResourceHandle.h`。那条许可是针对"不含 GL 类型"说的，
"句柄值不进应用"这一层当时没有收紧，收敛时需要一并修订（见本节末）。

**盘点**【代码】

| 出口 | 引擎内使用 | 应用侧使用 |
|---|---|---|
| `getShader()` | 7 处：`BatchManager.cpp:299,301`、`PresentStage.cpp:180`、`MeshRenderer3D.cpp:157`、`BackdropBlurManager.cpp:712,796`、`SceneDisplayQuad.cpp:85`；用途都是把句柄转交给另一个引擎内部接口（`updateVBO`、`VertexArray::updateFromMeshes`、`UniformBuffer::bind`） | 无 |
| `getBatchShader()` | 2 处：`BatchManager.cpp:271,273` | 无 |
| `apply(shader)` / `applyBatch(shader)` | 7 处调用全部不带实参 | 无 |
| `bindScene3DMaterialUBO(shader)` | 1 处带实参（`MeshRenderer3D.cpp:163`），传的是同一材质自己的 `getShader()`，与默认值等价 | 无 |
| `FrameState::screenRenderTarget` | 写：`PresentStage.cpp:55,61`、`Engine.cpp:497`（每帧复位）；读：`BackdropBlurManager.cpp:535-536`；拷贝：`FrameState.cpp:36` | 无 |

**方案 1：Material —— 纯搬家，零行为变化**

- 两个句柄成员 `m_shader` / `m_batchShader` 挪进已有的 pimpl `Material::GpuState`（`Material.cpp:25-30`，
  注释本来就叫它"对公共头不可见的内部 GPU 状态"）；
- 删除公共的 `getShader()` / `getBatchShader()`；`apply` / `applyBatch` / `bindScene3DMaterialUBO`
  去掉句柄参数，保留无参形式，现有调用写法不变；
- 新增引擎内部头（如 `src/renderer/resource/MaterialInternal.h`）提供
  `material_internal::shader(material)` / `batchShader(material)`，做法与 `fonts_internal::getFont`
  （`FontManager.h:19-21`，friend 声明在 `:80`）同型。区别是 `Material.h` 是公共头，friend 只能声明成
  struct（`friend struct MaterialInternal;`）——friend 一个带句柄返回值的函数会把句柄类型重新带进公共头；
- `Material.h` 去掉 `#include "morrow/ResourceHandle.h"`。

改动约 60 行：`Material.h/.cpp`、1 个内部头、5 个 .cpp 里 9 处调用改写。

**方案 2：FrameState —— 设备侧 RT 栈，`unbind` 恢复上一级（已定）**

这个字段存在的唯一原因：`unbindRenderTarget()` 固定回到 FBO 0（`GLRenderDevice.cpp:1204-1226`），
而多屏镜像模式下 UI 管线画在内容 RT 里，背景模糊链跑完后得有人把目标绑回去。为此 PresentStage 写、
FrameState 携带、BackdropBlurManager 读，跨了三层。根因在设备侧：它只记"当前绑的是谁 + 绑定前的
viewport"一个槽（`GLRenderDevice.h:225-226`），解绑不恢复上一级。

- **设备侧**：单槽换成固定深度的栈（8 层足够）。`bindRenderTarget(rt)` 压入 {上一级 RT，绑定前的
  viewport}（RT 不存在时直接返回、不压栈，保留 `GLRenderDevice.cpp:1189-1191` 的判空）；
  `unbindRenderTarget()` 先做 MSAA resolve，再弹出一层，恢复该层的 FBO 与 viewport；栈空时
  `unbind` 等价于绑定默认帧缓冲（与今天相同）。栈溢出打日志并退化为今天的平替行为（不变量 13）；
  `deleteRenderTarget` 把栈里指向被删 RT 的项置 0。两种命令与代理的编码都不变（代理原样转发，
  `RenderDeviceProxy.cpp:913-928`），栈只在 GL 线程上（单线程模式下是主线程）。全仓只有
  `GLRenderDevice.cpp` 调 `glBindFramebuffer`，没有代码绕过设备改 FBO。
- **`createRenderTargetRender` 改为恢复栈顶**：设备侧建 RT 的函数为了查完整性会绑新建的 FBO，末尾固定
  `glBindFramebuffer(…, 0)`（`GLRenderDevice.cpp:1176`），设备侧的记录却不跟着变——在别的 RT 绑定期间
  建 RT，真实绑定就与设备记录脱节。现有调用序里，建 RT 都发生在 `beginBackdropPass` 随后的显式 bind
  之前（`BackdropBlurManager.cpp:388` / `:420`），而建 RT 的帧都带强制判脏（首帧 `BackdropBlurManager.h:247`、
  resize `BackdropBlurManager.cpp:625`），所以只有"面片全部在屏外"的提前返回（`BackdropBlurManager.cpp:398-407`）
  会让脱节留到帧末——按代码走读，镜像模式下该帧剩下的 UI 会画到 FBO 0（未上板验证）。改成栈之后 unbind
  靠栈顶恢复，栈顶必须与真实绑定一致：这一行要改成重新绑定栈顶对应的 FBO，这个缺口一并消除。
- **配对纪律**：栈语义要求 bind / unbind 成对。各使用者的现状与需要的改动：

| 使用者 | 现状 | 改动 |
|---|---|---|
| `PresentStage`（`PresentStage.cpp:52` / `:68`） | 成对 | 删两处字段写入；加"内容 pass 进行中"标志，`endContentPass` 只在 begin 真的绑过时才 unbind（begin 在尺寸不大于 0 时不绑，`:43-45`） |
| backdrop 段（`BackdropBlurManager.cpp:420` / `:484`） | 成对：`BatchManager.cpp:94-101` 只在 begin 返回 true 时调 end | `endBackdropPass` 开头的防御分支（`BackdropBlurManager.cpp:477-481`）不再 bind / unbind，只复位 viewport 与 scissor |
| `drawChainPass`（`BackdropBlurManager.cpp:699`） | **只 bind 不 unbind** | 函数末尾（`:725` 之前）补一条 `unbindRenderTarget()`，中间无提前返回 |
| `restoreScreenTarget`（`BackdropBlurManager.cpp:526-542`） | 手动把"屏幕 RT"绑回去 | 删掉 bind / unbind 两个分支，只留 viewport 与 scissor 复位 |
| `MR3DSceneView`（`MR3DSceneView.cpp:420` / `:450`） | 成对，中间无提前返回 | 不用改 |

- **帧末自检**：代理在帧末已经调 `endSSBOFrame()`（`RenderDeviceProxy.cpp:958,1070`），在同一处检查
  RT 栈为空。不为空说明有未配对的绑定——打日志并回卷到默认帧缓冲，不让错误跨帧累积。
- **删字段**：`FrameState.h:63`、拷贝（`FrameState.cpp:36`）、每帧复位（`Engine.cpp:497`）、
  `FrameState.h` 的 `#include "morrow/ResourceHandle.h"`。

行为变化：

- 非镜像模式：内容 RT 只在 QNX 多屏镜像路径上使用（`Platform.h:76,80` 基类是空实现，只有 `QNXPlatform`
  覆写），桌面平台不经过这条路径；每帧结束时的 GL 状态与现在相同，差别只在中间过程（链上每个 pass
  结束都回 FBO 0）。viewport 改为按层恢复，`restoreScreenTarget` 注释里记的"单槽恢复导致画进左下四分之一屏幕"
  的隐患（`BackdropBlurManager.cpp:532-534`）随之消失。
- 镜像模式：模糊链每个 pass 之后回到内容 RT 而不是 FBO 0；`endContentPass` 解绑后恢复的是窗口 viewport
  （现在恢复的是链上最后一个 RT 的）；`MR3DSceneView` 之后的 UI 回到内容 RT——现在按代码走读会画到
  FBO 0，被随后的内容 RT 贴图盖掉（未上板验证）。
- 命令序列：每个模糊链 pass 多一条 `unbind`，镜像模式下少一条显式的 `bind`。

改动约 90 行，10 个文件。

未采用的备选：

- **渲染代理在主线程侧记录"当前 RT"**：不碰设备语义，改动只有 30 行左右。但不修根因（`unbind` 仍回
  FBO 0），代理上多一份"主线程视角"的状态，`MR3DSceneView` 的问题也留着。
- **`BackdropBlurManager` 向平台问内容 RT**：效果层反向依赖平台层，违背分层。

**方案 3：Texture 与门禁（已定同批）**

前两步做完后，`include/morrow/` 里引用 `ResourceHandle.h` 的只剩 `Texture.h:152` 的 protected 成员
`m_textureHandle`。它不在任何公共签名里，但 `Texture` 是 protected 构造 + 虚析构（`Texture.h:56,121`），
应用可以继承它读到句柄；句柄类型本身也仍对应用可见。处理方式与 Material 相同：句柄挪进 impl，
唯一的外部使用者 `FontPage`（`FontPage.cpp:96-130`）改经内部访问器取。之后 `ResourceHandle.h`
在公共闭包里没有引用点，按 M3 的可达性规则必须迁回 `src/renderer/`（6 个内部头改 include 路径）。

三步做完，公共闭包里不再有 `Hw` 类型，可以给 M1 门禁加第四类禁用词
（`Hw(Texture2D|VBO|UBO|SSBO|GPUProgram|RenderTarget)`；现有三类见 `CheckPublicApiGLFree.cmake:13-16`）
防止回归。

| 步 | 改动 | 行为 | 验证 |
|---|---|---|---|
| 1 Material | 约 60 行，8 个文件 | 不变 | demo 冒烟（合批、3D、模糊、Present 的调用点都覆盖到） |
| 2 FrameState（RT 栈） | 约 90 行，10 个文件 | 非镜像：每帧末态不变；镜像：修正两处画错目标 | 非镜像：BackblurDemo 等改前改后同帧截图逐像素一致；镜像：上板确认模糊链与 `MR3DSceneView` 之后的 UI 都画进内容 RT |
| 3 Texture + 门禁 | 约 50 行 + 门禁脚本 | 不变 | 文字 demo（`FontPage` 路径）；门禁通过 |

建议顺序 1 → 3 → 2：前两步不改行为，先落；RT 栈是三步里唯一改 GL 侧语义的，放最后单独验证。

**兼容性**（已定）：静态库形态不承诺二进制兼容（`INTEGRATION.md` §6），以上改动对仓库内源码无影响。
按 0.x 的破坏性变更处理——随 minor 直接删，并在 `INTEGRATION.md` §5 迁移表记一行"引擎内部能力，
无公共替代"。不走废弃缓冲：那意味着公共面上要继续保留带 `HwGPUProgram` 的签名两个小版本。

**需同步的文档**：封装提案 §6.2（"只允许出现 `Hw*` 句柄"改为"不得出现"）与 §5.4.2 保留清单；
泄漏基线的"已知非问题"；`INTEGRATION.md` §2 资源行（去掉 `ResourceHandle.h`——它不在 M3 入口白名单里，
只经可达闭包进入公共面，三个引用点删掉后留在原地会成为孤儿头）与 §5 迁移表；`ARCHITECTURE.md` 补 RT
作用域语义（bind / unbind 成对，unbind 恢复上一级）。

---

## 6. 启动与关停实测（桌面，RelWithDebInfo）

**启动**（【实测·初版】探针场景：10 张图片跑 30 帧，另用 20 个 Label 的场景交叉验证；数值只代表本机，用来看结构占比）：

| 阶段 | 实测 | 说明 |
|---|---|---|
| `glfwInit` | 10~48 ms | 独立基准 |
| 创建窗口 + GL 上下文 | **112~1064 ms** | 独立基准；波动极大，是桌面上启动的最大单项，完全串行且由驱动决定 |
| `RenderDeviceProxy` 构造 | 12~16 ms（原生微基准）；gdb 下 38~45 ms | 几乎全部是 4.3 的 48MB 清零 |
| `checkSSBOSupport` 同步往返 | 1~2.5 ms（gdb 下） | 已可用 `ssboSupportPreset` 跳过 |
| `FontManager::initialize` | 4~6 ms（gdb 下） | 已是异步预读 |
| **`Engine` 构造合计** | **0.7~1.5 s** | 其中上下文创建占绝大部分 |
| 构造结束 → 首帧提交 | **90~145 ms** | 字形 SDF 生成、shader 编译、纹理解码、首帧构建 |

启动各行未在复核基线上重测。其中"首帧提交"的构成已经变了：字形光栅化移到了工线程，异步模式下主线程
生成调用数为 0（【实测·复核】，见 4.2 表），首帧不再包含主线程的字形 SDF 生成，文字在其后几帧补齐。

**关停**：`444416d` 把窗口 / 上下文拆除从 `render()` 末尾挪进了 `~Engine`，初版表的后两行
（`render()` 收尾 87~208 ms、`~Engine` 18~20 ms）不再对应现在的结构。【实测·复核】同一场景跑 30 帧，
`fontGlyphThreads = 0`，各 3 次：

| 项 | 多线程 | 单线程 | 说明 |
|---|---|---|---|
| `Engine` 构造 | 159~275 ms | 225~252 ms | 口径与初版不同（编译器、驱动版本都变了），不可与初版直接比较 |
| `render()`（30 帧，返回时不再销毁窗口） | 54~139 ms | 59~76 ms | — |
| `~Engine`（五阶段，含窗口 / 上下文拆除） | **44~87 ms** | **69~99 ms** | 6 次全部走到 `ENGINE_DTOR: done`，审计为 0，退出码 0 |

两点结论：

- 初版口径下，引擎自身可控的启动成本在桌面约 110~200 ms，其中命令缓冲清零占 12~16 ms，可以直接省掉
  （未改，见 4.3）。
- 上下文创建（桌面 0.1~1.0 s；路线图记载 QNX 为几十到几百 ms）与字体/纹理/shader 的 CPU 准备
  完全串行。路线图 S-6（启动任务并行化时间线）仍是启动方向上最大的结构杠杆，本文的实测只是给了
  它一个桌面侧的量化依据。

---

## 7. 附带发现：GL 状态缓存的纹理单元缓存会采错纹理（未修）

与线程无关，两种模式都存在，但在排查渲染异常时很容易被误判成线程问题，一并记录。

【代码】`GLStateCache::currentTextures[]` 记录各单元上次绑定的句柄，`useTexture2D` 命中即跳过
`glBindTexture`（`GLRenderDevice.cpp:343-344`）。但直接 `glBindTexture` 的路径不更新缓存：
`updateSubTexture2D`（`:378-379`）、`upLoadTexture`（`:396-397`）、`createRenderTargetRender`
（`:1123,1129`），以及 QNX 专有的 `upLoadOESTexture`（`:507-508`）。`invalidate()`
（`GLRenderDevice.h:207-219`）全仓没有调用方。

【实测·初版】场景：一张图片（纹理 T），第 2 帧显示一个带新字形的 Label。第 2 帧的轨迹：

```text
UPLOAD upLoadTexture: direct glBindTexture(2) on unit 0, cache not updated   ← 字形图集绑到单元 0
useTexture2D index=0 handle=1 cache=1 -> HIT(skip bind)                        ← 图片的 draw 被缓存命中跳过
    real GL_TEXTURE_BINDING_2D on active unit = 2 ; object of handle=1 is GL name 1
```

图片这一批实际采样的是字形图集。触发条件：一次上传或 RT 创建之后，同一单元上最先用到的纹理恰好等于
上传前缓存的那个。日常表现为**新文案出现或离屏 RT 创建的那一帧，某个元素闪一下错误纹理或黑块**，
下一批缓存未命中后自愈，所以不易被归因。

字体重构后，字形页走的是 `updateSubTexture2D`（同样是直绑、同样不更新缓存），触发条件没有变；
这条轨迹未在复核基线上重测。

修复：直绑之后把对应单元的缓存项置为空句柄（或统一经一个会更新缓存的内部绑定函数）。
`createRenderTargetRender` 末尾的 `glBindTexture(GL_TEXTURE_2D, 0)` 作用在"当前激活单元"上，
需要同时记录当前激活单元编号。

---

## 8. 建议路线

| 序 | 项 | 优先级 | 状态（`759f0c3`） | 验收 |
|---|---|---|---|---|
| 0 | **字形工线程去掉带析构的 `thread_local`**（4.1 R3） | **P0** | ✅ `47da596`（本机工具链 GCC 15.2 无此 bug，无崩溃复现；改动不依赖 thread_local 析构，验证为无回归） | 默认配置、带文字、多线程与单线程各跑 `--frames N`，五阶段日志齐全，退出码 0 |
| 0' | **核实并修 QNX 阶段 5 `terminate()`**（4.1 R2） | **P0** | ✅ `21dfd6d`+`1f58aa5`；桌面侧验证通过，上板验收待做 | QNX 上正常退出；`eglDestroySurface` 之前上下文已释放 |
| 1 | 关停止血：`terminate()` 先 `syncRenderThread()` | P0 | ✅ 由 `444416d` 协议取代（`render()` 末尾不再 `terminate`） | gdb 确认 `present` 先于 `WGLWindow::terminate`【实测·复核通过】 |
| 2 | 状态缓存同步（第 7 节） | P0（正确性） | ✅ `1fd35f5`（附录 B 的 gdb 轨迹探针未复建，以直绑点缓存同步 + demo 冒烟验收） | 附录 B 的缓存探针轨迹不再出现 `HIT` 与真实绑定不一致 |
| 3 | `m_quit` 改原子量；同步往返补溢出保护（含 R4）；`~CommandBuffer` 调 `clear()` | P2 | ✅ `288783e`（reflectSSBOBlock 无调用方，随 10 批次删除，保护仅存于 checkSSBOSupport） | 现有验收 |
| 4 | 字形图集脏矩形上传（T-1） | P1 | ✅ `b851ac7`、`fbb4c14` | 20 Label 场景上传量从 40MiB 降到 1MiB 以内【实测·复核通过】 |
| 5 | 命令缓冲：默认 1~2MB + 不清零分配 + 高水位统计（S-3 增量） | P1 | ✅ `44bf5f8`（默认 2MB×3 槽） | 默认配置启动少 12~16 ms；常驻从 48MB 降到 3~6MB；溢出诊断不回退 |
| 6 | `ResourceRegistry` 槽位复用 + generation（5.4） | P2 | 未做；退出审计部分已随 `444416d` 落地 | 创建/销毁 10 万次后表长有界；使用失效句柄有日志 |
| 7 | 关停协议：五阶段 + 审计 | P1 | ✅ `444416d` | 关停审计为 0【实测·复核通过】；"降设备对 Platform 的引用"不再需要 |
| 8 | 阶段 5 前在渲染线程排空待回收帧（4.1 R1） | P2 | ✅ `1f58aa5`（实测渲染线程退出排空 queue=3、主线程析构 queue=0） | 轨迹中不再出现主线程无上下文的 fence 调用 |
| 9 | 帧深度配置化，默认领先 1 帧（4.5） | P2 | ✅ `9d30a96`（maxFramesAhead，默认 1；跟手性上板对比待做） | 目标板拖动跟手性对比 |
| 10 | 验收补多线程模式（探针纳入 CMake）；线程命名；`isTextureFormatSupported` 启动期缓存；GLTF 线程可 join；删遗留代码；审计断言接入测试构建 | P2 | ✅ `0b4ee3f`/`f94ca94`/`a618c65`/`6435681`/`c8e5dd9` | — |
| 11 | 句柄公共出口收敛：Material 搬家、Texture 与 M1 门禁、设备侧 RT 栈（5.7） | P2 | ✅ `f008a60`/`d2b50de`/`2cad321`（公共闭包零 Hw 类型，门禁通过；镜像模式上板确认待做） | 公共闭包零 `Hw` 类型，门禁通过；非镜像 demo 改前改后截图像素一致；镜像上板确认 |

0 是 1、7 的验收在开发机默认配置下能够成立的前提；0、0'、2、3 相互独立，可以先行；6 是否立项见 5.4，
建议排在 11 之后（理由见 5.4）；5、8、9、11 与关停无关，可并行。

---

## 9. 待评审决策点

已决（记录结论）：

- 初版决策点 1"关停是否先合入止血、再单独做协议"：`444416d` 一次性落地五阶段协议，不再分两步。
- 初版决策点 6"是否支持同进程重建引擎"：明确禁止，构造时抛确定性错误（生命周期提案决策点 1）。
- 初版决策点 4 中的"退出审计"：已随 `444416d` 单独落地。
- 句柄公共出口的收敛（5.7）：FrameState 一处用设备侧 RT 栈；Texture 与门禁同批做；按 0.x 破坏性
  变更随 minor 直接删。

仍待评审：

1. ~~`commandBufferCapacity` 的默认值取多少（1MB 还是 2MB）？~~ **已决（2026-12-12）**：
   默认 2MB×3 槽（6MB 常驻，验收区间高端，QNX 启动帧留余量）；不清零分配已实施
   （溢出路径不读未写入区域），`44bf5f8`。
2. ~~帧深度默认 1 还是保持 2？~~ **已决（2026-12-12）**：`maxFramesAhead` 默认 1（`9d30a96`）；
   跟手性对比待目标板实测。
3. `ResourceRegistry` 的槽位复用 + generation 是否立项？在"句柄 ID 单调不复用"的既定前提下已没有
   必须做的故障模式，建议先量目标板上的句柄增长速度再定（5.4）。**未立项，维持观察**。
4. ~~无头验收是否增加一轮多线程模式（需要给 DebugDemo 加开关，当前写死单线程）？是否把
   `probes/` 纳入 CMake 目标？~~ **已决（2026-12-12）**：DebugDemo `--multithread` 开关 +
   probes 纳入 CMake（`c8e5dd9`）。
5. ~~`MORROW_RESOURCE_AUDIT_ASSERT` 是否接入测试构建？~~ **已决（2026-12-12）**：
   Debug 构建默认开启（显式缓存值优先），Release 系保持关闭（`c8e5dd9`）。

---

## 10. 实施后复核：后续优化候选（2026-12-14）

复核基线：`dev` @ `7b7e378`。本节只做源码走查，不改写第 8 节已落地项的结论；
新发现都不阻塞当前五阶段关停协议，也不要求现在就动第 5.4 节的句柄方案。

| 编号 | 优先级 | 发现 | 位置 | 影响与建议 | 验证 |
|---|---|---|---|---|---|
| 10-1 | P1 性能 | **单次字形批量入队只显式唤醒一条工线程**：`Enqueue()` 每批只调一次 `notify_one()`；被唤醒线程会因"队列非空"继续循环把整批任务取完，其余线程通常保持休眠（直到下次 `Enqueue` 或偶然唤醒）。默认 2 线程时，首屏一次入队的大批字形通常按单线程速度生成。 | `src/fonts/GlyphWorker.cpp:78-94`（`notify_one` 在 `:93`）、`:127-149`；`src/fonts/FontManager.cpp:195-218`（每帧一次入队） | 队列由空变非空时改 `notify_all()`（线程数默认只有 2，惊群成本可忽略），或按任务数唤醒对应数量线程。改后需重新测"单批任务"场景；不能直接沿用 §4.6 的 1→2→4 线程扩展数据。 | 一次 `Enqueue` 100 个任务，统计每条线程完成数：当前通常一条处理全部、另一条为 0；修复后应两条都有任务。 |
| 10-2 | P1 正确性 | **工线程字体缓存保留了指向字体字节的裸指针**：每线程的 `fontCache` 以 `fontData.get()` 为键保存 `stbtt_fontinfo`，该结构内部持有 `data` 指针（`stb_truetype.h:716`）；`Task` 只保证任务执行期间字体字节存活，任务结束后共享所有权可能释放，缓存条目却不会淘汰。字体被卸载、且新字体数据在相同地址分配时，命中旧缓存会读到失效指针。 | `src/fonts/GlyphWorker.cpp:135-136`、`:158-168`；`src/extern/common/stb_truetype.h:716` | 缓存项改为持有字体数据的 `weak_ptr`（或 `fontId` + 数据代次），每次命中校验存活，失效则重新 `stbtt_InitFont`；不要强持有整份字体字节（会额外常驻字体文件）。字体增删属于长时运行 HMI 的正常路径，建议在 open font/close font 用例中覆盖。 | 反复加载/卸载不同字体后再次请求字形；ASAN 下跑，或构造"旧数据释放后同地址分配新数据"的回归用例，确认不会读到旧字形。 |
| 10-3 | P2 健壮性 | **GLTF 异步解析线程未捕获异常，且每次加载创建一条线程**：lambda 内 `parse()` 与用户回调都没有 try/catch，任一异常逃出 `std::thread` 会 `std::terminate`；`done` 在回调之后才置位，异常时永久为 false。线程数也没有上限，连续大量 `loadAsync` 会累积可 join 线程。 | `src/gltf/GLTFLoader.cpp:50-70`（线程体 `:52-58`、登记回收 `:59-69`） | 线程体用 try/catch 包住 `parse` 与 `callback`，用作用域守卫保证 `done` 一定置位；进一步用有界小线程池（或与 KTX2 解码共用，路线图 M-4）替代"每次加载一条线程"。4.4-4 只解决了"线程可 join"，这里补的是异常与并发上限。 | 注入会抛异常的回调与并发 50 次 `loadAsync`：进程不终止、`joinPending()` 能返回、线程数受控。 |
| 10-4 | P1 正确性 | **运行时首次格式查询可能把当前帧截断**：`isTextureFormatSupported()` 首个查询走 `submitCurrentBufferAndAdvance()`，把当前已录制的半个命令缓冲直接当一批提交；渲染线程在 `executeFrame()` 结束后会无条件执行 `endSSBOFrame()` 与 `rollbackUnbalancedRenderTarget()`。而 `Texture::render()` 在材质绑定/绘制阶段遇到首次 `.basis`/`.ktx2` 纹理时会调用格式查询，因此该调用可能发生在帧中：SSBO 半帧 fence、活动 RT 被回滚、同一逻辑帧被拆成两批。若查询确实只发生在帧边界则无此问题，但当前调用链没有这个保证。 | `src/renderer/device/RenderDeviceProxy.cpp:490-514`、`:984-991`、`:1107-1113`；`src/renderer/resource/Texture.cpp:252-288`；`src/loader/BasisTextureLoader.cpp:89`、`src/loader/Ktx2TextureLoader.cpp:130` | 两条路可选：①启动/预加载阶段把需要的纹理格式一次性预查询（回退/压缩格式选择已知时完全可静态化），运行期只读缓存；②新增不占用环形槽的独立查询通道，或把纹理加载延后到帧边界。至少应在帧中调用路径加断言。首次查询本身还会阻塞主线程一次同步往返，预查询同时消除这次卡顿。 | 先给出一帧内首次绑定 `.basis`/`.ktx2` 的用例（该帧同时有 SSBO 批次与已绑定 RT），检查是否出现半帧 fence / RT 被回卷；修复后用同一用例对比渲染结果。 |
| 10-5 | P2 性能 | **每帧上传回收列表的 vector 容量通常被移走**：`runCommand()`/单线程 `endFrame()` 把 `m_frameRecyclables`、`m_frameUBORecyclables`、`m_frameSSBORecyclables`、`m_framePixelRecyclables` 等 `std::move` 进 `PendingFrame`；下一次 `executeFrame()` 从已移空的 vector 开始重新 `push`，通常每帧都会重新分配。每帧有 VBO/UBO/SSBO 上传的场景会产生稳定的每帧堆分配。 | `src/renderer/device/RenderDeviceProxy.cpp:999-1000`、`:1122-1124`、`:1151-1156`；`src/renderer/device/RenderDeviceProxy.h:194-202` | 让 `PendingFrame` 走固定槽位/复用环，回收后把成员 vector 换回 `m_frame*Recyclables`；或让 `RecyclePool::release()` 接受引用并在归池后保留容器容量。改动仅限回收路径，先加一个"每帧上传 N 个对象"的分配计数对比即可确认收益。 | 在每帧都 `updateUBO`/`updateVBO` 的场景抓堆分配或 Tracy 分配计数，修复前后对比；功能/帧画面不变。 |
| 10-6 | P3 可观测性 | **决策点 3 缺少目标板可用的句柄增长观测**：`ResourceRegistry` 只有 `m_next*Id` 原子计数与关停时的存活对象报告，阶段 4 审计不打印"累计分配到的最大 id / 表长度"。第 9 节把"先量目标板上的句柄增长速度再决定槽位复用"列为前提，目前只能靠调试器读私有成员。 | `src/renderer/device/ResourceRegistry.h:119-133`；`src/renderer/device/ResourceRegistry.cpp:25-40`、`:194-233`；决策见本文 §9 第 3 条 | 在阶段 4 审计或 `~ResourceRegistry` 报告里增加逐类型的 `nextId`、表长与峰值；调试覆盖层可显示当前表长。数据足够后再决定是否立项 5.4 的槽位复用 + generation，不建议在缺少数据时先改句柄 ABI。 | 目标板长时运行后从关停日志读取六类资源的 nextId/表长；与运行时长、页面切换次数对照。 |
| 10-7 | P3 健壮性 | **"单生产者编码"只是约定，没有调试断言**：`RenderDeviceProxy` 的所有编码方法直接写 `m_commandBuffers[m_writeIdx]`，没有记录编码线程；未来若纹理解码/资源加载从工作线程调用 `RENDERINGTHREAD->...`，会静默破坏环形槽（与第 2.1 节线程表的"单生产者"假设相矛盾）。10-4 的同步查询路径也让"谁在编码"更容易变化。 | `src/renderer/device/RenderDeviceProxy.cpp:315`（`CMD_BUF` 宏）、`:984-991`；`src/renderer/device/RenderDeviceProxy.h:229-231` | 构造时记录主/编码线程 id，在 `pushNT` 路径或 `submitCurrentBufferAndAdvance()` Debug 断言当前线程一致（与 10-3 的线程池改造同批做最合适）。零 Release 开销。 | Debug 构建从工作线程调用一次 `updateTexture2D`/`submitCurrentBufferAndAdvance`，应触发断言而不是静默写坏槽。 |
| 10-8 | P3 诊断 | **命令缓冲高水位只在析构时打印，溢出日志可能逐帧刷屏**：峰值 `highWaterMark()` 在 `~RenderDeviceProxy` 才汇总；Release 下 `endFrame()` 只要 `overflowed()` 就每帧 `LOG_E`。容量调优需要运行时知道接近上限，现场也不希望日志被刷满。 | `src/renderer/CommandBuffer.h:167-186`；`src/renderer/device/RenderDeviceProxy.cpp:350-361`、`:1007-1012` | 加一次性水位告警（例如达到容量的 75%/90% 各报一次，进程内一把闩）；溢出日志改为首次+周期性汇总。保留析构汇总不变。 | 调低 `commandBufferCapacity` 触发阈值，确认每次进程只打印一条阈值告警且溢出不再逐帧刷屏。 |

**实施状态（2026-12-14）**：当前产品场景是车机 Cluster，最多同时显示不到 100 个字，字形性能不是瓶颈，
因此 **10-1 暂缓**（仍保留为后续批量文字场景的候选）；**10-2~10-8 已实施**：

- 10-2：`GlyphWorker` 的每线程 `fontCache` 改为 `weak_ptr` + 数据指针校验，命中时校验字体字节仍存活，
  失效条目在重建前清理；不再强持有整份字体数据。
- 10-3：`GLTFLoader` 改为固定 2 条工线程的有界线程池（独立为 `src/gltf/GltfThreadPool.h/.cpp`）；
  解析与回调均在 worker 内 try/catch，`joinPending()` 等队列与在途任务完成后停止并 join，
  join 期间新提交的任务会自动重启线程。
- 10-4：`RenderDeviceProxy::warmupTextureFormatCache()` 在 `Platform::ensureRenderCapabilitiesInitialized()`
  中以一条命令查询解码器会用到的 7 种格式并填缓存；运行期 `isTextureFormatSupported()` 只读缓存，
  仅非常规格式保留带告警的懒查询路径。
- 10-5：`PendingFrame` 改为可复用对象池，当前帧回收列表通过 `swap` 交接，容器容量跨帧保留。
- 10-6：`ResourceRegistry::logAllocationStats()` 在阶段 4 审计（以及设备析构兜底）打印六类资源的
  allocated/table 增长数据，进程内只打一次。
- 10-7：`RenderDeviceProxy` 记录编码线程 id，Debug 下在编码入口和 `submitCurrentBufferAndAdvance()`
  断言单生产者。
- 10-8：`CommandBuffer` 达到 75%/90% 高水位各告警一次；连续溢出日志改为首帧 + 每 120 帧汇总。

**验证（2026-12-14）**：MSYS2 clang64 Debug 构建 `morrow`、`DebugDemo`、`TextDemo`、`GLTFDemo` 通过；
`DebugDemo --frames 10 --multithread` 与 `--frames 5` 单线程冒烟正常退出，日志可见格式缓存预热、
阶段 4 句柄增长输出和关停水位输出；`GLTFDemo` 多线程模式成功加载 793 节点模型（8 秒冒烟后手动停止）。
QNX 目标板、TextDemo 长跑与 GLTF 并发加载仍需上板/长测。

**建议顺序**：先做 10-1 与 10-2（同一字形工线程子系统，10-2 是生命周期正确性问题，改动小且应立即修）；10-4 在任何"运行期首次加载 Basis/KTX2 纹理"的交互场景上线前处理；10-5 与 10-3 是性能/并发上限的增量；10-6~10-8 是低成本诊断，其中 10-6 是决策点 3 的前置数据。暂时不建议为了线程微优化去动 5.4 的句柄方案；路线图里的 R-1（uniform 名→整数槽位）与 S-6（启动任务并行化）仍是更大的单体杠杆，本文第 3、6 节已有依据。

本节的字形工线程两项同步记入 [FONT_ATLAS_PAGING_ASYNC_PROPOSAL.md](FONT_ATLAS_PAGING_ASYNC_PROPOSAL.md) 附录 D；
与路线图的交叉登记见 [PERFORMANCE_OPTIMIZATION_ROADMAP.md](../road_map/PERFORMANCE_OPTIMIZATION_ROADMAP.md) 第 14 节。

---

## 附录 A：关停取证

探针在作用域内持有全部场景引用，离开作用域后再析构引擎（与 `main()` 局部变量逆序析构一致）。

**修复前**（初版基线 `3ac99a8`，【实测·初版】gdb 断点事件，多线程模式；单线程模式除无渲染线程事件外相同）：

```text
submit ×31（最后一帧已提交）
[渲染线程] 仍在 executeFrame 内（updateSSBO → waitFence，等 SSBO 分段 fence）
main: WGLWindow::terminate -> glfwDestroyWindow + glfwTerminate
main: ~Engine begin
main: GlobalObject::destroy
main: stopRenderThread (join)          写槽 0 字节；另两槽为已执行帧的残留内容
main: ~ResourceRegistry                textures 2 / vbos 2 / programs 2 个存活对象，上下文已销毁
main: ~WGLPlatform → ~VertexArray ×2   包装类析构，判空跳过
```

**修复后**（复核基线 `759f0c3`，【实测·复核】多线程模式，`fontGlyphThreads = 0`）：
完整事件序列见 4.1；日志侧对应的标记：

```text
ENGINE_DTOR: stage1 done (frame loop stopped)
ENGINE_DTOR: begin
ENGINE_DTOR: stage2 done (owners released) platformCount=2
ENGINE_DTOR: stage3 done (pending deletes executed)
ENGINE_DTOR: stage4 done                                  ← 无 "live … object(s)" 行，即审计为 0
SSBO persistent ring summary: …                           ← ~GLRenderDevice
ENGINE_DTOR: stage5 device down platformCount=1
ENGINE_DTOR: done (droppedDeletes=0)
```

**默认配置下的实际表现**（【实测·复核】`fontGlyphThreads = 2`，带文字）：日志止于
`ENGINE_DTOR: begin` 与第一行 `~Texture`，随后进程因工线程的 `thread_local` 析构崩溃（4.1 R3），
上面后六行不会出现。

## 附录 B：复现方法

独立探针链接引擎静态库。复核时在仓库外临时目录按当前源码构建：

```sh
cmake -S <repo> -B <tmp>/build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo \
      -DCMAKE_CXX_COMPILER=<mingw>/bin/g++.exe -DCMAKE_MAKE_PROGRAM=<ninja>
cmake --build <tmp>/build --target morrow -j
```

再按任一 demo 的编译 / 链接命令把探针与 `libmorrow.a`、`libmorrow_math.a`、`libmorrow_utils.a`、
`libglfw3.a` 链接（`ninja -t commands DebugDemo` 可打印完整命令行）。探针要点（源码未入库）：

```cpp
EngineOptions options;                 // multithread 缺省即 true
options.maxFrames = 30; options.targetFPS = 0; options.sceneDumpTriggerEnabled = false;
options.fontGlyphThreads = 0;          // 复核关停协议时绕开 4.1 R3；默认值 2 用于复现该崩溃
EngineSharedPtr engine = std::make_shared<Engine>(options);
{
    auto scene = engine->getWindow()->scene2D();   // 场景引用都在此作用域内
    /* 10 个 MRImage + 1 个 MRLabel（或 20 个文案互不重复的 MRLabel，测上传量） */
    engine->render();
    // engine->getFontStatistics().uploadCount / uploadBytes / glyphReadyTotal
}
engine.reset();
```

仓库内 `probes/recreate_probe.cpp`（同进程重建）与 `probes/static_ort_probe.cpp`（进程级静态持有 RT）
是 `444416d` 的验收用例，未设置 `multithread`，即多线程模式；均不带文字。

| 实验 | 做法 |
|---|---|
| 关停事件顺序 | 断点 `GLRenderDevice::present`、`Engine::~Engine`、`RenderDeviceProxy::syncRenderThread`、`RenderDeviceProxyBase::stopRenderThread`、`ResourceRegistry::destroy*`、`RenderDeviceProxy::tryRecycleAll`、`ResourceRegistry::~ResourceRegistry`、`WGLWindow::terminate`；命令里打印 `$_thread` 与 `((void*(*)(void))wglGetCurrentContext)()` |
| 4.1 R3 崩溃 | 默认 `fontGlyphThreads` + 带文字场景，崩溃后 `thread apply all bt`：主线程在 `GlyphWorker::Shutdown` 的 `join`，工线程在 `atexit_thread.cc:98` → `~EdtWorkspace` |
| R3 最小复现 | 一条 `std::thread` 内使用两个 `static thread_local std::vector`，`join()` 即崩；只留一个则正常 |
| 字形上传量 | 20 个文案互不重复的 Label，`render()` 结束后读 `Engine::getFontStatistics()` |
| 状态缓存轨迹（初版） | `break morrow::GLRenderDevice::useTexture2D`，比较 `texture.id` 与 `m_stateCache.currentTextures[index].id`；命中时在 inferior 内调用 `glGetIntegerv(GL_TEXTURE_BINDING_2D, …)` 读真实绑定 |

注意事项：

- 需要带 DWARF 的构建才能打印参数。GCC / MinGW 分支 C++ 带 `-g`（CMake 默认的 `CMAKE_CXX_FLAGS_DEBUG`）；
  clang64 分支只给 C 加了 `-g -O0`（根目录 `CMakeLists.txt:60-65`），C++ 对象没有调试信息，私有构建需加
  `-DCMAKE_CXX_FLAGS_DEBUG=-g`。
- **不要在 gdb 下给启动计时**：Intel 驱动创建上下文时启动约 25 个线程，每个都触发调试事件，
  构造函数会被放大到几十秒。启动与关停耗时用探针内的单调时钟直接量。
- 链接探针前确认静态库与头文件同源：`EngineOptions` 等公共结构在近期提交里有新增字段，用旧库配新头文件
  链接会 ABI 错位。
- 4.1 R3 会让默认配置下带文字的探针在阶段 2 崩溃，测关停顺序 / 耗时时先设 `fontGlyphThreads = 0`。

## 附录 C：与 `ARCHITECTURE.md` 既有表述的差异

供下次修订架构文档时参考，本文未改动它。

| 位置 | 现有表述 | 实际情况（`759f0c3`） |
|---|---|---|
| 不变量 3、§12.4 规则 4（初版差异） | GL 只在持有上下文的线程执行；GPU wrapper 删除必须经渲染命令进入上下文线程 | **已消除**：正常流程下删除全部在渲染线程执行（关停协议阶段 3）。两处残余：阶段 5 主线程在无上下文时处理末帧 fence（4.1 R1）；审计报告的残留对象仍由 `~ResourceRegistry` 在主线程强删（多线程下同样无上下文，现已先报告） |
| §8.5（初版差异） | 多线程模式下删除操作编码为命令，由渲染线程按序执行 | **已消除**：关停阶段同样成立（`444416d` 补齐了 UBO / SSBO 等删除命令） |
| §6.5（初版差异） | 脏区增量上传（FontTexture） | **已消除**：现为每页每帧至多一次子区域上传，文档已随 `759f0c3` 同步 |
| §9.3 | CommandBuffer 的约束清单（第 4、7 条要求正确析构 / 清空时释放） | 仍缺一条实现：析构时应释放已登记的 payload（`CommandBuffer` 无析构函数，4.4-5） |
| §8.1 | `ResourceRegistry` 只是句柄映射表 | 属实；但槽位不回收、无失效检测（5.3）。析构函数的"兜底删除"职责未变，现在会先报告再回收 |
| §8.1 | 公共资源对象不暴露句柄语义 | 目前有两处例外：Material 的程序句柄出入口、FrameState 的 RT 句柄成员（5.7） |
| 不变量 24 | 引擎关停走显式五阶段协议，资源所有者必须在设备拆除前释放 | 协议已落地；但开发机默认配置下因工线程 `thread_local` 崩溃走不到阶段 3（4.1 R3），QNX 路径阶段 5 待验证（4.1 R2） |
| §12（所有权与线程边界） | 只列了主线程与渲染线程的规则，未提及字形工线程（§6.5 已提及） | `dfb097a` 起多了 `GlyphWorker` 线程池：只读字体字节、只写结果队列，关停时在阶段 2 join；其 `thread_local` 问题见 4.1 R3 |
