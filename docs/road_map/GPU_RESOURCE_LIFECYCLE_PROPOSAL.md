# GPU 资源生命周期治理方案（资源域 + 关停协议）

> **状态**：方案评估与设计提案，待评审后实施。本文不改动任何代码。
> **日期**：2026-12-04。现状盘点与行号以当日 `dev`（db69f99）工作区为准。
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
  （静态缺省纹理、批次池单例）。
- db69f99 的 `~Texture` 防护与既有的 `~VertexArray` 防护同型：只能兜住"活得太久"，
  ① 其余 5 处释放点仍无防护；② 违规被静默化，无诊断；③ 每新增一种资源类都要手写
  一遍。
- 已实测：**引擎销毁后同进程重建必崩**（第 2 个引擎构造在 `Engine.cpp:60` 解引用
  已销毁的 `FontManager`）。即便不做全面治理，"支持还是禁止重建"也需先定论。
- 三个方案：**A 资源域 + 关停协议**（推荐，中改动量，可分两步落地）、**B 设备统一
  所有权 + generation 校验**（A 之后的可选演进，大改动量）、**C 去单例**（长期
  方向，顺带推进）。
- 推荐先实施 A 的第 1 步（资源域 + 迁移释放点 + 关停审计）：改动小、顺带补齐
  5 处无防护隐患、把 db69f99 的过渡防护替换掉。

---

## 1. 现状盘点

### 1.1 服务与单例

进程级单例三个，均基于 `include/morrow/utils/Singleton.h`（函数级 static）：

| 单例 | 持有的 GPU 相关状态 | 关停方式 |
| --- | --- | --- |
| `GlobalObject`（`src/core/GlobalObject.h`） | `RenderingThread`（内含渲染线程与设备）、`TextureManager`、`FontManager`、`SSBOManager` | `destroy()` 依次 reset；**置空后无重建路径** |
| `BackdropBlurManager`（`src/ui/effects/BackdropBlurManager.h`） | 模糊链 RT/VBO、材质 | `destroy()` 由 `GlobalObject::destroy()` **按约定第一个调用** |
| `RenderBatchPool`（`src/core/RenderBatchPool.h`） | 池内 `RenderBatch` 持 `VertexArray` / `ShaderStorageBuffer` | **`clear()` 全库无调用方，关停时不清** |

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
   即使绕过这一行，静态白纹理与批次池里的旧句柄也会跨引擎残留（指向已销毁设备
   的 generation=1 句柄）。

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
| 2 | 释放引擎持有的资源所有者：UI 树、`BatchManager`、模糊链、内建资源、批次池 | 这些对象全部析构，删除命令已入队 |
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
  或改为 Engine 成员（顺带去单例，见方案 C）；
- **`GlobalObject::destroy()` 补重建能力**：`Engine` 构造时检测服务为空则重新
  `make_shared`（或提供 `GlobalObject::ensureCreated()`）。1.5 形态 2 的构造
  解引用崩溃随此消除。

### 3.5 与 db69f99 的关系

`~Texture` / `~VertexArray` 的手写防护是过渡态：第 1 步迁移完成后，两处改为调
资源域出口，判空逻辑只存在于资源域一处。db69f99 提交本身保留（历史）。

### 3.6 改动面估算

新增 `GPUResourceDomain.h/.cpp`；迁移 1.2 的 6 处释放点；`~Engine` 五阶段化；
`MRImage` / `RenderBatchPool` / `GlobalObject` 三处小改。约 10 个文件，无公共
API 变更（资源域是内部头，不进 `include/morrow/`）。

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

---

## 5. 方案 C：去单例（长期方向）

`GlobalObject` 并入 `Engine`（服务成为 Engine 成员），渲染器经上下文引用取服务，
`RENDERINGTHREAD` 宏逐步清理（设备层之外约 125 处）。单例的静态生存期与引擎
生存期的错位是 1.5 两种故障形态的共同土壤，彻底解决要走到这一步，但改动面大，
建议只随其他改动顺带推进（如 3.4 的 `RenderBatchPool` 改 Engine 成员），不单
独立项。

---

## 6. 三方案对比与推荐路径

### 6.1 对比

| | A 资源域 + 关停协议 | B 设备统一所有权 | C 去单例 |
| --- | --- | --- | --- |
| 解决"释放散落" | ✅ 单一出口 | ✅（更彻底） | ✅ |
| 解决"关停无协议" | ✅ 五阶段 + 审计 | 部分（仍需关停顺序） | 部分 |
| 解决"进程级缓存" | ✅（3.4） | 部分 | ✅（根治） |
| 解决"同进程重建" | ✅（3.4） | ✅（generation 检测） | ✅（根治） |
| 改动量 | 中（约 10 文件，可分步） | 大（设备层 + 命令编码） | 很大（125+ 调用点） |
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

**第 2 步：进程级缓存收归引擎 + 重建支持**（对应 3.4）

- 内容：白纹理改 `TextureManager` 内建资源；`RenderBatchPool` 关停 `clear()`；
  `GlobalObject` 支持重建；audit 升级为测试构建断言；
- 验收：
  - 同进程重建探针（附录 A）两轮全部渲染、析构、退出正常，第 2 轮画面正确；
  - 关停 audit 零存活对象断言通过。

**第 3 步（可选）：方案 B**，与 RESOURCE_HANDLE_REFACTOR 合并评审。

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

---

## 8. 待评审决策点

1. **是否把"同进程重建引擎"定为支持场景**？影响 3.4 的做法（`GlobalObject`
   重建 + 缓存收归是否必须）与第 2 步验收用例。当前实测：不支持（必崩）。若
   决策为"明确禁止"，则第 2 步缩水为"重建时报确定性错误"。
2. **audit 违规的处理级别**：建议测试构建断言失败、产品构建 `LOG_E`（本文按此
   假设，评审可改）。
3. **`RenderBatchPool`**：关停 `clear()`（保留单例，最小改）还是改 Engine 成员
   （顺带方案 C）？建议第 1 步先 `clear()`，第 2 步视决策点 1 的结论再定。
4. **静态白纹理归属**：`TextureManager` 内建资源（建议）还是 `Engine` 直接持有？
5. **方案 B 是否并入 RESOURCE_HANDLE_REFACTOR 一并实施**，还是维持两步走。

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
验收用例。
