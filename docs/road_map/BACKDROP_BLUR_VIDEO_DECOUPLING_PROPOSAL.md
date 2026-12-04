# 毛玻璃与 OES 视频流刷新解耦（方案评估与设计提案）

> **背景**：AVM 场景下视频经 OES（pmem → EGLImage → `GL_TEXTURE_EXTERNAL_OES`）送帧，
> 每帧必须上屏。旧的 `BackdropBlur` S2 缓存把纹理内容修订号计入了脏签名，视频来一帧
> → backdrop 判脏 → 全分辨率 RT 重画 + 整条 Kawase 链 + 全屏回屏合成，模糊子系统的 GPU
> 成本与视频帧率 1:1 绑定。期望：模糊只在与其相关的内容变化时刷新，与视频流分开刷新，
> 尽可能压低 GPU 开销。
>
> **状态**：**已实施**（2026-12-04）——P0 + P1a（帧结构反转 + 空间解耦）+ P1b（多区域 +
> 分级余量）+ P3（½ 分辨率 backdrop RT）；**P2（时间解耦）未实施**。实施记录、与设计的
> 差异、验证结果见 §8。§1 ~ §7 保留方案评估时的分析与设计原文：其中"现状"指实施前的
> 旧帧结构，代码位置只标到文件（改动后行号已变）；带「估算」「待实测」标记的数字未在
> 目标板验证。§3.4 为多区域 + 分级余量版本；§3.8 为按实际 AVM 设计稿补充的核算。
>
> **关联**：[KAWASE_BACKDROP_BLUR_PROPOSAL.md](./KAWASE_BACKDROP_BLUR_PROPOSAL.md)（帧结构 §5.1、
> 缓存 §5.5）、[samples/BackblurDemo.md](../samples/BackblurDemo.md)、[ARCHITECTURE.md](../ARCHITECTURE.md)

---

## 0. 结论速览

**回答「blur 用类 requestRender 机制触发刷新，可行么」**：方向可行，但只加一个脏标志解决不了
问题。现在模糊跟着视频每帧刷新，根因是三处耦合（§1.3），最关键的一处是：**视频本身只画在
backdrop RT 里、再合成回屏**。只要这个帧结构不变，"模糊缓存命中"就等于"屏幕上的清晰视频
冻结"（把纹理内容修订号计入签名，修的就是这个回归）。所以必须先改帧结构，脏标记才有意义。

**推荐方案**（§3）：一句话——**屏幕永远按"无模糊路径"直绘，模糊退化为屏幕内容的按需缓存**。
在此之上叠加两层解耦：

| 层 | 做什么 | 性质 | 解决的场景 |
|---|---|---|---|
| P1a 帧结构反转 | 取消全屏回屏合成，边界以下内容直绘屏幕；RT + 链仅在判脏时跑 | 精确，无画质变化 | 让"视频刷新"与"模糊刷新"物理上可分离 |
| P1a 空间解耦 | 纹理内容修订号只对"落在玻璃面片影响区内"的渲染项计入签名 | 精确，无画质变化 | 视频不在玻璃下 → 链完全不跑 |
| P1b 区域 RT | 判脏时 RT / 链只渲染各面片按层级外扩的区域（多区域） | 精确，无画质变化 | 视频在玻璃下 → 成本正比于玻璃面积而非整屏 |
| P2 时间解耦 | 玻璃下的动态内容允许模糊落后 N 帧（可配，默认 1 = 不落后） | 近似，可配置 | 视频在玻璃下 → 链按间隔摊薄 |

**预期收益**（§4，1080p 名义带宽估算，须上板实测；无模糊基线 ≈ 17 MB/帧）：

| 场景 | 现状 | P1a | + P1b | + P2（间隔 3 帧） |
|---|---|---|---|---|
| 视频在所有玻璃之外 | 52 MB/帧 | **17**（−68%） | 17 | 17 |
| 视频在大面板下（1200×1020） | 52 | 52 | 44（−16%） | **26**（−51%） |
| 视频在小面板下（480×340） | 52 | 52 | 24（−54%） | **19**（−63%） |

即"模糊附加成本"从约 +35 MB/帧降到 0 ~ +9 MB/帧。

**落地范围取决于视频与玻璃的位置关系**（§3.8 按实际设计稿核算）：

- 视频不在任何玻璃之下：P0（渲染目标恢复，§3.7）+ P1a 即可，链完全不跑。
- **视频直接压在玻璃之下（当前 AVM 设计稿即如此）**：P1a 单独没有收益。必须
  P0 + P1a + P1b，且 P1b 须为"多区域 + 分级余量"版本（§3.4）；P3 建议一并做，P2 可选。

**需要你拍板的点**：见 §7（共 7 项；决策结果已回填）。实施与验证结果见 §8。

---

## 1. 现状：视频帧到来时发生了什么

### 1.1 OES 送帧链路

```text
生产者原地写 pmem
  → 应用每帧调 Texture::setTextureData(pmem, w, h, fmt)         Texture.cpp
      textureNeedUpLoad = true
      ++m_revision（getRevision 即纹理内容修订号）；REQUESTRENDER   Texture.cpp
  → 渲染帧内 Material::apply → Texture::render → updateTexture2D
      → GLRenderDevice::upLoadOESTexture                           GLRenderDevice.cpp
         eglGetProcAddress ×2 + glTexParameteri ×4 + glEGLImageTargetTexture2DOES（每帧一次）
```

OES 内容由生产者原地写入，引擎无法自行感知，应用**必须**每帧显式调 `setTextureData`。
这一步同时做了两件事：请求渲染一帧（视频上屏），以及让纹理内容修订号 +1。问题出在
第二件事上。

### 1.2 当前帧结构

`BatchManager::renderBatches`（`BatchManager.cpp`）在本帧存在模糊面片时分段：

```text
[脏] 3a  绑定 RT_backdrop（全分辨率）+ 清屏
          underlay 批次 + displayLayer < boundary 的批次 → 画进 RT     BatchManager.cpp
[脏] 3b  链：downsample + kawase × 3 级（6 pass）                      BackdropBlurManager.cpp
     3c  回屏合成：RT → 默认帧缓冲（全屏拷贝）                          BackdropBlurManager.cpp
          模糊面片（每层级组 1 draw）                                   BackdropBlurManager.cpp
          displayLayer ≥ boundary 的批次（面板内容等）                   BatchManager.cpp
```

S2 缓存：`computeBackdropDirty`（`BackdropBlurManager.cpp`）对 backdrop 段全部渲染项
做签名，clean 时跳过 3a/3b。

### 1.3 三处耦合

| # | 耦合 | 位置 | 后果 |
|---|---|---|---|
| C1 | 纹理**内容修订号**计入脏签名 | `Material.cpp` → `BackdropBlurManager.cpp` | 视频每帧 → 签名每帧变 → 每帧脏 |
| C2 | 视频只被画进 backdrop RT，屏幕上看到的是 RT 的合成拷贝 | `BatchManager.cpp` | 缓存命中 = 屏幕清晰视频冻结。**C1 是 C2 的补丁**（内容修订号计入签名即为此） |
| C3 | 回屏合成每帧执行 | `BackdropBlurManager.cpp` | 即使链被跳过，每帧仍有一次全屏读 + 写 |

C1 不能单独拿掉：只要 C2 在，去掉 C1 就回到"开启毛玻璃后 OES 视频流卡住"。这就是为什么
"给 blur 加个脏标志"不能直接落地。

### 1.4 每帧成本（1080p，RGBA8，名义读 + 写）

| 环节 | 分辨率 | 流量 |
|---|---|---|
| backdrop RT 清屏 + 写入（含视频采样读） | 全屏 | ≈ 16.6 MB |
| 链 6 pass（10.4 / 4.1 / 2.6 / 1.0 / 0.6 / 0.3） | 1/2、1/4、1/8 | ≈ 19.1 MB |
| 回屏合成 | 全屏读 + 全屏写 | ≈ 16.6 MB |
| **合计（不含面片与前景）** | | **≈ 52 MB/帧**（30 fps ≈ 1.6 GB/s） |

对照：同样内容走无模糊路径只需 ≈ 16.6 MB/帧（视频直绘一次）。即模糊的**附加成本约
+35 MB/帧**，且只要视频在播就每帧都付。

---

## 2. 「类 requestRender」方案评估

### 2.1 现有机制的真实粒度

`requestRender()` 是**整帧级**的一个 `std::atomic<bool>`（`RenderDeviceProxy.h`），在主循环
入口被消费（`Engine.cpp`）。引擎是即时模式：每个渲染帧都是清屏后全量重画所有
批次，没有"只重画某个组件"的能力。所以"blur 组件不刷新"在当前架构里只有一种可能含义：
**跳过 3a/3b，面片继续采样上一帧的链纹理**——这恰好就是 S2 缓存已经在做的事。

| | 帧级 requestRender（现有） | 模糊的门控（现有 S2 缓存） |
|---|---|---|
| 粒度 | 整帧 | backdrop RT + 链 |
| 触发 | Widget setter / 纹理 / 输入（推送式） | 每帧比对输入签名（拉取式） |
| 命中时 | 整帧不渲染 | 屏幕照常合成，仅跳过 RT + 链 |

也就是说，模糊的"needRender"已经存在，只是做成了拉取式而不是推送式。

### 2.2 直接做的三种形态，各有问题

| 形态 | 做法 | 结果 |
|---|---|---|
| A | 把内容修订号移出签名 | 玻璃下的模糊冻结；且因 C2，屏幕清晰视频也冻结 → "玻璃下视频冻结"回归 |
| B | 组件 setter 里调 `manager.markDirty()`（纯推送） | 覆盖不到"面片之下的内容变化"（视频、别的 Widget 动画、滚动）。要覆盖就得维护"谁在谁下面"的依赖关系 |
| C | 视频帧不 REQUESTRENDER，让引擎不渲染 | 屏幕视频冻结，不可行 |

### 2.3 「变更」的严格定义

面片输出 = F(面片参数, **面片影响区内**的 backdrop 像素)。由此：

- **面片参数变**（位置 / 尺寸 / 层级 / tint / 半径层级）：只需重画面片，链不用重跑。
  **现状已如此**。
- **影响区内像素变**：必须重跑链，否则模糊过期。视频在玻璃下时，**它每帧都是真变了**——
  这一点无法靠"更聪明的脏标记"消除。

所以"只在变更时刷新"要真正降 GPU，只有两条正路：

1. **空间**：不落在任何面片影响区内的内容变化，与模糊无关，不该触发链。（精确，零画质代价）
2. **时间**：玻璃下的视频，允许模糊结果落后清晰画面若干帧。（近似，需可配置，默认关闭）

推荐方案先打通这两条路所需的前置（帧结构反转），再分别利用它们。

---

## 3. 推荐方案

### 3.1 设计原则

**屏幕路径 ≡ 无模糊路径；模糊是屏幕内容的派生缓存，按需重算。**

现状是"背景绕道 RT 再合成回屏，模糊顺手采样 RT"；反转后是"背景照常直绘，模糊另开一份
缓存"。这样背景（含视频）的刷新只取决于它自己，模糊的重算只取决于"面片下的内容是否
变了、变了是否要立即反映"。

一个附带的安全收益：判脏漏判的后果，从现状的"整段背景冻结"降级为"模糊略旧"。

### 3.2 P1a：帧结构反转

```cpp
void BatchManager::renderBatches(fs) {
    m_ubo->update(fs);
    auto& blur = BackdropBlurManager::getInstance();
    const bool active = blur.isFrameActive();
    const int32_t boundary = active ? blur.getBoundaryLayer() : 0;

    if (active) {
        // 影响区 / 签名比对 → 本帧是否重算（见 3.3 ~ 3.5）
        if (blur.beginBackdropPass(fs, m_batches)) {                   // 脏：绑 RT、清屏
            for (auto& b : m_batches)                                 // underlay 恒属 backdrop 段
                if (b.isUnderlay || b.displayLayer < boundary)
                    renderBatchToBackdrop(fs, b, proj);                // 只画与区域相交的部分
            blur.endBackdropPass(fs);                                 // 链 → 回到屏幕目标
        }
    }

    // ── 屏幕路径：与无模糊路径逐条一致 ──
    for (auto& b : m_batches)
        if (!active || b.isUnderlay || b.displayLayer < boundary) renderBatch(fs, b, proj);
    if (active) blur.renderBlurQuads(fs);                             // 采样本帧新算或缓存的链
    if (active)
        for (auto& b : m_batches)
            if (!b.isUnderlay && b.displayLayer >= boundary) renderBatch(fs, b, proj);
    blur.endFrame();
}
```

```text
现状                                   新方案
[脏] RT_backdrop（全屏）                [脏] RT_backdrop（P1b 起仅区域 R）
[脏] 链 6 pass                          [脏] 链（P1b 起 scissor = R）
合成：RT → 屏幕（全屏拷贝）              屏幕：underlay + 边界以下批次（直绘，每帧）
模糊面片                                模糊面片（每帧）
边界以上批次                            边界以上批次（每帧）
```

绘制顺序不变（underlay → 边界以下 → 面片 → 边界以上），语义不变：

- `backdrop_composite` shader、`renderComposite()` 及对应的 `Material::create` 删除；
  `buildPassQuad` 保留（链 pass 仍用）。
- 边界以下内容不再经 RT 往返：与无模糊路径逐像素一致。旧结构把 RT 提到全分辨率、
  合成改 RGBA 原样恢复，就是为了逼近这个效果；现在直接达到。
- 面片是不透明替换（`backdrop.frag` 输出 alpha = 1），其下的清晰内容被覆盖——在屏幕上
  多画一遍只多付片元着色成本（见 R2）。

### 3.3 空间解耦：内容修订号按影响区豁免

把现有签名拆成两份：

| 签名 | 覆盖 | 范围 | 变化后 |
|---|---|---|---|
| `structSig` | 帧参数 / 批次结构 / Transform 世界版本 / uniform 修订 / Mesh 身份与规模 / 纹理**绑定身份** | backdrop 段**全部**渲染项（与现状一致） | 立即判脏 |
| `contentSig` | 纹理**内容修订号** | 仅与 `influenceRect` 相交的渲染项 | 立即判脏，或按 P2 间隔 |

`structSig` 保持全量，是为了不引入回归：面板在静态内容上滑动、远处 UI 做动画时，行为与
今天一致。空间解耦只针对"内容换帧"这一类变化——正是视频的特征。

`influenceRect` = 各面片矩形按其层级外扩 `influence` 余量（§3.4 表）后的区域列表，钳到
屏幕内。面片带 `clipRect` 时直接用未裁剪的矩形（偏保守，不影响正确性）。

项的屏幕矩形：复用 `UIWidget::getWorldSpaceAABB` 的算法（`UIWidget.cpp`，Transform
尺寸四角点 × 世界矩阵），按 `getScreenSpaceAABB`（同文件）的换算转像素系；建议把这段
抽成一个带屏幕尺寸参数的自由函数，两处共用。只需为带纹理的渲染项计算（`Material` 暴露
`hasTextures()`），开销可忽略。

### 3.4 P1b：区域 RT

判脏时，RT 与链不再覆盖整屏，只覆盖本帧需要重算的区域列表：

- **多区域**：每个面片生成一个矩形，相互重叠的合并；上限 `kMaxRegions = 8`，超出则退化为
  全部面片的单一包围盒。单包围盒对分散的小面片不划算——§3.8 的布局里它覆盖 87% 屏幕。
- **分级余量**：矩形外扩量按面片所用层级取值，而不是统一按最重档（数值见下表）。
- 每个区域：RT 清屏与绘制均加 scissor；批次的 scissor 取 `clipRect ∩ 区域`，交为空则整批
  跳过；只有"存在与区域相交的项"的批次才进 RT。underlay 项按材质的 `shadowOffset` 外扩
  （`shadow.vert` 在对象空间平移）。
- 链每级 pass 对每个区域各画一次，scissor 为该区域映射到该级分辨率（向外取整）。
- 区域外的 RT 与链纹素是陈旧数据，但面片永远不会读到（下述推导保证）。

**影响半径的推导**。按现有 shader 的采样足迹（双线性取 1 纹素、downsample ±0.5 纹素、
kawase 偏移 level + 0.5、面片 9-tap tent ±1 纹素），各级 pass 在屏幕像素上的足迹
（Standard 档；LowCost 档 ×2）：

| pass | 1/2 档 | 1/4 档 | 1/8 档 |
|---|---|---|---|
| downsample | 1.5 | 3 | 6 |
| kawase | 3 | 10 | 28 |
| 面片 tent | 4 | 8 | 16 |

沿链累加得面片输出的影响半径：L0′ = 4 + 3 + 1.5 = 8.5；L1′ = 8 + 10 + 3 + 3 + 1.5 = 25.5；
L2′ = 16 + 28 + 6 + 10 + 3 + 3 + 1.5 = 67.5。

| 面片层级 | 影响半径 | `influence` 外扩 | `render` 外扩 |
|---|---|---|---|
| L0（≤ 12 px） | 8.5 px | 16 px | 32 px |
| L1（≤ 40 px） | 25.5 px | 32 px | 64 px |
| L2（> 40 px） | 67.5 px | 80 px | 128 px |

- `influence` 外扩用于 §3.3 的签名豁免判定（真实依赖范围）；`render` 外扩用于 RT 与链的
  scissor。LowCost 档全部 ×2；带小数的层级按向上取整的那一级算。
- `render` 外扩 ≥ 影响半径即正确：各级 pass 在区域边缘读到的上一级陈旧纹素只污染区域外圈，
  面片读不到。表中取值在此基础上留了安全余量，它与 `influence` 外扩之差再加上 R1 的
  16 px slack，是项矩形估算误差的容限。

**有效区域规则**。区域内的链只在算过的范围内有效。面片移动后，其 `influence` 矩形不再被
已刷新区域覆盖时 → 判脏，且本帧按整屏刷新一次（已刷新区域 = 全屏）。

整屏刷新是有界的：内容不变时，面板无论滑多远最多触发一次，与今天"首帧算一次全屏链"
同量级。内容变化（视频）触发的刷新仍只按当前区域列表进行。

### 3.5 P2：时间解耦（动态内容刷新间隔）

```text
structSig 变化           → 立即刷新（UI 变化不节流，避免锐利与模糊错位）
contentSig 变化：
    frameNumber − lastContentRefreshFrame ≥ interval  → 刷新
    否则                                               → 本帧跳过；REQUESTRENDER 保证收敛
```

- `interval = 1`（默认）等价现状：内容一变立即刷新。
- `interval = N`：玻璃下的模糊最多落后 N − 1 帧。面片边缘内外存在这一点时间差，但模糊
  后的画面没有锐利边缘，重模糊下不可辨；L0 轻模糊 + 快速运动画面时可能有轻微滞后感，
  由应用按面板半径决定。
- **尾帧收敛**：视频停住时，最后一帧的内容变化可能落在"未到期"的帧上；被节流的帧调
  一次 `REQUESTRENDER`，主循环继续渲染直到间隔到期、链追上，此后签名一致、不再请求。
- 只节流内容修订号。Transform / uniform / 结构变化（滚动、呼吸动画、颜色过渡）一律立即
  刷新。
- 与按需渲染模式的关系：现状视频每帧 `REQUESTRENDER` → 引擎按视频帧率渲染 → 链也按
  视频帧率跑。P2 之后引擎仍按视频帧率出帧（屏幕必须是新帧），链按 1/N 跑。

### 3.6 API 变更

```cpp
// BackdropBlurManager
/// 动态内容（纹理换帧）触发的链刷新最小间隔，单位为渲染帧。1 = 每帧（默认，等价现状）。
// 【P2，未实施】
void setDynamicRefreshInterval(uint32_t frames);
uint32_t getDynamicRefreshInterval() const;

/// 显式使 backdrop 缓存失效，下一渲染帧强制重算。给引擎看不到的内容变化留的逃逸口
///（例如生产者原地写 OES 缓冲、但应用没有逐帧调 setTextureData）。
void invalidate();
void endFrame(); // 帧末：清面片队列、renderedFrames 计数

// 公共面：统计与失效入口经 Engine 门面暴露（引擎实现不对宿主开放）
struct BackdropBlurStats {      // morrow/effects/BackdropBlur.h
    uint64_t renderedFrames;     // 累计：模糊活跃的渲染帧数
    uint64_t chainFrames;        // 累计：实际重算了 backdrop RT + 链的渲染帧数
    uint64_t fullScreenRefreshes; // 累计：其中按整屏刷新的次数（面片移出已算区域）
    uint32_t lastRegionPermille; // 最近一次刷新的区域面积占比（‰）
};
class Engine {
    void invalidateBackdropBlur();                    // 转发 BackdropBlurManager::invalidate
    const BackdropBlurStats& getBackdropBlurStats() const;
    void resetBackdropBlurStats();
};
```

统计与失效必须在公共面：验收（§6）与线上诊断都由宿主读取，而 `BackdropBlurManager`
是引擎内部实现。

`BackdropBlur` 组件 setter（`BackdropBlur.cpp`）：目前只有 `setBlurLevel` 调了
`REQUESTRENDER`。给 `setBlurRadius` / `setTintColor` / `setRounding` / `setRoundingFollowOwner`
补上"值真变才请求"——这才是组件侧真正的"requestRender"。

### 3.7 P0：配套修正（前置）

**渲染目标恢复**。`GLRenderDevice::unbindRenderTarget()` 固定回到 FBO 0
（`GLRenderDevice.cpp`），而镜像多屏模式下"屏幕"是 `PresentStage` 的内容 RT。
从代码走读看，现状下 backdrop 判脏的帧里，回屏合成 / 面片 / 边界以上批次都会画到默认
帧缓冲而不是内容 RT（附录 A-1）。新帧结构同样需要在链跑完后"回到此前的屏幕目标"，
因此一并处理：

```cpp
// FrameState 新增：当前屏幕目标，0 = 默认帧缓冲
HwRenderTarget screenRenderTarget{0};
// PresentStage::beginContentPass 写入内容 RT 句柄，endContentPass 复位为 0。
// BackdropBlurManager 在链结束后：
if (fs->screenRenderTarget.isValid()) RENDERINGTHREAD->bindRenderTarget(fs->screenRenderTarget);
else                                 RENDERINGTHREAD->unbindRenderTarget();
RENDERINGTHREAD->setViewPort(0, 0, fs->framebufferWidth, fs->framebufferHeight);
```

`setViewPort` 复位要保留：设备侧 viewport 是单槽保存，链上多次 bind 后恢复的不是屏幕
viewport（`BackdropBlurManager.cpp` 的注释）。

### 3.8 按实际 AVM 设计稿核算

设计稿（2000×1125，以下折算到 1920×1080）里毛玻璃与视频的位置关系：

- 左侧环视视频（约 503×872）上有 5 个小毛玻璃按钮：关闭、展开（各约 65×65），以及左下角
  图标列的 3 个；
- 右侧摄像头视频（约 1152×872，满铺）上压着设置面板（约 777×825）。

即**所有毛玻璃都直接压在视频上**。这属于 §2.3 的"影响区内像素每帧都变"：玻璃里的模糊
就是视频本身，必须跟随视频。P1a 的空间解耦在这里不起作用；能做的是把每次刷新做小
（P1b）、做便宜（P3）、做稀（P2）。

| 方案组合（设置面板打开） | 刷新区域占屏 | MB/帧 | 相对现状 |
|---|---|---|---|
| 现状 | 整屏 | 52.2 | — |
| 仅 P1a | 整屏 | 52.2 | 0 |
| P1a + P1b（单一包围盒、固定 128 px） | 87% | 47.6 | −9% |
| P1a + P1b（多区域 + 分级余量） | 45% ~ 57% | 33.5 ~ 37.0 | −37% ~ −29% |
| ↑ + P3 | 同上 | 22.4 ~ 23.9 | −57% ~ −54% |
| ↑ + P3 + P2（间隔 3 帧） | 同上 | 18.5 ~ 19.0 | −65% ~ −64% |

区间两端分别对应设置面板按 L1（外扩 64 px）与 L2（外扩 128 px）；按钮按 L0 计，合计占屏
3.7%。均为名义带宽估算，须上板实测。

设置面板关闭、只剩左侧 5 个小按钮时：P1a + P1b 即为 17.9 MB/帧（−66%），模糊附加成本从
约 +35.6 降到约 +1.3 MB/帧。

结论：

- 对这个布局，**P1b 是必需的，且必须是多区域 + 分级余量版本**——单包围盒版本只省 9%。
- P3 对"设置面板打开"收益最大（全分辨率 RT 写入与第一级 downsample 是该区域的主要成本），
  且面板半径 ≥ 12 px 时无可见画质变化。
- P2 只在 P3 之后仍需压低时再加。

### 3.9 P3：½ 分辨率 backdrop RT（可选）

回屏合成取消后，backdrop RT 保持全分辨率的理由（旧结构把 RT 提到全分辨率：低分辨率 RT 回屏会把边界
以下内容整体变糊）已不存在——它现在只作链的模糊源。把 RT 降为 ½ 分辨率后：

- 链的第一级 downsample（RT → L0，占整条链流量的一半以上）可以跳过，L0 直接对 RT 做
  kawase；链从 6 pass 降到 5 pass，全屏流量 19.1 → 8.7 MB。
- RT 段的写入与采样读降到 ¼。
- 各层级分辨率不变，模糊强度不变。画质差异只在 L0：它的输入由"全分辨率的 4-tap box"
  变为"½ 分辨率点采样"，其下细线可能略有闪烁。半径 ≥ 12 px（L1 / L2）的面板无可见变化。

改动集中在 `BackdropBlurManager::ensureResources`（RT 尺寸）与 `endBackdropPass`
（跳过第一级 downsample）；区域 scissor 的换算按 RT 尺寸走。

---

## 4. 成本对比

1080p，名义读 + 写带宽，单位 MB/帧；不含面片与前景批次（各方案相同）。

| 场景 | 现状 | P1a | P1a + P1b | + P2（间隔 3） | + P3（½ 分辨率 RT） |
|---|---|---|---|---|---|
| 视频在所有玻璃之外 | 52.2 | **16.6** | 16.6 | 16.6 | 16.6 |
| 视频在大面板下（1200×1020，R ≈ 76%） | 52.2 | 52.2 | 43.6 | **25.6** | **19.8** |
| 视频在小面板下（480×340，R ≈ 21%） | 52.2 | 52.2 | 24.1 | **19.1** | **17.5** |

- 无模糊基线 = 16.6 MB/帧。**模糊附加成本**：现状 +35.6；P1a 视频在玻璃外 +0；
  P1b + P2 大面板 +9.0、小面板 +2.5。
- P1a 单独对"视频在玻璃下"不降流量（RT 与链仍整屏）。它的作用是让"视频在玻璃外"
  可以 clean，并为 P1b / P2 铺路。
- 大面板加 128 px 余量后区域占比偏高（59% → 76%），所以大面板主要靠 P2 摊薄，小面板
  主要靠 P1b 缩区域。
- **P3（可选，§3.9）**：表中 P3 列为 P1b + P2 + P3 的叠加值。
- 本表按单一包围盒、固定 128 px 外扩估算；多区域 + 分级余量在真实布局下的核算见 §3.8。

**Draw call / CPU 侧**：

| | 现状 | 新方案 |
|---|---|---|
| 脏帧 | N_b + 链 6 + 合成 1 + 面片 G + 前景 N_f | N_b（RT）+ 链 6 + N_b（直绘）+ G + N_f |
| clean 帧 | 合成 1 + G + N_f | N_b + G + N_f |

N_b 为边界以下批次数。clean 帧多 N_b − 1 次 draw（与无模糊基线持平），换来省一次全屏
合成读。`VertexArray::updateFromMeshes` 在网格未变时跳过上传（`VertexArray.cpp`），
直绘不会重复上传 VBO。P1b 启用多区域后，链 pass 数要乘以区域数：§3.8 的布局 K = 4，
链 24 draw（P3 后 20），每次都是小 scissor 区域。

---

## 5. 边界与风险

| # | 风险 | 说明 | 对策 |
|---|---|---|---|
| R1 | 项矩形估算误差 | 项矩形按 Transform 尺寸算。shader 内顶点位移会超出：`bounce.vert`（按 scaleRange 缩放）、`gears_shine.vert`（≤ 17 px + 点大小）；`shadow.vert` 按偏移平移。其余顶点着色器均为纯 mvp | 交集判定统一外扩 `kItemBoundsSlack = 16 px`；underlay 按 `shadowOffset` 外扩；给 `Material` 增加 `setBoundsMargin(px)`，由 `MRBounce` / 齿轮 shine 组件按参数设置。余量差兜底（L0 16 / L1 32 / L2 48 px） |
| R2 | TBDR 行为待实测 | 直绘的背景与随后覆盖其上的不透明面片，若在同一 render pass 内，TBDR 上只多付片元成本；若驱动因面片采样了本帧渲染过的链纹理而中途 flush，则多一次 tile 写回 | 上板用 GPU 计数器对比 `--quality off` / on。若有问题，后续可用 stencil 遮罩跳过面片下的背景片元（需 EGL 配置加 stencil，`EGLOperationsQNX.cpp` 目前未申请） |
| R3 | 区域链边缘采样 | 余量表是按当前 shader 采样足迹推导的 | 常量与推导注释放在一起；改 kernel 时同步。上板用面片边缘处的高对比运动图案验证 |
| R4 | 面片移动 | 面片移出有效区域 → 整屏刷新一次 | 有界，与现状同量级。若滑动动画期间刷新过密，再评估按运动方向预留区域 |
| R5 | 节流后的画质 | L0 轻模糊 + 快速运动 + 大间隔时，模糊可能有滞后感 | 默认 `interval = 1`，由应用按面板半径开启 |
| R6 | 多屏 | 镜像模式依赖 P0；Independent 模式两个窗口共用一条 RT 链（存量，A-4） | P0 随本次修复；A-4 另立项 |
| R7 | 纹理只换 UV 的变化 | `MRFrameAnimation` 逐帧改同一 Mesh 的 UV（`MeshFilter.cpp`）。`Mesh` 的数据修订号已计入签名，但原 setter 无条件递增——重设相同数据也会推动修订号 | `Mesh` 的 setter 改为值真变才递增，签名随之只对真变化敏感 |
| R8 | 验收断言数值变化 | 合成 draw 取消 | `--static` 期望 6 → 5；默认 / `--dynamic-only` 期望 11~12 → 9~10（LowCost 档链多一次降采样，10~11）；同步 `BackblurDemo.md`（实测见 §8.3） |
| R9 | `MR3DSceneView` 组合 | 该组件在 update 阶段直绘屏，不进 backdrop RT；与毛玻璃的兼容性现状就不支持 | 不变，不在本次范围 |
| R10 | ½ 分辨率 RT 的画质 | P3：L0 轻模糊由"½ 分辨率点采样"而非"全分辨率 4-tap box"得到，细线可能闪烁 | 建议随 P1b 一并做（§3.8）；上板对比 L0 小按钮下的细线 |
| R11 | 多区域的 draw call | 链 pass 数 × 区域数，另加每个区域的 RT 清屏与相交批次；模糊子系统从现状约 7 draw 升到约 30 | 每次都是小 scissor 区域，GPU 流量见 §3.8。若 CPU 侧成为瓶颈，可降低 `kMaxRegions`，或让 L0 小面片改用面片内定核模糊（后续） |

---

## 6. 实施步骤与验收

> 下表为评审时的计划。实际落地的断言与实测值见 §8.3 与
> [samples/BackblurDemo.md](../samples/BackblurDemo.md)；P2 一行未实施。

| 步骤 | 内容 | 改动位置 | 验收 |
|---|---|---|---|
| **P0** | `FrameState::screenRenderTarget`；`PresentStage` 写 / 复位；链结束后恢复屏幕目标 | `FrameState.h`、`PresentStage.cpp`、`BackdropBlurManager.cpp` | 镜像双屏 + 毛玻璃 + 背景动画：两屏画面稳定 |
| **P1a** | 帧结构反转；签名拆分；影响区计算；删除合成；setter 补 `REQUESTRENDER`；`Mesh` 修订号；统计量 | `BatchManager.cpp`、`BackdropBlurManager.cpp/.h`、`Material.cpp`、`BackdropBlur.cpp`、`Mesh.h/.cpp`、`FrameState.h`、`assets/shaders/backdrop_composite.*` | 见下表 |
| **P1b** | 多区域 RT + 分级余量 + 链 scissor + 有效区域规则 | `BackdropBlurManager.cpp`（`beginBackdropPass` / `endBackdropPass` / `drawChainPass`）、`BatchManager::applyClipRect` | 见下表；上板 GPU 计数器 |
| **P2** | `setDynamicRefreshInterval` + 尾帧收敛 | `BackdropBlurManager.cpp` | 见下表 |
| **P3**（可选） | backdrop RT 降为 ½ 分辨率，跳过第一级 downsample | `BackdropBlurManager.cpp`（`ensureResources` / `endBackdropPass`） | 上板对比 L0 小按钮下的细线；GPU 计数器 |
| 文档 | 原提案 §5.1 / §5.5 / §7、`BackblurDemo.md`、`ARCHITECTURE.md` §7.8 | — | — |

**验收断言**（`BackblurDemo --report-json`，新增累计量 `chainFrames`；现有模式语义不变。
下表是方案评估时的计划值，按"只有卡片墙 + 四块玻璃"的布局估算；demo 实际还带一块
裁剪面板内的玻璃，面片数与 draw 数各多 1，落地后的断言见 [samples/BackblurDemo.md](../samples/BackblurDemo.md)）：

| 模式 | 断言 |
|---|---|
| `--static` | `backdropDrawCalls = 4`（仅面片）；`chainFrames = 1` |
| `--dynamic-only`（动态纹理在面板 A 下，间隔 1） | `chainFrames == renderedFrames`（每帧脏，防"玻璃下冻结"回归） |
| **新增** `--dynamic-only --dynamic-interval 3` | `chainFrames ≈ ceil(renderedFrames / 3)`（尾帧收敛：停帧后链能追上） |
| **新增** `--dynamic-outside`（动态纹理移到无玻璃覆盖处） | `chainFrames = 1`，同时纹理修订号每帧递增（空间解耦生效） |
| **新增** `--panel-slide`（面片在静态内容上滑动） | 整屏刷新 ≤ 1 次，其后 clean |
| **新增** `--avm-layout`（设计稿布局：5 个分散小按钮 + 大面板，动态纹理压在两者之下） | 链每帧跑，但 `lastRegionPermille` ≈ 450 ~ 570（多区域 + 分级余量生效）；关掉大面板后 ≈ 40 |
| `--quality off` | 不变：`0 / 0` |

**上板检查**（QNX，真实 OES 源）：

1. AVM 实流在玻璃下：视频流畅，模糊正确；`interval = 1 / 2 / 3` 目视对比。
2. AVM 实流在玻璃外：GPU 负载相对 `--quality off` 的增量应只剩面片。
3. 面板滑入 / 滑出、滚动容器内毛玻璃行、圆角边缘：无残影、无接缝。
4. 镜像双屏 + 毛玻璃。
5. 透明窗口（透明清屏 + 渐变 alpha 背景）：边界以下区域与无模糊路径一致（透明窗口回归用例）。

---

## 7. 待评审决策点

| # | 问题 | 建议 / 结论 |
|---|---|---|
| D1 | 是否同意"取消回屏合成、背景直绘"作为前提 | **已通过**（2026-12-03） |
| D2 | P1a 之后是否继续做 P1b / P2 / P3，还是先上板实测 | **已定**（2026-12-03）：按设计稿布局（§3.8）P1b 为必需，不能只做 P1a。**P0 + P1a + P1b + P3 一次做齐**；P2 未实施，视上板实测后是否够用来定 |
| D3 | `setDynamicRefreshInterval` 默认值 | **暂缓**。倾向 1（行为与现状一致），由应用显式开启 |
| D4 | 验证期是否保留 Legacy 帧结构作为运行时回退开关 | **不保留**（已按此实施）：两套帧结构的维护成本高于收益，回归靠 §6 的断言与上板清单 |
| D5 | P0 的目标恢复修复是否随本次提交 | 是（已随本次实施）。改动很小，且新结构依赖它 |
| D6 | 是否接受 P3（½ 分辨率 RT）的 L0 画质取舍 | **已按 P3 实施**：半径 ≥ 12 px 的面板无可见变化，仅 L0 小按钮下的细线可能略闪。待上板对比确认 |
| D7 | OES 每帧重复绑定的微优化（A-5）是否纳入 | 独立小改动，在目标板验证后单独提交（本次未做） |

**不在本次范围**：A-3（MSAA 链 resolve）、A-4（Independent 双窗口 RT 链）、引擎级局部重绘。

---

## 8. 实施记录（2026-12-04）

### 8.1 落地范围

| 项 | 落地内容 | 主要改动位置 |
|---|---|---|
| P0 | `FrameState::screenRenderTarget`（0 = 默认帧缓冲，每帧复位）；`PresentStage::beginContentPass / endContentPass` 写入 / 复位内容 RT 句柄；链结束后按它恢复屏幕目标并复位 viewport / scissor | `FrameState.h`、`Engine.cpp`、`PresentStage.h/.cpp`、`QNXPlatform.cpp`、`BackdropBlurManager::restoreScreenTarget` |
| P1a 帧结构反转 | 边界以下内容直绘屏幕；RT + 链仅在判脏时跑；删除 `renderComposite` 与 `backdrop_composite.*` | `BatchManager::renderBatches`（`renderBatch` = 裁剪 + `drawBatch`；新增 `renderBatchToBackdrop`）、`BackdropBlurManager::beginBackdropPass / endBackdropPass` |
| P1a 空间解耦 | 签名拆成 `structSig` / `contentSig`；内容修订号只对落在面片影响区内的带纹理项计入 | `BackdropBlurManager::computeFrameDirty`、`intersectsInfluence`；`Material::hasTextures / getTextureContentSignature`；`src/ui/base/ScreenBounds.h`（`UIWidget::getWorldSpaceAABB / getScreenSpaceAABB` 改用同一份换算） |
| P1b 区域 RT | 多区域归并（上限 8，超出退化为单一包围盒）、分级余量、按区域 scissor 的 RT 清屏 / 绘制 / 链 pass、有效区域规则 | `computeRegions`、`regionMaskForBatch`、`applyRegionClip`、`applyPixelRectScissor`、`drawChainPass`、`isCoveredByRefresh` |
| P1b 包围盒 | 项矩形外扩 16 px；shader 内有顶点位移的组件声明超出量 | `Material::setBoundsMargin`、`MRBounce::update`、`MRGearsShine::initialize` |
| P3 | backdrop RT 固定 ½ 分辨率；Standard 档 RT 即 L0 分辨率，跳过第一级 downsample | `ensureResources`、`endBackdropPass` |
| 配套 | `BackdropBlur` setter 值真变才 `REQUESTRENDER`；`Mesh` 修订号只在数据真变时递增；`invalidate()`；统计量 | `BackdropBlur.cpp`、`Mesh.cpp`、`BackdropBlurManager.h` |
| 公共接口 | 刷新统计与缓存失效经 `Engine` 门面暴露；上屏前的帧回调与帧缓冲导出 | `BackdropBlurStats`（`morrow/effects/BackdropBlur.h`）、`Engine::invalidateBackdropBlur / getBackdropBlurStats / resetBackdropBlurStats / dumpFrameBuffer`、`EngineEvents::onBeforePresent` |

### 8.2 与设计的差异

| # | 设计（§3） | 实现 | 原因 |
|---|---|---|---|
| 1 | 内容签名的豁免判定用区域（并块后）的 `influence` | 逐面片保存影响区，按逐面片影响区判定 | 并块后的外接矩形会罩住面片之间不在任何影响范围内的空档：落在空档里的视频换帧会白白触发重算（LowCost 档余量 ×2，更容易发生） |
| 2 | `structSig` 覆盖帧参数 / 批次结构 / Transform / uniform / 纹理绑定 / Mesh 身份与规模 | 另计入：批次的 `shaderName`、Mesh 身份与数据修订；材质的 shader / 管线状态（混合开关 / 混合函数 / 剔除 / 深度）/ 纹理绑定身份由既有的批次兼容性哈希 `getBatchCompatibilityHash` 覆盖，不再单列绑定签名 | 批次换 shader、同一 `MeshFilter` 换成修订号恰好相同的 Mesh 对象，原先都识别不到。裁剪区原签名已含。这些变化都不逐帧发生，扩展无性能代价 |
| 3 | P3 后链 6 pass → 5 pass | 仅 Standard 档 5 pass；LowCost 档 L0 在 1/4，RT（½）到 L0 仍需一次降采样，保持 6 pass | ½ 分辨率 RT 只与 Standard 档的 L0 重合 |
| 4 | 区域归并：相互重叠的合并 | 渲染矩形重叠即合并，且被新面片连通起来的区域一并并成一体 | 否则合并后的区域之间仍可能重叠，破坏"区域两两不重叠"的前提 |
| 5 | `BackdropBlurStats` 三项 | 增加 `fullScreenRefreshes` | 验收需要区分"整屏刷新"与"按区域刷新" |
| 6 | P2 `setDynamicRefreshInterval` | 未实施 | 决策 D2：视上板实测后再定 |
| 7 | （设计未涉及）上屏前截取帧缓冲 | 新增 `EngineEvents::onBeforePresent`（本帧画完、`frameNumber` 已推进、尚未上屏时通知）与 `Engine::dumpFrameBuffer` | 末帧截图是 §6 画面验收的手段。原有的帧事件里没有这个时机（`onFrameEnd` 在上屏之后），而帧缓冲回读必须在 swap 之前；渲染设备也只在引擎内部取得到 |
| 10 | demo 四块玻璃、面片 5 个 | demo 另带一块裁剪面板内的玻璃（S3 clipRect 专项），面片 6 个；`--dynamic-outside` 的纹理改放右下角（左下角被裁剪面板占用） | 保留既有的裁剪场景；该场景同时覆盖"面片带 clipRect"与"批次裁剪 ∩ 区域"两条 scissor 路径 |

### 8.3 验证结果（Windows 开发机，1920×1080）

`BackblurDemo --report-json`：Standard / LowCost 各 7 个模式，加 Off 档，共 15 组断言全部
通过，退出码 0。数值表见 [samples/BackblurDemo.md](../samples/BackblurDemo.md)。要点：

- **空间解耦生效**：`--dynamic-outside` 纹理修订号每帧递增（5 帧 → 7），`chainFrames = 2`
  （仅启动期）；同一纹理移到玻璃下（`--dynamic-only`）时 `chainFrames == renderedFrames`，
  模糊不冻结。
- **多区域 + 分级余量生效**：`--avm-layout` 链每帧跑，但刷新区域占屏 448‰（估算
  450‰ ~ 570‰）；关掉设置面板后 32‰。LowCost 档余量 ×2，为 593‰ / 59‰。
- **有效区域规则生效**：`--panel-slide` 面板下滑 90 px 期间链不动，滑出已算区域时整屏
  刷新一次（`fullScreenRefreshes = 1`，`chainFrames = 3` = 启动 2 + 整屏 1），其后 clean。
- **画面**：15 组验收各用 `--screenshot` 导出一张末帧逐一核对——背景（卡片墙 /
  视频条纹）全分辨率直绘且清晰，各面片下模糊正确、圆角完好，裁剪面板的模糊止于
  容器边界，AVM 布局的设置面板与小按钮无缺块、无区域接缝、无 viewport / scissor
  残留；Off 档 tint 降级正常。
- **构建**：MinGW 全量（编辑器 + 全部 demo）与 QNX SDP 8.0 交叉编译（aarch64le）通过，
  公共头门禁（M1 / M3）通过；单元测试通过。全部 demo 与编辑器各运行数秒无崩溃、
  无错误日志（未做与改动前的逐像素对比）。

`--static` 的 `chainFrames` 是 2 而非 §6 计划的 1：首帧之外，字体 / 网格首次就绪还会
带来一次重算。

### 8.4 实施中一并处理的问题

| # | 问题 | 处理 |
|---|---|---|
| 1 | 判脏漏口：批次的 `shaderName` 与 Mesh 身份不在原签名里 | 已补（§8.2 第 2 项） |
| 2 | RT 链创建失败（`beginBackdropPass` 未就绪即返回）时屏幕路径仍会画面片 | `renderBlurQuads` 增加链就绪检查：未就绪则不画面片，退化为无模糊路径 |

### 8.5 未验证与待办

- **目标板未测**：GPU 耗时（R2 的 TBDR 行为）、P3 下 L0 小按钮处细线的闪烁（R10）、区域
  链边缘在高对比运动图案下的表现（R3）。§3.8 / §4 的 MB/帧是名义带宽估算。
- **镜像多屏（P0）**：`QNXPlatform.cpp` 的改动已随 QNX 交叉编译通过，镜像模式下的修复
  未实机验证。
- **滚动容器内的毛玻璃**：裁剪路径由 demo 的裁剪面板场景（静态 + 横向缓动）覆盖，未做
  真实滚动列表下的用例。
- P2 未实施；A-3 / A-4 / A-5 / A-6 未处理。

---

## 附录 A：走读中发现的存量问题（均未上板验证）

| # | 问题 | 位置 |
|---|---|---|
| A-1 | 镜像模式 + 毛玻璃：backdrop 判脏的帧，`unbindRenderTarget()` 回到 FBO 0 而非内容 RT，其后的面片 / 边界以上批次画到了默认帧缓冲；`presentAll` 上屏的是只含清屏色的内容 RT。**已随 P0 修复**（§3.7、§8.1），未实机验证 | `GLRenderDevice.cpp`、`BackdropBlurManager.cpp`、`PresentStage.cpp`、`QNXPlatform.cpp` |
| A-2 | `Mesh` 的修订号在每次 setter 调用时递增：值未变的重复写入同样被判为几何变化，触发无谓的模糊重算。**已修复**（setter 值相同即返回，修订号只在数据真变化时递增） | `Mesh.h`、`Mesh.cpp` |
| A-3 | 链上各 RT 之间直接 `bindRenderTarget` 切换，不经 `unbindRenderTarget`；`samples > 1` 时中间层级的 MSAA 内容不会 resolve 到纹理 | `BackdropBlurManager.cpp`（`drawChainPass`）、`GLRenderDevice.cpp` |
| A-4 | Independent 多窗口且两屏尺寸不同时，两个窗口交替使用同一条 RT 链，`ensureResources` 每帧来回 resize、已算区域全部失效（退化为每帧整屏重算） | `BackdropBlurManager.cpp`、`OffscreenRenderTarget.cpp` |
| A-5 | OES 同一 pmem 指针每帧重新走完整上传路径（2 次 `eglGetProcAddress` + 4 次 `glTexParameteri` + 重新绑定 EGLImage）；缓冲不变时可以跳过 | `GLRenderDevice.cpp`（`upLoadOESTexture`） |
| A-6 | 与 A-1 同类的另一处：`MR3DSceneView::update` 重渲自己的场景后 `unbindRenderTarget()` 回 FBO 0。镜像模式下内容 RT 在 update 阶段之前绑定，3D 视图一旦重渲，该帧其后的 2D 绘制就落到默认帧缓冲、不进上屏内容。未处理（不在本次范围；可按 `FrameState::screenRenderTarget` 同样处理） | `MR3DSceneView.cpp` |

## 附录 B：否决的备选方案

| 方案 | 否决原因 |
|---|---|
| 视频放到边界以上，直接上屏 | 面片固定画在边界以上批次之前，视频会盖住玻璃面板；层序表达不了"视频在玻璃下但不进 RT" |
| 保留回屏合成，动态项在合成之后直绘 | 破坏 z 序：全屏视频画在合成之后会盖住其上的装饰块 |
| 面片直接采样 OES 纹理做模糊，不进 RT | 只在"玻璃下仅有视频一层"时成立，装饰块 / 卡片 / 文字无法参与，不通用 |
| 每面板独立 RT 与模糊链 | 成本随面板数线性增长，原提案 §4 已否决 |
| 逐项脏定位（记录每个渲染项的签名快照，只重算真正变化的区域） | 能把远处 UI 动画也排除，但需要维护项身份表与消失项检测，复杂度明显更高；P1a 的全量 `structSig` 已无回归，留作后续按实测决定 |
| 引擎级局部重绘 / 脏矩形 | 即时模式管线不支持，范围外 |
