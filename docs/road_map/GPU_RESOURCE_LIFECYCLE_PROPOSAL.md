# GPU 资源生命周期治理方案（资源域 + 关停协议）

> **状态**：方案 A 第 1、2 步已实施（2026-12-08，实施记录见 §9）。本文保留
> 设计与盘点内容作背景，实施细节以代码与 §9 为准。
> **日期**：2026-12-04。现状盘点与行号以当日 `dev`（db69f99）工作区为准。
> **修订**：2026-12-08 评审修订（HEAD 3ac99a8）：1.1 补充 `StaticAtlasManager`
> 等遗漏的进程级持有者；方案 C 由"长期方向 / 根治"降级为可选重构（对照 Godot，
> 见 5.1）；决策点 1 给出建议，第 2 步与附录 A 的验收随之调整。
> **决策与实施（2026-12-08）**：宿主确认 MorrowUI 按运行时形态交付——同进程
> 重建禁止（重建即新进程），QNX 侧仅 surface 重建、GL 上下文不重建。据此实施
> 方案 A 全部两步（决策点 1 = 明确禁止）。方案 B 评估结论：其"设备拥有对象 /
> 前端持句柄 / 设备销毁统一回收"已随句柄重构与本次兜底回收成立，剩余增量
> （generation 校验、显式 destroy 模型）在"禁止重建 + 句柄 ID 单调不复用"
> 决策下无可捕获的故障模式，**评审确认维持不实施**（决策点 5 关闭；若未来
> 改为支持同进程重建或句柄引入 ID 复用，需重新评估）。
> **背景**：`BackblurDemo --frames` 跑完渲染循环后进程以段错误退出，db69f99 以
> `~Texture` 销毁顺序防护止血。但防护式修补只是把"违规析构即崩溃"变成"违规析构
> 静默跳过"：同类隐患仍散布在其他资源类里，且暴露出更深一层的问题——引擎销毁后
> 同进程重建必崩。本文盘点 GPU 资源生命周期的现状，给出三个层次的治理方案与推荐
> 路径。
> **关联文档**：[RESOURCE_HANDLE_REFACTOR.md](RESOURCE_HANDLE_REFACTOR.md)（Hw
> 句柄体系，方案已确认待实施）、[ARCHITECTURE.md](../ARCHITECTURE.md)

---

## 0. 结论速览

- 问题有三层：**释放出口分散**（7 处释放点各自通过全局宏取设备）、**关停靠约定**
  （顺序写在 `~Engine` 的注释里，无协议、无校验）、**进程级缓存持有 GPU 对象**
  （静态缺省纹理、批次池与静态图集单例）。
- db69f99 的 `~Texture` 防护与既有的 `~VertexArray` 防护同型：只能兜住"活得太久"，
  ① 其余 5 处释放点仍无防护；② 违规被静默化，无诊断；③ 每新增一种资源类都要手写
  一遍。
- 已实测：**引擎销毁后同进程重建必崩**（第 2 个引擎构造在 `Engine.cpp:60` 解引用
  已销毁的 `FontManager`）。即便不做全面治理，"支持还是禁止重建"也需先定论。
- 三个方案：**A 资源域 + 关停协议**（推荐，中改动量，可分两步落地）、**B 设备统一
  所有权 + generation 校验**（A 之后的可选演进，大改动量）、**C 去单例**（可选
  重构：降低全局查询与分层耦合，**不解决生命周期问题**，仅随其他改动顺带推进）。
- 推荐先实施 A 的第 1 步（资源域 + 迁移释放点 + 关停审计）：改动小、顺带补齐
  5 处无防护隐患、把 db69f99 的过渡防护替换掉。
- 参考实现对照（5.1）：Godot 全量保留全局单例，靠显式关停顺序、自带 generation
  的句柄与退出泄漏审计解决同类问题——对应 A + B，而非 C。
- 决策点 1 建议"同进程重建"定为**明确禁止**（重建时报确定性错误）；确有宿主
  需求再升级为支持，届时跨引擎句柄检测须随第 2 步落地，不能留作可选演进。

---

## 1. 现状盘点

### 1.1 服务与单例

进程级访问点均以函数级 static 存活到进程退出（`include/morrow/utils/Singleton.h`
或类内手写 `getInstance`）。其中 **4 个单例 + 1 处函数级 static 持有 GPU 相关状态**：

| 单例 / 持有者 | 持有的 GPU 相关状态 | 关停方式 |
| --- | --- | --- |
| `GlobalObject`（`src/core/GlobalObject.h`） | `RenderingThread`（内含渲染线程与设备）、`TextureManager`、`FontManager`、`SSBOManager` | `destroy()` 依次 reset；**置空后无重建路径** |
| `BackdropBlurManager`（`src/ui/effects/BackdropBlurManager.h`） | 模糊链 RT/VBO、材质 | `destroy()` 由 `GlobalObject::destroy()` **按约定第一个调用**；之后可按需懒重建 |
| `RenderBatchPool`（`src/core/RenderBatchPool.h`） | 池内 `RenderBatch` 持 `VertexArray` / `ShaderStorageBuffer` | **`clear()` 全库无调用方，关停时不清** |
| `StaticAtlasManager`（`include/morrow/StaticAtlasManager.h`） | `AtlasEntry::texture`：惰性创建的共享纹理，单例是唯一强引用 | **无关停接口**；进程退出阶段才析构，当前仅靠 `~Texture` 防护不崩 |
| 静态缺省白纹理（`src/ui/elements/MRImage.cpp:16`，见 1.3） | `TextureSharedPtr` | 无（随进程退出才析构） |

不持有 GPU 对象的同类访问点：`Log`（`Singleton<Log>`）、`TweenManager`
（`include/morrow/helpers/Tween.h`，仅持 Tween）。

`~Engine`（`src/core/Engine.cpp:126`）按注释约定的顺序析构：窗口门面 → 调试覆盖层
→ 帧上下文 → 平台 → `GlobalObject::destroy()`。顺序正确性没有机制保证，新代码
只能靠读注释。

### 1.2 GPU 释放点清单

设备层之外的 GPU 对象删除调用共 6 处（7 个调用点）：

| 位置 | 资源 | 防护 |
| --- | --- | --- |
| `src/renderer/resource/VertexArray.cpp:28` | VBO | 有（`VertexArray.cpp:21` 注释"销毁顺序防护"，设备已拆则跳过） |
| `src/renderer/resource/Texture.cpp:70` | 纹理 | 有（db69f99，同型防护） |
| `src/renderer/resource/OffscreenRenderTarget.cpp:27,31` | RT + 纹理 | **无** |
| `src/renderer/PresentStage.cpp:122` | VBO | **无** |
| `src/ui/base/MeshRenderer3D.cpp:191` | VBO | **无** |
| `src/ui/effects/BackdropBlurManager.cpp:562,649` | VBO | **无**（靠 1.1 的调用顺序约定保平安） |

这些释放点共同的模式：析构（或 destroy）里经 `RENDERINGTHREAD` 宏
（`GlobalObject::getInstance().getRenderingThread()->getDevice()`，设备层之外约
125 处使用）拿设备再发删除。服务已关停时，这条链就是空指针解引用。

多线程模式下删除是排队命令（如 `RenderDeviceProxy::deleteTexture2D` 直通/入队两
分支），设备拆除前需要 `syncRenderThread()` 等在途删除执行完——该命令已随
`Window::recreate`（fa02bb2）进入设备接口，关停协议可直接复用。

### 1.3 进程级生命周期的 GPU 持有者

- **静态缺省白纹理**（`src/ui/elements/MRImage.cpp:16`）：函数级
  `static TextureSharedPtr`，存活到进程退出。它是 db69f99 修复前退出崩溃的直接
  肇事者：`GlobalObject::destroy()` 之后析构，`~Texture` 无防护地经全局服务删
  GPU 纹理、注销管理器。
- **`RenderBatchPool`**（`src/core/RenderBatchPool.cpp:28`）：池化的
  `RenderBatch` 持 `VertexArray` / `ShaderStorageBuffer`，单例存活到进程退出。
  BackblurDemo 正常退出日志尾部的 6 条 `VA_DTOR: renderingThread=0` 即池内对象
  在进程退出阶段析构的证据——当前只因 `~VertexArray` 恰好有防护才没崩。
- **`StaticAtlasManager`**（`src/core/StaticAtlasManager.cpp:94`）：已注册图集的
  共享纹理由单例强持有，无关停接口，同样存活到进程退出——与白纹理同型，当前
  只因 `~Texture` 的防护才没崩。

### 1.4 句柄体系

`include/morrow/ResourceHandle.h` 已是整数句柄（`HwTexture2D` 等），并预留
generation 字段防句柄复用（ABA），但 `MORROW_HANDLE_GENERATION_CHECK`
（`ResourceHandle.h:19`）从未启用，跨引擎残留的旧句柄无法被识别。

### 1.5 已实测的两种故障形态

1. **退出崩溃**：`BackblurDemo --frames 30 --report-json`，db69f99 之前连续
   3/3 次以 139（段错误）退出；修复后 5/5 次退出 0，15 组验收全过。旧示例此前
   不崩的原因是帧统计事件槽捕获了 `engine` 形成引用环，引擎从不析构——问题被
   泄漏掩盖，不是不存在。
2. **同进程重建崩溃**：探针程序连续创建两轮引擎（创建 → 放一个 `MRImage` →
   渲染 10 帧 → 正常析构 → 再来一轮）。第 1 轮渲染与析构正常；第 2 轮引擎构造
   在 `Engine.cpp:60` 解引用已被 `destroy()` 置空的 `FontManager`，段错误。
   即使绕过这一行，静态白纹理、批次池与静态图集里的旧句柄也会跨引擎残留：新设备
   的 `ResourceRegistry` 的 ID 计数从 1 重新开始（`ResourceRegistry.h` 的
   `m_next*Id{1}`），残留旧句柄会与新对象**撞号**——其析构发出的删除落到新引擎
   的活对象上，静默错乱。

---

## 2. 问题定义：防护式修补为什么不"完美"

db69f99 把 `~Texture` 改成"服务不在就跳过"，它与 `~VertexArray` 的既有防护同型，
共同的问题是：

1. **静默化**：生命周期违规（对象活得比设备久）从崩溃变成无日志的跳过——GPU
   对象没人回收这件事本身不可见；
2. **逐类手写**：每个资源类的析构都要重复"取全局服务 → 判空 → 发删除"的样板，
   1.2 表里 5 处无防护就是没写到的部分；
3. **不管重建**：防护只覆盖"关停后析构"，不覆盖"关停后再建"（1.5 的形态 2）；
4. **顺序仍是约定**：`BackdropBlurManager::destroy()` 必须第一个调用这类规则
   写在注释里，违反了没有反馈。

治理目标：GPU 对象的删除只有一个出口；关停是显式协议、可审计；进程级缓存不再
私持 GPU 对象；"同进程重建引擎"要么可用、要么明确禁止并留诊断。

---

## 3. 方案 A：GPUResourceDomain 单一出口 + 显式关停协议（推荐）

### 3.1 设计原则

- GPU 对象的释放只经一个入口，入口内部判断设备是否存活——判断逻辑写一次；
- 关停是分阶段协议，每阶段有可校验的后置条件，调试构建做审计；
- 进程级缓存收归引擎生命周期（或至少在关停协议里显式清空）；
- 不改变命令流：单线程直通、多线程入队的行为原样保留，资源域只收敛"谁发删除"。

### 3.2 GPUResourceDomain（资源域）

新增小对象（进程级，**不拥有任何 GPU 资源**，因此进程级存续是安全的）：

```cpp
// src/renderer/GPUResourceDomain.h（新增）
class GPUResourceDomain {
public:
    static GPUResourceDomain& current();

    void deleteTexture(HwTexture2D h);  // 设备在：转发设备；已关停：计数并丢弃
    void deleteVBO(HwVBO h);
    void deleteRenderTarget(HwRenderTarget h);
    // ……与设备接口一一对应

    uint32_t pendingDeleteCount() const; // close 后被丢弃的删除数（诊断）
    uint32_t liveObjectCount() const;    // 调试构建：登记/注销跟踪存活对象
    void close();                        // 设备析构后调用，此后 delete 均为空操作
};
```

各资源类析构不再碰 `GlobalObject`：

```cpp
Texture::~Texture() {
    if (m_textureHandle.isValid())
        GPUResourceDomain::current().deleteTexture(m_textureHandle);
}
```

资源域只转发与计数，不持资源、不起线程，函数级 static 的生存期覆盖 `main`，
规避静态析构顺序问题（`close()` 后语义固定为"计数并丢弃"，任何时点析构都安全）。

### 3.3 显式关停协议

`~Engine` 改为五阶段，每阶段有后置条件：

| 阶段 | 动作 | 后置条件 |
| --- | --- | --- |
| 1 | 停帧循环、停输入 | 主线程不再产生新的渲染命令 |
| 2 | 释放引擎持有的资源所有者：UI 树、`BatchManager`、模糊链、内建资源、批次池、静态图集纹理 | 这些对象全部析构，删除命令已入队 |
| 3 | `syncRenderThread()` | 在途删除命令全部执行完（GL 对象已删） |
| 4 | `audit()`（调试构建） | 资源域存活计数为 0；违规者逐个打印类型与标识（测试构建断言为 0） |
| 5 | 销毁设备与上下文 → `domain.close()` | 此后任何删除都是带计数的空操作 |

现状里 `BackdropBlurManager::destroy()` 必须最先调、`m_windowFacades` 必须先于
`GlobalObject::destroy()` 这类注释约定，落位为阶段 2 的固定步骤；1.2 表中 5 处
无防护释放点在迁移到资源域出口后自动获得 3.2 的判空语义。

### 3.4 进程级缓存收归引擎

- **静态白纹理**：从 `MRImage.cpp` 的函数级 static 改为 `TextureManager` 的
  内建资源（按引擎生命周期懒创建，引擎关停时随阶段 2 释放）；
- **`RenderBatchPool`**：关停协议阶段 2 调用 `clear()`（保留单例形态的最小改法），
  或改为 Engine 成员（属方案 C 的顺带推进）；
- **`StaticAtlasManager`**：关停协议阶段 2 释放已创建的图集纹理（新增释放接口；
  注册的像素数据与精灵表保留，下次 `getOrCreateTexture` 惰性重建）；
- **`GlobalObject` 的重建行为随决策点 1 定型**（1.5 形态 2 的构造解引用崩溃随此
  消除）：
  - 选"禁止"：`Engine` 构造检测到服务已 `destroy()` 即报确定性错误并终止启动，
    替代 `Engine.cpp:60` 的空指针解引用；
  - 选"支持"：补重建路径（`Engine` 构造时检测服务为空则重新 `make_shared`，或
    提供 `GlobalObject::ensureCreated()`），并须同时具备跨引擎句柄检测（见
    第 7 节）。

### 3.5 与 db69f99 的关系

`~Texture` / `~VertexArray` 的手写防护是过渡态：第 1 步迁移完成后，两处改为调
资源域出口，判空逻辑只存在于资源域一处。db69f99 提交本身保留（历史）。

### 3.6 改动面估算

新增 `GPUResourceDomain.h/.cpp`；迁移 1.2 的 6 处释放点；`~Engine` 五阶段化；
`MRImage` / `RenderBatchPool` / `StaticAtlasManager` / `GlobalObject` 四处小改。
约 11 个文件；除 `StaticAtlasManager` 新增一个释放接口（公共头只加不改，不变量
19）外无公共 API 变更（资源域是内部头，不进 `include/morrow/`）。

---

## 4. 方案 B：设备统一所有权 + generation 校验（可选演进）

把"前端包装类析构时发删除"整个取消：设备（`ResourceRegistry`）拥有全部 GPU
对象，前端只持句柄；对象不再用时调 `device->destroy(handle)`（显式、可在任意
线程排队），包装类析构**不发任何命令**；未显式销毁的句柄随设备销毁统一回收。
同时启用 `MORROW_HANDLE_GENERATION_CHECK`（`ResourceHandle.h:19` 已预留）：
句柄跨引擎复用时 generation 不匹配即报错，1.5 形态 2 的残留句柄从"静默错乱"
变成"确定性报错"。

- 收益：生命周期语义最干净（所有权唯一），跨引擎残留可检测；
- 代价：涉及设备层与命令编码，前端调用面大（与
  [RESOURCE_HANDLE_REFACTOR.md](RESOURCE_HANDLE_REFACTOR.md) 的范围高度重叠——
  该文档定句柄体系方向，本文提供生命周期视角，若实施建议合并设计）；
- 与方案 A 的关系：A 的资源域出口已把全部删除调用收敛到一处，B 实施时把资源域
  的"转发"替换为"设备销毁 + generation 校验"即可，调用方不动。A 是 B 的前置
  收敛步骤。
- 与决策点 1 的关系：B 整体是可选演进，但其中的 **generation 校验在决策点 1 选
  "支持"时是前置条件**——1.5 形态 2 的跨引擎句柄撞号只能靠它（或等价的"ID 段
  跨引擎不复用"）变成确定性报错，须随第 2 步落地，不能等 B 整体实施。

---

## 5. 方案 C：去单例（可选重构，不作为生命周期方案）

`GlobalObject` 并入 `Engine`（服务成为 Engine 成员），渲染器经上下文引用取服务，
`RENDERINGTHREAD` 宏逐步清理（设备层之外约 125 处）。

**定位修正**：初稿把"单例的静态生存期与引擎生存期的错位"视为 1.5 两种故障形态的
共同土壤，并把去单例列为"彻底解决"的长期方向。对照代码与 Godot 的实现（5.1），
该判断不成立：

- **形态 1（退出崩溃）与单例无关**：根因是 `MRImage.cpp:16` 的函数级 static
  白纹理——它是该纹理的唯一强引用（`TextureManager` 只持弱引用）。服务并入
  Engine 后该 static 依旧存活到进程退出，依旧比设备活得久；由 3.4 的缓存收归
  解决。
- **形态 2（同进程重建崩溃）不需要并入 Engine**：根因是 `GlobalObject::destroy()`
  置空后没有重建路径（`Engine.cpp:60` 解引用空指针），由 3.4 的重建 / 确定性
  报错解决。
- **全量去单例也仍需方案 A**：关停顺序与"设备已拆、析构才到"的判空仍然必须有。
  去单例只改变"怎么拿到设备"，不改变"析构时设备是否还在"。
- **初稿表 6.1 给 C 的两个"根治"只在全量转换时成立**：1.1 的 4 个 GPU 持有
  单例与函数级 static **全部**转为引擎生命周期才成立；只并入 `GlobalObject`
  时，其余持有者仍是进程级存活，两种访问方式并存。

C 的真实价值是降低全局查询与分层耦合：125 处宏调用分布在 UI、loader、fonts、
platform 各层（如 `MeshRenderer3D`、`BasisTextureLoader`、`EGLWindow`），方向上
与 `ARCHITECTURE.md` 4.2"上层通过 `RenderDevice` 接口提交 GPU 操作"、13 节
"高频渲染路径应优先通过明确参数、Window 上下文或 FrameState 获取依赖"一致。
这是可测试性与分层问题，不是生命周期问题；按 `ARCHITECTURE.md` 3.4"需求驱动
抽象"，不单独立项，只随其他改动顺带推进（如 3.4 的 `RenderBatchPool` 改 Engine
成员）。

### 5.1 参考实现对照：Godot

Godot（4.8-dev，提交 `c51ff06e88`）全量保留全局单例——仅 `servers/rendering`
目录就有 31 处 `singleton = this`，`RenderingServer`、`RenderingDevice` 与各级
Storage 均为单例。它对同类问题的处理（源码位置相对仓库根）：

| 维度 | Godot 做法 | MorrowUI 现状 | 对应方案 |
| --- | --- | --- | --- |
| 单例形态 | 堆对象 + 裸指针：构造时 `singleton = this`、析构置空（`core/config/engine.cpp`）；`Main::setup` 创建、`Main::cleanup` 删除（`main/main.cpp`）。静态存储期只有指针 | 函数级 static，`destroy()` 置空后无重建路径 | 3.4 |
| 释放出口 | 包装类析构直接经单例 `free_rid`，部分带 `ERR_FAIL_NULL`：报错后返回，不静默跳过（`scene/resources/curve_texture.cpp`） | 6 处释放点（7 个调用点）各自取设备，其中 2 处有防护且静默 | A |
| 句柄 | RID 为 64 位整数，高 32 位为 generation；过期句柄 `free` 时报错返回，不崩（`core/templates/rid_owner.h`） | generation 字段预留未启用 | B |
| 退出审计 | `~RID_Alloc` 打印 "N RID allocations of type 'X' were leaked at exit"（`core/templates/rid_owner.h`）；`ObjectDB::cleanup` 打印 "N ObjectDB instances leaked at exit"（`core/object/object.cpp`） | 无 | A 阶段 4 |
| 关停顺序 | 显式固定顺序：`Main::cleanup` 约 190 行；渲染服务 `finish()` 后删除（`main/main.cpp` 的 `finalize_display`、`servers/rendering/rendering_server_default.cpp` 的 `_finish`） | 写在 `~Engine` 注释里 | A 五阶段 |
| 同进程重建 | 不支持；重启即起新进程（`main/main.cpp` 的 `is_restart_on_exit_set` → `OS::create_instance`） | 必崩 | 决策点 1 |

对照结论：

- Godot 用"单例 + 显式关停顺序 + 自带 generation 的句柄 + 退出泄漏审计"解决同类
  问题，对应本方案的 **A + B，而非 C**。A 的"报错而非静默"与阶段 4 审计、B 的
  generation 校验均有成熟先例；把去单例当作生命周期的根治手段，在 Godot 的实现
  里找不到依据。
- 阶段 4 审计有现成落点：`~ResourceRegistry` 已在设备析构时兜底回收全部残留
  对象，但没有泄漏报告；对照 `~RID_Alloc` 补按类型计数即可（现状只是把泄漏
  静默回收）。

---

## 6. 三方案对比与推荐路径

### 6.1 对比

| | A 资源域 + 关停协议 | B 设备统一所有权 | C 去单例 |
| --- | --- | --- | --- |
| 解决"释放散落" | ✅ 单一出口 | ✅（更彻底） | ❌（出口数量不变，只换取设备的方式） |
| 解决"关停无协议" | ✅ 五阶段 + 审计 | 部分（仍需关停顺序） | 部分（转为 Engine 成员的顺序由成员声明顺序保证，仍需判空） |
| 解决"进程级缓存" | ✅（3.4） | 部分 | 部分（仅转为 Engine 成员的持有者；函数级 static 不随之消失） |
| 解决"同进程重建" | 按决策点 1（3.4） | 部分（generation 只让残留句柄可检测；服务重建仍需 3.4） | 部分（仅服务部分；需全量转换，且仍需跨引擎句柄检测） |
| 改动量 | 中（约 11 文件，可分步） | 大（设备层 + 命令编码） | 很大（125+ 调用点） |
| 风险 | 低（行为兼容） | 中（命令流重排） | 中高（大面积重构） |

### 6.2 推荐落地步骤与验收

**第 1 步：资源域 + 迁移释放点 + 关停审计**（对应 3.2 / 3.3 / 3.5）

- 内容：新增 `GPUResourceDomain`；1.2 的 6 处释放点迁移；`~Engine` 五阶段化
  （audit 先只日志不断言）；
- 验收：
  - `BackblurDemo --frames N --report-json` 退出码 0（现状已达标，确认不回退）；
  - 新增用例：把持有 `OffscreenRenderTarget` 的对象放进进程级静态再销毁引擎，
    退出码 0 且 audit 日志为零违规（迁移前此场景必崩）；
  - MinGW 全量构建 + 单测 + 其余 demo 冒烟 + QNX 交叉编译；
  - 迁移后 `grep` 确认设备层之外不再有直接经 `RENDERINGTHREAD` 的 delete 调用。

**第 2 步：进程级缓存收归引擎 + 重建行为定型**（对应 3.4）

- 内容：白纹理改 `TextureManager` 内建资源；`RenderBatchPool`、
  `StaticAtlasManager` 关停时释放 GPU 对象；`GlobalObject` 按决策点 1 定型
  （禁止 → 重建时确定性报错；支持 → 重建路径 + 跨引擎句柄检测）；audit 升级为
  测试构建断言；
- 验收：
  - 关停 audit 零存活对象断言通过；
  - 同进程重建探针（附录 A）第 2 轮按决策点 1：「禁止」时构造报确定性错误、
    进程不以段错误退出；「支持」时两轮全部渲染、析构、退出正常，第 2 轮画面
    正确。

**第 3 步（可选）：方案 B**，与 RESOURCE_HANDLE_REFACTOR 合并评审；决策点 1 选
"支持"时，其中 generation 校验部分提前到第 2 步（见第 4 节）。

---

## 7. 边界与风险

- **资源域自身的生存期**：函数级 static + 不拥有资源 + `close()` 后语义固定，
  任何析构顺序下安全；不得在资源域里引入对其他单例的析构期依赖。
- **行为兼容**：单线程直通、多线程入队的命令流不变；删除时机不变（仍由各所有者
  析构触发），只换发送通道。
- **审计开销**：存活对象登记仅在调试/测试构建启用；产品构建只保留关停路径上的
  普通计数，零每帧成本。
- **阶段 2 的完整性**：`PresentStage::releaseResources`、`MeshRenderer3D` 析构
  等发生在平台/窗口拆除路径上，落位到协议阶段 2 时需逐一核对调用时机，防止
  "协议里以为已释放、实际还没释放"的错位。
- **迁移期混用**：第 1 步落地前新增的资源类应直接走资源域出口，评审把关。
- **跨引擎句柄撞号（仅决策点 1 选"支持"时）**：新设备的句柄 ID 从 1 重新计数，
  跨引擎残留的旧句柄会与新对象撞号（1.5 形态 2）。audit 在产品构建只记日志，
  拦不住这种情况；须启用 generation 校验或等价的"ID 段跨引擎不复用"，让残留
  句柄成为确定性报错。

---

## 8. 待评审决策点

1. **是否把"同进程重建引擎"定为支持场景**？影响 3.4 的做法（`GlobalObject`
   重建 + 缓存收归是否必须）与第 2 步验收用例。当前实测：不支持（必崩）。
   **建议定为"明确禁止"**：重建时报确定性错误，第 2 步相应缩水。依据：① Godot
   的先例——不支持同进程重建，重启即起新进程（5.1）；② 本文未掌握宿主对同
   进程重建的需求（若有请在评审时提出）；③ 选"支持"除 3.4 的缓存收归外还多
   三项——`GlobalObject` 重建路径、兜住跨引擎句柄撞号的 generation 校验（第
   7 节）、QNX 上图形上下文连续两轮拆除重建的验证。报错形式建议沿用
   `src/ui/base/SceneNode3D.cpp` 的先例（前置条件违规抛 `std::runtime_error`；
   `Engine` 经 `make_shared` 构造，无法用返回值表达失败）。确有宿主需求再升级
   为"支持"。
2. **audit 违规的处理级别**：建议测试构建断言失败、产品构建 `LOG_E`（本文按此
   假设，评审可改）。
3. **`RenderBatchPool`**：关停 `clear()`（保留单例，最小改）还是改 Engine 成员
   （属方案 C 的顺带推进）？建议第 1 步先 `clear()`，第 2 步视决策点 1 的结论再定。
4. **静态白纹理归属**：`TextureManager` 内建资源（建议）还是 `Engine` 直接持有？
5. **方案 B 是否并入 RESOURCE_HANDLE_REFACTOR 一并实施**，还是维持两步走。
6. **`StaticAtlasManager` 关停时的清理范围**：只释放 GPU 纹理、保留注册（建议，
   与其"惰性创建"设计一致，下次按需重建）还是连注册一并清空、由应用重新
   注册？

---

## 附录 A：同进程重建探针

1.5 形态 2 的复现程序（链接 `libmorrow.a`，独立于 samples）：

```cpp
// 连续两轮：创建引擎 → 放一张 MRImage（触发缺省白纹理）→ 渲染 10 帧 →
// 末帧截图 → 正常析构。第 2 轮构造即崩（修复前）。
#include "morrow/Engine.h"
#include "morrow/base/Transform.h"
#include "morrow/elements/MRImage.h"
using namespace morrow;

static void runRound(int round, uint32_t frames) {
    EngineOptions options;
    options.maxFrames = frames;
    options.targetFPS = 0;
    EngineSharedPtr engine = std::make_shared<Engine>(options);
    auto scene = engine->getWindow()->scene2D();
    auto image = MRImage::create();
    image->getComponent<Transform>()->setSize(200.0f, 200.0f);
    scene->addChild(image);
    // 注意：事件槽不得捕获 engine（会形成引用环，引擎不再析构，问题被掩盖）
    const auto frameState = engine->getFrameState();
    auto conn = engine->events().onBeforePresent.connect(
        [raw = engine.get(), frameState, frames] {
            if (frameState->frameNumber == frames)
                raw->dumpFrameBuffer(0, 0, frameState->framebufferWidth,
                                     frameState->framebufferHeight);
        });
    engine->render();
    engine.reset();
}

int main() { runRound(1, 10); runRound(2, 10); return 0; }
```

修复前表现：第 1 轮正常（含 `ENGINE_DTOR: done`），第 2 轮在
`Engine.cpp:60`（解引用已销毁的 `FontManager`）段错误。实施第 2 步后以此作为
验收用例，第 2 轮的预期随决策点 1：「禁止」时构造报确定性错误、进程不以段
错误退出；「支持」时两轮均正常，第 2 轮画面正确。

---

## 9. 实施记录（2026-12-08）

方案 A 第 1、2 步一次性落地（决策点 1 = 明确禁止）。改动约 30 个文件，
公共 API 仅 `StaticAtlasManager::releaseGpuTextures()` 一个新增（只加不改）。

### 9.1 与设计稿的差异（实施中确认的事实）

- **释放点比 1.2 的盘点多**：普查发现一批"只创建、从不删除"的缺口，一并补齐
  并迁移到资源域出口——`UniformBuffer`（原 TODO release ubo）、
  `ShaderStorageBuffer`（无析构删除）、`Material`（m_shader / m_batchShader /
  scene3DMaterialUbo）、`MeshRenderer3D::drawUbo`、`SceneDisplayQuad::m_vbo`、
  `MR3DSceneView` 的 `Scene3DPassContext::frameUBO`。为此给设备接口补了
  `deleteUBO` / `deleteSSBO`（`GPUBufferDevice` 原先没有删除接口，含命令编码
  `Cmd_DeleteUBO/Cmd_DeleteSSBO` 与 GL 实现）。
- **审计的"存活计数"取自 `ResourceRegistry`**（设备侧真相源，逐类型计数 +
  打印句柄 id 样例），而非 3.2 草图的资源域登记/注销——注册表本来就持有全部
  GPU 对象映射，少一套登记代码、信号更准；`~ResourceRegistry` 同时作为兜底
  报告点（对照 Godot `~RID_Alloc`）。
- **平台关停拆成两阶段**：实施中发现 `GLRenderDevice` 强持有 `PlatformSharedPtr`，
  窗口对象会活到设备拆除之后（其 GPU 资源所有者若挂在窗口上，删除命令会被
  丢弃）。新增 `Platform::releaseGpuResources()`（阶段 2：窗口 BatchManager/
  Scene2D、PresentStage 的 RT/VBO）与 `PlatformWindow::releaseGpuOwners()`；
  `terminate()`（原生窗口与上下文拆除）移到阶段 5 设备拆除之后——顺带修正了
  原先 `Engine::render()` 末尾提前 `glfwTerminate`、阶段 3 sync 时上下文已亡
  的老问题。
- **UI 树是引用环**：`Widget::addChild` 让子节点持父 `shared_ptr`
  （`Widget.cpp`），仅释放根引用不析构整棵树。新增
  `Widget::detachChildrenRecursive()`（递归断环 + 自底向上析构），由
  `releaseGpuOwners()` 在阶段 2 调用。运行期 `removeChild` 语义不变。
- **`Observable::Connection::disconnect` 只标记不移除槽位**（实施中发现）：
  回调捕获链滞留在 slots 里直到 Observable 析构——"断开后不再 notify 的
  Observable"（如关停路径上的 EngineEvents）会把捕获链（frameState→
  BatchManager→材质→纹理）拖过整个关停协议。已改为 disconnect 即移除槽位
  （`notify` 用 snapshot 派发，回调内 disconnect 不影响本次迭代，安全）。

### 9.2 关停协议落位（~Engine 五阶段）

| 阶段 | 实现 |
| --- | --- |
| 1 | `m_mainThreadDispatcher->shutdown()` |
| 2 | 窗口门面 → DebugPlane → frameState → `platform->releaseGpuResources()` → `RenderBatchPool::clear()` → `StaticAtlasManager::releaseGpuTextures()` → `GlobalObject::destroyResources()`（模糊链 → 字体 → 纹理管理器含内建白纹理） |
| 3 | `syncRenderThread()`（上下文此时仍存活，删除真正执行） |
| 4 | `auditLiveGpuResources()`：注册表逐类型计数 + 打印 id；`MORROW_RESOURCE_AUDIT_ASSERT` 构建断言（CMake 选项 `MORROW_ENABLE_RESOURCE_AUDIT_ASSERT`，默认关） |
| 5 | `GlobalObject::destroy()`（设备拆除）→ `platform->terminate()`（原生窗口/上下文）→ `GPUResourceDomain::close()` |

`Engine` 构造检测 `GlobalObject` 服务已 `destroy()` 即抛 `std::runtime_error`
（决策点 1 = 禁止，沿用 `SceneNode3D` 先例）。

### 9.3 验收结果（MinGW / GCC 13.1 / Windows，GL 4.6）

| 用例 | 结果 |
| --- | --- |
| 同进程重建探针（probes/recreate_probe.cpp） | 第 1 轮 audit 零违规；第 2 轮构造抛确定性错误；退出码 0（修复前：第 2 轮段错误） |
| 静态 ORT 探针（probes/static_ort_probe.cpp） | 退出码 0（修复前：退出崩溃）；审计如实报告注入的 1 RT + 1 texture（阶段 4 与设备拆除各报一次） |
| BackblurDemo --frames 30 --report-json | 退出码 0；审计报告 19 VBO + 19 program + 1 texture——**demo 侧 UI 局部引用活过引擎所致**（`main` 局部 scene/控件 shared_ptr 未在引擎析构前释放），后续修复示范 |
| DebugDemo --frames 30 --report-json | 退出码 0，audit 零违规 |
| 迁移验收 grep | 设备层之外无任何直接 `RENDERINGTHREAD->delete*` / `getDevice()->delete*` 调用 |

### 9.4 遗留项

- **QNX 交叉编译**：本机 qcc（qnx800）在 MSYS 环境下 cc1 崩溃（带空格路径的
  已知限制），未完成交叉验证；改动均为常规 C++17，待团队 QNX 构建环境确认
  （提案第 1 步验收清单的 QNX 项顺延）。
- **BackblurDemo 的审计违规**：demo 自身 UI 引用生命周期问题，修复属于样本
  治理（UI 构建收进块作用域），不阻塞本方案。
- **多线程模式的阶段 4 审计**依赖"阶段 3 sync 后渲染线程空闲"，与协议绑定；
  若未来引入异步删除队列需重新审视。
- **`MORROW_RESOURCE_AUDIT_ASSERT`** 待接入正式测试构建（当前无测试目标，
  选项已就绪）。
