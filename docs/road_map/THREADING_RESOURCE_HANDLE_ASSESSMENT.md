# 多线程数据交互与资源句柄映射评估（对标 Filament / Godot）

> **状态**：评估结论 + 建议清单，待评审；本文不改动任何代码。
> **日期**：2026-12-11。基线 `dev` @ `3ac99a8`；对照 Filament @ `8acd17e46`、Godot @ `b05456ca64`
> （均为 2026-12-10 的本地源码，逐行核实）。
> **定位约束**：轻量 3D GUI 渲染引擎，极致启动速度与性能，Windows / Linux / QNX（及 Android）。
> **证据标注**：【代码】= 源码走读（附 文件:行号）；【实测】= 本机 Windows 桌面（Intel 核显驱动
> 31.0.101.4502、MSYS2 clang64）用独立探针 + gdb 测得，只看量级，QNX 目标板需复测。
> **关联文档**：命令流形态与各引擎的同构性已在
> [RENDER_THREAD_COMMUNICATION_COMPARISON.md](RENDER_THREAD_COMMUNICATION_COMPARISON.md) 结论，本文不重复；
> 句柄体系见 [RESOURCE_HANDLE_REFACTOR.md](RESOURCE_HANDLE_REFACTOR.md)；资源释放出口与关停协议见
> [GPU_RESOURCE_LIFECYCLE_PROPOSAL.md](GPU_RESOURCE_LIFECYCLE_PROPOSAL.md)；性能条目编号见
> [PERFORMANCE_OPTIMIZATION_ROADMAP.md](../performance/PERFORMANCE_OPTIMIZATION_ROADMAP.md)。

---

## 0. 结论速览

| 问题 | 结论 |
|---|---|
| **多线程数据交互有没有问题？** | 骨架正确：命令流 + 环形槽 + fence 回收 + worker→主线程派发，稳态热路径**没有性能瓶颈**（第 3 节实测：句柄查表 1~2ns、线程交接约 1µs、命令编码 4~50ns/条）。问题全部集中在**边界路径**，最严重的是**关停顺序**（4.1，已实测复现）：上下文先销毁、渲染线程后 join，且关停阶段没有任何删除命令被真正执行。 |
| **有没有更好的优化方案？** | 有，但都不需要换架构。按收益排序：修关停顺序 → 字形图集改脏矩形上传（路线图 T-1，多线程下成本是单线程的两倍）→ 命令缓冲改惰性分配并下调默认值（S-3 增量，默认配置下启动花 12~16ms 且常驻 48MB）→ 帧深度做成可配置（R-7 第 3 条，改一行即可）。 |
| **句柄→资源映射够不够？要不要像 Filament？** | **映射方式够用，而且比 Filament 更轻**：`ResourceRegistry` 是数组下标直取，无哈希无锁，实测与 Godot RID 式查表没有差别，比一次 GL 调用小三个数量级。**不建议**照搬 Filament 的地址编码 arena。值得借的是 **Godot RID 的"槽位复用 + validator + 退出泄漏报告"**：现在 ID 只增不减、失效句柄静默返回空、关停无法审计（第 5 节）。 |

问题分级：

| 级别 | 问题 | 证据 | 既有文档是否已覆盖 |
|---|---|---|---|
| **P0** | 关停顺序：上下文先于渲染线程销毁；UI 树在设备之后才析构；残留对象在无上下文状态下直删 | 实测 | 否（生命周期文档给出了关停协议，但未指出当前顺序被设备对 Platform 的强引用打破） |
| **P1** | 字形图集每次 flush 整图上传（多线程下主线程额外 memcpy） | 实测 | 是（T-1，未实施）；本文补实测增量 |
| **P1** | 命令缓冲默认 3×16MB 启动即清零 | 实测 | 部分（S-3 已可配置，默认未下调） |
| **P2** | `m_quit` 跨线程普通 `bool`、同步往返无溢出保护、多线程下格式查询恒真、detached 线程等 | 代码 | 否 |
| **P2** | `ResourceRegistry` 槽位不回收、无失效检测、`MORROW_HANDLE_GENERATION_CHECK` 不可用 | 代码 | 部分（句柄重构文档把 generation 判为"初期不需要"） |
| **P2** | 帧深度固定 2 帧超前，交互期间附加输入延迟 | 代码 | 是（R-7 第 3 条"待评估"）；本文给出零成本做法 |
| 附带 | GL 状态缓存的纹理单元缓存与直绑路径不同步，会采错纹理 | 实测 | 否 |
| 附带 | 无头验收只覆盖单线程模式 | 代码 | 否 |

---

## 1. 评估范围与方法

- **读**：`ARCHITECTURE.md` 全部；`src/renderer/`（句柄、命令流、代理、GL 设备、回收池）、
  `src/core/`（Engine、GlobalObject、MainThreadDispatcher）、`src/platform/`（WGL / EGL 窗口与关停）、
  `src/fonts/`、`src/gltf/`、`src/ui/helpers/Scene3DAsyncLoader`；全仓同步原语普查。
- **对照**：Filament `backend/`（`Handle.h`、`HandleAllocator`、`CommandStream`、`CircularBuffer`、
  `CommandBufferQueue`、`DriverBase`）与 `details/Engine.cpp` 关停协议；Godot `core/templates/rid*.h`
  与 `servers/rendering/rendering_device.cpp` 的延迟释放。
- **测**：不修改仓库，在临时目录以当前源码各构建一份 Debug（`-g`）与 RelWithDebInfo 库，链接独立探针
  （复现方法见附录 B）：关停时序、析构顺序、字形上传量、状态缓存轨迹用 gdb 取证；查表/交接/编码/分配成本用微基准。
- **未覆盖**：editor 自身的线程（开发工具，不属引擎运行时）；QNX / Android 真机行为；GPU 侧耗时；
  渲染线程 GL 调用效率（路线图 R-2、Q-3 已有条目）。

---

## 2. 现状画像

### 2.1 线程清单

| 线程 | 创建点 | 职责 | 与主线程的同步 | 评价 |
|---|---|---|---|---|
| 主线程 | 应用 | 输入、更新、合批、**编码命令** | — | 单生产者 |
| 渲染线程 | `RenderDeviceProxyBase::run`（`RenderDeviceProxyBase.cpp:56-61`） | 执行命令、GL 调用、fence、present | 两个计数信号量（`RenderDeviceProxy.h:226-227`）+ 命令 FIFO | 形态与 Filament / Godot 同构 |
| worker → 主线程派发 | 任意线程 `post()` | 一次性任务 | 互斥锁 + deque，唤醒回调在锁外执行（`MainThreadDispatcher.cpp:21-40`） | 正确、简洁 |
| QNX screen 事件线程 | `QNXInputProvider::startEventThread` | 阻塞采集触摸 | 互斥有界队列（256，溢出丢最旧）+ generation 唤醒 | 正确，低频路径 |
| 字体预读 | `FontManager.cpp:134-137`（`std::async`） | 读默认字体文件 | future | 正确；future 析构会等待，仅发生在关停 |
| GLTF 异步解析 | `GLTFLoader.cpp:32`（**detached**） | 解析模型为纯 CPU 数据 | 结果经 `MainThreadDispatcher` 回主线程，GPU 对象在主线程创建 | 交接正确；detached 见 4.4 |

### 2.2 跨线程数据流

| 数据 | 生产者 → 消费者 | 机制 | 典型体积 / 频率 |
|---|---|---|---|
| 绘制与状态命令 | 主 → 渲染 | `CommandBuffer` 平缓冲，`[8B 头 + 8B 填充 + 16B 对齐 payload]`（`CommandBuffer.h:51-65`） | 每条 32~64B，每帧数百至数千条 |
| VBO / UBO / SSBO 上传数据 | 主 → 渲染 | `shared_ptr` 随命令转移，fence 后回池（`RecyclePool.h`，互斥） | 实例数据每帧数十 KB |
| 像素上传 | 主 → 渲染 | `Texture` 路径用 `cpuPixelOwner` 转移所有权（零拷贝，`Texture.cpp:318-319`）；**字形图集路径 memcpy 进池缓冲**（`RenderDeviceProxy.cpp:474-479, 494-499`） | **每条命令最大 4~16MB**（见 4.2） |
| 句柄分配 | 主（原子自增）/ 渲染（commit、destroy、get） | `std::atomic<uint32_t>` + 按 id 索引的指针数组 | 每次创建资源 1 次 |
| 回收信号 | 渲染 → 主 | fence 完成后 `release` 回池，主线程 `acquire` | 每帧几次 |
| 同步往返 | 主 ⇄ 渲染 | `std::promise` + `submitCurrentBufferAndAdvance()` | 仅启动期能力探测、窗口重建前同步 |
| OES 用完回调 | 渲染 → 应用 | fence 后在渲染线程回调（`GpuTypes.h:94-98` 已声明须线程安全） | 每帧 |

### 2.3 句柄体系现状

```text
前端对象 ──持 4 字节 HwXXX──▶ ResourceRegistry（GLRenderDevice 成员，仅渲染线程读写表）
   createXxxSync(): 原子自增取 id（前端线程）
   Cmd_CreateXxx  : new GlXxx + commit（渲染线程）
   Cmd_UseXxx     : get(id) → 越界/空槽返回 nullptr，调用方静默跳过
   Cmd_DeleteXxx  : delete GlXxx，槽位置空（不回收 id）
```

---

## 3. 稳态热路径：实测无瓶颈

本机 clang `-O2` 微基准（仅看量级）：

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
3. **命令编码不是成本项**，带字符串的 uniform 命令是其中最贵的一类，路线图 R-2（location 缓存 +
   payload 改整数 id）落地后可回到平凡命令量级，属于顺手收益。

---

## 4. 多线程交互的问题（按严重度）

### 4.1 P0：关停顺序

**真实顺序**【实测，单线程与多线程模式一致；③ 中 `tryRecycleAll` 一行为代码走读】：

```text
① Engine::render() 末尾 Platform::terminate()
     → glfwDestroyWindow + glfwTerminate（WGLWindow.cpp:163-165）   ← GL 上下文在此销毁
② ~Engine：m_platform.reset()（Engine.cpp:140）                      ← 实际不销毁平台（见 S2）
③ GlobalObject::destroy()（Engine.cpp:143）
     → stopRenderThread：join 渲染线程
     → tryRecycleAll()：最后一帧的 fence 仍在待回收队列里，主线程调用 glClientWaitSync / glDeleteSync（无当前上下文）
     → ~ResourceRegistry：直接 glDelete* 全部残留对象（无当前上下文）
④ GLRenderDevice 释放对 Platform 的引用 → ~Platform → 窗口 → Scene2D UI 树
     → ~Texture / ~VertexArray …：此时 getRenderingThread() 已为空，判空跳过
```

三个独立的事实：

**S1 渲染线程还在执行最后一帧时，上下文已被销毁。** 在 `WGLWindow::terminate` 入口冻结全部线程，
渲染线程的调用栈是：

```text
GLRenderDevice::waitFence (fence=0x1, timeoutNs=50000000)   GLRenderDevice.cpp:1070
GLRenderDevice::updateSSBO                                  GLRenderDevice.cpp:1016
RenderDeviceProxy::executeFrame                             RenderDeviceProxy.cpp:1281
RenderDeviceProxy::runCommand                               RenderDeviceProxy.cpp:1032
```

同一轮里，第 30 帧（最后一帧）的 `GLRenderDevice::present`（即 `glfwSwapBuffers`）命中在
`WGLWindow::terminate` **之后**——渲染线程对一个已销毁的窗口做了 present。【代码】原因：
`Engine::render()` 提交最后一帧后直接调 `Platform::terminate()`（`Engine.cpp:370`），中间没有
`syncRenderThread()`；join 只发生在 `~Engine → GlobalObject::destroy()`。QNX 路径同型：
`EGLWindow::terminate()` 先排队 `makeCurrent(nullptr)` 就立刻 `eglDestroySurface`（`EGLWindow.cpp:213-215`），
而 `recreate()` 是先 `syncRenderThread()` 再销毁（`EGLWindow.cpp:55-57`）——正确做法已经存在，只是
`terminate()` 没有用。

**S2 `~Engine` 注释里的销毁顺序并未发生。**【代码】`GLRenderDevice` 持有 `PlatformSharedPtr m_platform`
（`GLRenderDevice.h:213`，由 `RenderDeviceProxyBase.cpp:16` 传入），所以 `Engine.cpp:140` 的
`m_platform.reset()` 只减一次引用，日志 `ENGINE_DTOR: platform done` 具有误导性。【实测】事件顺序为
`~Engine → GlobalObject::destroy → stopRenderThread → ~ResourceRegistry → ~WGLPlatform → ~VertexArray`，
即**平台与 UI 树在设备之后才析构**，与 `Engine.cpp:129-131` 注释"平台窗口必须先于 GlobalObject::destroy"相反。

**S3 关停阶段没有任何删除命令被命令流执行。**【实测】join 时写槽为 0 字节；随后
`~ResourceRegistry` 在上下文已销毁的状态下删除残留对象（最小场景 2 纹理 / 2 VBO / 2 program，
真实 UI 即应用的全部 GPU 对象）。这违反 `ARCHITECTURE.md` 的不变量 3 与 12.4 规则 4，目前能正常退出
依赖两点运气：驱动容忍无上下文的 `glDelete*`，以及各包装类析构里的判空防护——正是生命周期文档
指出的"违规被静默化"。

**建议**分两步，都是生命周期文档关停协议的前置条件：

1. **止血（约 3 行）**：各平台 `terminate()` 开头调用 `RENDERINGTHREAD->syncRenderThread()`，与
   `EGLWindow::recreate()` 对齐。消除 S1；`syncRenderThread` 已有溢出保护（`RenderDeviceProxy.cpp:569-575`）。
2. **协议**：按"冲刷 → 停线程 → 把上下文交还主线程 → 拆 UI 树（删除命令在主线程直执行）→ 设备 →
   上下文"重排 `~Engine`。为此需要把 `GLRenderDevice` 对 Platform 的强引用降为弱引用或只保存所需数据
   （`getRequestedSamples()`、EGL display/context），否则 `m_platform.reset()` 永远不生效。
   顺序理顺后，生命周期文档方案 A 的 audit（阶段 4）才有意义：残留计数应恒为 0。

**验收缺口**：【代码】`DebugDemo.cpp:76`、`BackblurDemo.cpp:260`、`MultiScreenDemo.cpp:37`、
`TextDemo.cpp:47` 都把 `multithread` 写死为 `false`，无头验收只走单线程路径，S1 完全没有自动化覆盖。

### 4.2 P1：字形图集整图上传（路线图 T-1 的实测增量）

【代码】`FontTexture::FlushToGPU` 上传**整张图集**（`FontTexture.cpp:60`），而每个引入新字形的 Label
排版都会触发一次（`MRLabel.cpp:321 → DynamicFont::FlushPendingUploads`）。CPU 侧的"脏区增量"只体现在
`UpdateRegion` 写入 CPU 缓冲，GPU 上传没有增量。【实测】20 个文案互不重复的 Label：

| 项 | 实测 |
|---|---|
| 新生成字形 | 68 个，分布在 9 个 Label |
| 首次部署 `updateTexture2D` | 1 次，1024×1024 RGBA = 4MiB |
| 后续 `updateSubTexture2D` | 9 次，每次 1024×1024 = 4MiB |
| **上传总量** | **40MiB**，而实际新增字形数据约 1MiB |
| 多线程模式的额外成本 | 主线程再 memcpy 40MiB 进池缓冲（`RenderDeviceProxy.cpp:474-479, 494-499`），单线程模式没有这笔 |

这是引擎里**单条命令体积最大**的主线程→渲染线程数据：一条命令 4MiB（2048² 图集时 16MiB），
比普通命令大五个数量级。新字符首现的页面（首屏、换页、动态文案）里，每个引入新字形的 Label 都付一次整图代价。
改脏矩形后每条命令回到 KB 级，多线程下的那次 memcpy 随之可忽略。建议把 T-1 的优先级提到 R 系列之前——
它是唯一会随 UI 文本量线性放大的跨线程数据量。

### 4.3 P1：命令缓冲默认容量与分配方式（S-3 的实测增量）

【代码】`commandBufferCapacity` 已可配置，但默认仍是每槽 16MB、3 槽共 48MB（`CommandBuffer.h:46`），
构造期 `std::vector<uint8_t>(capacity)` 值初始化（`CommandBuffer.h:70-71`）。【实测】3×16MB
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

| # | 问题 | 位置 | 说明与建议 |
|---|---|---|---|
| 1 | `m_quit` 是跨线程读写的普通 `bool` | 声明 `RenderDeviceProxyBase.h:53`；写 `RenderDeviceProxyBase.cpp:26`；读 `RenderDeviceProxy.cpp:1026,1029` | 形式上是数据竞争（UB），x86/ARM 上实际无害。改 `std::atomic<bool>`，一行 |
| 2 | 同步往返没有溢出保护 | `RenderDeviceProxy.cpp:555-563`（`checkSSBOSupport`）、`581-591`（`reflectSSBOBlock`） | 命令被丢弃时 promise 永不兑现，`result.get()` 永久阻塞。`syncRenderThread` 已有丢弃检测（`:569-575`），其余两处照做。实际风险低：`checkSSBOSupport` 只在缓冲为空的启动期调用 |
| 3 | 多线程下纹理格式查询恒返回 `true` | `RenderDeviceProxy.cpp:458-462` | Basis/KTX2 据此选择压缩格式（`BasisTextureLoader.cpp:86-90`）。单线程会真实查询并可能回退到非压缩格式，两种模式结果可以不同（与不变量 14 相悖）。建议启动时在渲染线程查一次并缓存 |
| 4 | GLTF 异步解析线程是 detached | `GLTFLoader.cpp:32-36` | 进程退出时线程可能仍在解析并访问已析构的静态对象。改可 join 的线程或小型加载线程池 |
| 5 | `CommandBuffer` 析构不调用 `clear()` | `CommandBuffer.h`（无析构函数） | 已提交未 `clear()` 的槽里，非平凡 payload 的析构函数不会执行（关停时少量泄漏，仅影响泄漏检测）。加 `~CommandBuffer() { clear(); }` |
| 6 | `ShaderStorageBuffer` 没有删除路径 | `ShaderStorageBuffer.cpp:15`（只创建） | SSBO 只在设备销毁时回收。批对象走池复用，当前有界；应补进生命周期文档的释放点清单 |
| 7 | 线程没有名字与优先级 | 全仓无 `pthread_setname_np` / `SetThreadDescription` | 车机上用 `slay`/`hogs`/tracing 定位时无法区分；QNX 自适应分区需要按线程设优先级。Filament 也给服务线程命名（`backend/src/Driver.cpp:67`） |
| 8 | 无调用方的遗留代码 | `src/renderer/resource/RingBuffer.*`、`src/core/Thread.*`、`reflectSSBOBlock` 的命令与接口、`DynamicFont::UploadBitmapToTexture`、`RenderDeviceProxyBase` 的 `m_waitSem[3]` / `waitForPresent` / `signalPresent` / `isCreateResInBlockMode`（对应的 `m_returnResImmediately` 恒为 `false`） | RingBuffer 自带互斥锁与原子量，容易被误认为在用。建议删除，减少"看起来有多条同步路径"的误读 |

### 4.5 P2：帧深度与输入延迟（R-7 第 3 条的补充）

【代码】`m_freeSlotsSem` 预置 `kRingSize - 1 = 2`（`RenderDeviceProxy.cpp:330-331`），主线程可以领先
渲染线程 2 帧。在不限帧（`targetFPS = 0`，缺省）且 present 受垂直同步约束时，主线程远快于渲染线程，
稳态下环总是满的：手指位置进入命令流后要等前面两帧画完才上屏，**持续交互（拖动列表、跟手动画）
期间额外 2 帧延迟**，60Hz 下约 33ms。按需渲染门控不能消除它——动画本身就是持续的渲染请求。

- 环深 3 对**吞吐**没有贡献（渲染线程受垂直同步限制，主线程再快也不会更快），贡献的只是主/渲染线程
  帧耗时抖动时的平滑。
- **零成本做法**：环深不动，只把 `m_freeSlotsSem` 的预置数做成配置（1 = 领先 1 帧，2 = 现状）。
  `submitCurrentBufferAndAdvance()` 先拿到空槽再 `clear()` 下一槽（`RenderDeviceProxy.cpp:912-919`），
  预置 1 时写槽始终是渲染线程正在执行的槽的后一槽，时序仍然安全。
- 建议默认 1，把 2 留给"帧耗时极不均匀"的场景；落地前在目标板上量一次拖动跟手性，这属于交互取舍，
  本文只给出机制与成本。

### 4.6 评估过但不建议做的

| 方向 | 不做的原因 |
|---|---|
| 主线程直接写 SSBO 持久映射环，省掉一次 staging memcpy | 省的是每帧数十 KB 的一次 memcpy（微秒级），代价是把"段安全可写"的 fence 等待从渲染线程搬到主线程，引入新的跨线程同步点。等 profiling 指向它再说 |
| 多生产者编码、无锁回收池、换 condvar 以外的信号量实现 | 第 3 节实测这些环节合计不到帧预算的 0.1% |
| 换句柄映射方式（地址编码 arena 等） | 见第 5 节 |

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
| 退出审计 | 无 | **析构时报告泄漏数** | 清理泄漏资源并打印；溢出表非空时报告 |
| 与前端的关系 | 包装类直接持句柄 | 前端经 RID 引用服务器对象 | 前端是指针对象，Handle 只在后端命令流内使用 |

三点观察：

1. **MorrowUI 的整体形态更接近 Godot**（前端持句柄、后端一张表、命令队列），而不是 Filament
   （前端对象 + 后端句柄两层）。对一个 GL 单后端的轻量引擎，这层已经足够薄。
2. **两阶段创建与 Filament 同构**：Filament 也是在前端线程 `createXxxS()` 取句柄、把真正的创建排到
   驱动线程（`CommandStream.h:230-239` 的 `DECL_DRIVER_API_RETURN`、`OpenGLDriver.cpp:668-804`）。
   MorrowUI 的 `createXxxSync` + `Cmd_CreateXxx` 是同一个结构，而且前端侧用原子量替代了互斥锁。
3. **Filament 的复杂度服务于 MorrowUI 没有的需求**：多后端（Vulkan/Metal 对象更大）、调试 tag、
   arena 溢出到堆的慢路径。MorrowUI 的 GL 对象只是 GLuint 名字的轻量包装，桌面构建下
   `GlProgram` 4 字节、`GlVBO` / `GlUBO` 24 字节、`GlSSBO` 最大 72 字节（QNX 上 `GlTexture2D`
   另带 EGLImage 映射表，约 80 字节），见 `GlResourceObjects.h`。

### 5.2 性能：够用

见第 3 节实测：现状查表与 Godot RID 式查表都在 1~2 ns，差异在噪声内。对象内联带来的局部性收益
在本基准里也没有体现。**映射方式不是优化点。**

### 5.3 真正的缺口

| # | 缺口 | 位置 | 后果 |
|---|---|---|---|
| 1 | 槽位只增不减 | `allocate*` 恒 `fetch_add`（`ResourceRegistry.cpp:23-45`），`destroy*` 只置空（`:85-119`） | 每销毁一个资源永久留下 8 字节空槽。按控件增删驱动的长时运行 HMI（列表虚拟化、换页）内存只增不减；量级小，但对需要连续运行数周的车机属于应当消除的增长项 |
| 2 | 失效句柄无诊断 | `get*` 越界或空槽返回 `nullptr`（`ResourceRegistry.cpp:125-153`），调用方静默 `return` | "用了已删除的句柄"表现为元素凭空消失，无任何日志 |
| 3 | `MORROW_HANDLE_GENERATION_CHECK` 不可用 | `ResourceHandle.h:18-28,34` | 宏打开后句柄变成 8 字节且带填充，`operator==` 与 `Hash` 只比较 `id`，注册表也不校验；而该宏位于公共头，各编译单元取值不一致即 ABI 错位。句柄重构文档"后续打开即可"的结论不成立 |
| 4 | 关停无法审计 | `~ResourceRegistry` 直接 `delete` 全部（`ResourceRegistry.cpp:9-17`），且要求当前线程持有 GL 上下文 | 泄漏不可见；结合 4.1 S3，该析构函数当前总是在无上下文状态下执行 |

这些缺口之间的关联：**只要引入槽位复用，generation 校验就从可选变为必需**；而只要做 generation，
第 3 项的伪预留就必须一并修掉。所以建议作为一个整体改造。

### 5.4 建议：借 Godot RID，做最小改造

目标：槽位有界、失效可测、关停可审计；句柄仍是 4 字节，公共 ABI 不变，调用方不动。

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
使用）与跨引擎残留。`get*` 发现索引有效但 generation 不符时返回空指针并输出日志（调试构建断言），
`destroy*` 对重复删除同样处理。

**退出审计**：在 `~ResourceRegistry` 删除之前按类型统计存活数并输出；配合 4.1 的关停协议，残留数应
恒为 0，可直接作为生命周期文档 audit 阶段的实现。

**跨引擎残留**：新引擎的注册表 generation 从 1 重新开始，旧句柄可能与新句柄重合。若将来支持同进程
重建引擎（生命周期文档决策点 1），generation 的高位编入进程级递增的引擎纪元即可；若明确禁止重建，
保持现状加确定性报错即可。

改动量：`ResourceHandle.h`、`ResourceRegistry.h/.cpp` 三个文件，约 150 行，无公共 API 变更。
与既有文档的关系：相当于把生命周期文档方案 B 中"generation 校验"的部分单独拆出来，以远小于 B 的
改动量落地；方案 B 的"设备统一所有权"仍然不必做。

### 5.5 不建议照搬的 Filament 做法

| 做法 | 不借的原因 |
|---|---|
| 句柄即地址的 arena 分配器 | 为"省一次查表"引入 3 个尺寸桶、arena 溢出慢路径与一把互斥锁；而查表实测只有 1~2 ns |
| arena 带互斥锁 | MorrowUI 前端分配用原子自增，更符合"高频路径避免全局锁"（不变量 10） |
| 预留 arena | MorrowUI 的表空表起步，启动更轻 |
| 命令头存函数指针 | 现有对比文档已评估：当前命令规模下 `switch` 足够 |
| 前端对象 / 后端句柄两层 | MorrowUI 包装类直接持句柄，少一层间接 |

值得借的只有**思想**：失效检测、退出审计、按需触碰页面的缓冲（4.3）。

### 5.6 对多平台目标的影响

句柄、注册表、命令流、回收池全部是纯 C++ / STL，没有平台相关代码，Android（EGL ES，与 QNX 路径同型）
不需要为它们做任何改动。Android 真正带来的是平台层要求：surface 销毁/重建事件从 UI 线程到达时，
必须先同步渲染线程——`Window::recreate()` + `syncRenderThread()`（`EGLWindow.cpp:48-64`）已经是这个
形态；以及 `wakeEventLoop()` 需要有实际实现（QNX 已有，基础类是空操作，`Platform.cpp:56-57`）。
4.1 的关停顺序在 Android 上同样是前置条件：`ANativeWindow` 的释放不能早于在途帧。

---

## 6. 启动与关停实测（桌面，RelWithDebInfo）

探针场景：10 张图片跑 30 帧（另用 20 个 Label 的场景交叉验证）。数值只代表本机，用来看结构占比：

| 阶段 | 实测 | 说明 |
|---|---|---|
| `glfwInit` | 10~48 ms | 独立基准 |
| 创建窗口 + GL 上下文 | **112~1064 ms** | 独立基准；波动极大，是桌面上启动的最大单项，完全串行且由驱动决定 |
| `RenderDeviceProxy` 构造 | 12~16 ms（原生微基准）；gdb 下 38~45 ms | 几乎全部是 4.3 的 48MB 清零 |
| `checkSSBOSupport` 同步往返 | 1~2.5 ms（gdb 下） | 已可用 `ssboSupportPreset` 跳过 |
| `FontManager::initialize` | 4~6 ms（gdb 下） | 已是异步预读 |
| **`Engine` 构造合计** | **0.7~1.5 s** | 其中上下文创建占绝大部分 |
| 构造结束 → 首帧提交 | **90~145 ms** | 字形 SDF 生成、shader 编译、纹理解码、首帧构建 |
| `render()` 收尾（销毁窗口） | 87~208 ms | 单线程模式反而更慢（136~208 ms）：主线程要等最后一帧的 GL 工作 |
| `~Engine` | 18~20 ms | — |

两点结论：

- 引擎自身可控的启动成本在桌面约 110~200 ms，其中命令缓冲清零占 12~16 ms，可以直接省掉。
- 上下文创建（桌面 0.1~1.0 s；路线图记载 QNX 为几十到几百 ms）与字体/纹理/shader 的 CPU 准备
  完全串行。路线图 S-6（启动任务并行化时间线）仍是启动方向上最大的结构杠杆，本文的实测只是给了
  它一个桌面侧的量化依据。

---

## 7. 附带发现：GL 状态缓存的纹理单元缓存会采错纹理

与线程无关，两种模式都存在，但在排查渲染异常时很容易被误判成线程问题，一并记录。

【代码】`GLStateCache::currentTextures[]` 记录各单元上次绑定的句柄，`useTexture2D` 命中即跳过
`glBindTexture`（`GLRenderDevice.cpp:343-344`）。但三处直接 `glBindTexture` 的路径不更新缓存：
`upLoadTexture`（`:396-397`）、`updateSubTexture2D`（`:378-379`）、`createRenderTargetRender`
（`:1111,1117`）。`invalidate()`（`GLRenderDevice.h:196-208`）全仓没有调用方。

【实测】场景：一张图片（纹理 T），第 2 帧显示一个带新字形的 Label。第 2 帧的轨迹：

```text
UPLOAD upLoadTexture: direct glBindTexture(2) on unit 0, cache not updated   ← 字形图集绑到单元 0
useTexture2D index=0 handle=1 cache=1 -> HIT(skip bind)                        ← 图片的 draw 被缓存命中跳过
    real GL_TEXTURE_BINDING_2D on active unit = 2 ; object of handle=1 is GL name 1
```

图片这一批实际采样的是字形图集。触发条件：一次上传或 RT 创建之后，同一单元上最先用到的纹理恰好等于
上传前缓存的那个。日常表现为**新文案出现或离屏 RT 创建的那一帧，某个元素闪一下错误纹理或黑块**，
下一批缓存未命中后自愈，所以不易被归因。

修复：三处直绑之后把对应单元的缓存项置为空句柄（或统一经一个会更新缓存的内部绑定函数）。
`createRenderTargetRender` 末尾的 `glBindTexture(GL_TEXTURE_2D, 0)` 作用在"当前激活单元"上，
需要同时记录当前激活单元编号。

---

## 8. 建议路线

| 序 | 项 | 优先级 | 改动量 | 验收 |
|---|---|---|---|---|
| 1 | 关停止血：`terminate()` 先 `syncRenderThread()` | **P0** | 3 个平台文件各 1 行 | 多线程模式下 `--frames N` 退出，gdb 确认 `present` 先于 `WGLWindow::terminate` |
| 2 | 状态缓存同步（第 7 节） | P0（正确性） | `GLRenderDevice.cpp` 3 处 | 附录 B 的缓存探针轨迹不再出现 `HIT` 与真实绑定不一致 |
| 3 | `m_quit` 改原子量；同步往返补溢出保护；`~CommandBuffer` 调 `clear()` | P2 | 约 10 行 | 现有验收 |
| 4 | 字形图集脏矩形上传（T-1） | **P1** | `FontTexture` 记录脏矩形 | 同一 20 Label 场景上传量从 40MiB 降到 MB 级以下 |
| 5 | 命令缓冲：默认 1~2MB + 不清零分配 + 高水位统计（S-3 增量） | P1 | `CommandBuffer.h`、默认值 | 默认配置启动少 12~16 ms；常驻从 48MB 降到 3~6MB；溢出诊断不回退 |
| 6 | `ResourceRegistry` 槽位复用 + generation + 退出审计（5.4） | P2 | 3 个文件约 150 行 | 创建/销毁 10 万次后表长有界；使用失效句柄有日志；关停审计为 0 |
| 7 | 关停协议：重排 `~Engine`，降设备对 Platform 的引用（4.1 第 2 步） | P1（依赖 1、6） | `Engine.cpp`、`GLRenderDevice` | 关停审计恒为 0；生命周期文档附录 A 的重建探针可用 |
| 8 | 帧深度配置化，默认领先 1 帧（4.5） | P2 | 1 个配置项 | 目标板拖动跟手性对比 |
| 9 | 验收补多线程模式；线程命名；`isTextureFormatSupported` 启动期缓存；GLTF 线程可 join；删遗留代码 | P2 | 零散 | — |

1、2、3 相互独立，可以先行；6 是 7 的前置；4、5 与关停无关，可并行。

---

## 9. 待评审决策点

1. 关停是否先合入第 1 项止血，再单独做第 7 项协议？
2. `commandBufferCapacity` 的默认值取多少（1MB 还是 2MB）？是否接受"不清零分配"改变溢出时的
   内存内容（溢出路径本就不读取未写入区域）？
3. 帧深度默认 1 还是保持 2？
4. 5.4 的注册表改造是单独实施，还是并入生命周期文档方案 B 一并评审？
5. 无头验收是否增加一轮多线程模式（需要给 DebugDemo 加开关，当前写死单线程）？
6. 是否支持同进程重建引擎（沿用生命周期文档决策点 1）？决定 5.4 里跨引擎残留的处理方式。

---

## 附录 A：关停取证

探针在作用域内持有全部场景引用，离开作用域后再析构引擎（与 `main()` 局部变量逆序析构一致）。
gdb 断点事件按发生顺序（多线程模式，单线程模式除无渲染线程事件外相同）：

```text
submit ×31（最后一帧已提交）
[渲染线程] 仍在 executeFrame 内（见 4.1 S1 的调用栈）
main: WGLWindow::terminate -> glfwDestroyWindow + glfwTerminate
main: ~Engine begin
main: GlobalObject::destroy
main: stopRenderThread (join)          写槽 0 字节；另两槽为已执行帧的残留内容
main: ~ResourceRegistry                textures 2 / vbos 2 / programs 2 个存活对象，上下文已销毁
main: ~WGLPlatform → ~VertexArray ×2   包装类析构，判空跳过
```

多次运行顺序一致，单线程模式除没有渲染线程事件外相同；进程在这台机器上退出码为 0，说明问题是潜伏的而非必现的。

## 附录 B：复现方法

独立探针链接引擎静态库（与生命周期文档附录 A 相同做法），要点：

```cpp
// 关停顺序探针（多线程模式跑 30 帧后正常析构）
EngineOptions options;                 // multithread 缺省即 true
options.maxFrames = 30; options.targetFPS = 0; options.sceneDumpTriggerEnabled = false;
EngineSharedPtr engine = std::make_shared<Engine>(options);
{
    auto scene = engine->getWindow()->scene2D();   // 场景引用都在此作用域内
    /* 10 个 MRImage + 1 个 MRLabel */
    engine->render();
}
engine.reset();
```

| 实验 | 做法 |
|---|---|
| S1 调用栈 | `break morrow::WGLWindow::terminate`，命中后 `thread apply all bt` |
| 析构顺序 | 在 `~Engine`、`GlobalObject::destroy`、`stopRenderThread`、`~ResourceRegistry`、`~WGLPlatform`、`~VertexArray` 上设断点记录顺序 |
| 字形上传量 | `break morrow::RenderDeviceProxy::updateSubTexture2D` / `updateTexture2D`，打印 `width`、`height` 并计数 |
| 状态缓存轨迹 | `break morrow::GLRenderDevice::useTexture2D`，比较 `texture.id` 与 `m_stateCache.currentTextures[index].id`；命中时在 inferior 内调用 `glGetIntegerv(GL_TEXTURE_BINDING_2D, …)` 读真实绑定 |

注意事项：

- 需要带 DWARF 的构建才能打印参数；当前 `build-win` 的 C++ 对象没有调试信息
  （`CMakeLists.txt:56-58, 64-65` 只给 C 加了 `-g -O0`，与文件头"Debug → -g -O0"的注释不一致）。
  私有构建加 `-DCMAKE_CXX_FLAGS_DEBUG=-g` 即可。
- **不要在 gdb 下给启动计时**：Intel 驱动创建上下文时启动约 25 个线程，每个都触发调试事件，
  构造函数会被放大到几十秒。启动与关停耗时用探针内的单调时钟直接量。
- `build-win` 里的 `libmorrow.a` 构建于 12-03，早于 `b75de0e` 往 `EngineOptions` 加入 `targetFPS`；
  用当前头文件链接它会 ABI 错位（表现为把未初始化内存当成 `extraWindowInfos`）。链接探针前先重建。

## 附录 C：与 `ARCHITECTURE.md` 既有表述的差异

供下次修订架构文档时参考，本文未改动它。

| 位置 | 现有表述 | 实际情况 |
|---|---|---|
| 不变量 3、§12.4 规则 4 | GL 只在持有上下文的线程执行；GPU wrapper 删除必须经渲染命令进入上下文线程 | 关停阶段不成立：上下文先销毁，删除由 `~ResourceRegistry` 在主线程直执行（4.1） |
| §8.5 | 多线程模式下删除操作编码为命令，由渲染线程按序执行 | 运行期成立；关停阶段没有删除命令被排队或执行 |
| §6.5 | 脏区增量上传（FontTexture） | CPU 侧增量，GPU 侧每次整图（4.2） |
| §9.3 | CommandBuffer 的约束清单 | 缺一条：析构应释放已登记的 payload |
| §8.1 | `ResourceRegistry` 只是句柄映射表 | 属实；但槽位不回收、无失效检测，且析构函数承担了"兜底删除"职责（5.3） |
