# 字形图集分页与异步生成方案（Font Atlas Paging & Async Proposal）

> **状态**：已实施（2026-12-10，M1–M4 + 描边/柔化特效；实施记录与偏差见 §10）
> **基线**：`dev` @ `c50abb4`（2026-12-08）；文中行号均以该提交为准
> **日期**：2026-12-10
> **承接**：
> - [PERFORMANCE_OPTIMIZATION_ROADMAP.md](../road_map/PERFORMANCE_OPTIMIZATION_ROADMAP.md)：T-1 字形上传脏矩形化（未实施，曾随 M2 整体回撤）、S-5 备注"扩容改为新增页而非全量重建"、T-2 量产预烘焙
> - [OPTIMIZATION_DIRECTIONS.md](../road_map/OPTIMIZATION_DIRECTIONS.md) 第 18 条与 [TextFont_Optimization_Status.md](../analysis/TextFont_Optimization_Status.md) §2.1 / §2.5 / §2.6（Atlas 分页和回收、Atlas 抖动、统计，三项均为 ❌）
> - [TEXT_SHADOW_DESIGN_PROPOSAL.md](TEXT_SHADOW_DESIGN_PROPOSAL.md) §5.3：图集内存 / 上传量的缓解项"单通道 R8"

---

## 0. 结论先行

SDF 的编码与解码部分不需要动：coverage + EDT 对任意字体稳定，单一参考字号（44px）支持任意目标字号。问题集中在**图集运行时**，四件事互相放大：

| # | 现状 | 后果（开发机实测 / 按实测推算） | 改法 |
|---|---|---|---|
| 1 | 字形在主线程同步生成（`DynamicFont.cpp:71-88`） | 首屏 300 个不同汉字 = 主线程 **51–61 ms** | 工线程生成，主线程只做度量与装箱（≈2 µs/字） |
| 2 | 每个引入新字形的 Label 布局都**整图**上传一次（`MRLabel.cpp:321` → `FontTexture.cpp:60`） | 每次主线程先把整图拷进像素池：1024² 是 4 MiB / 0.16–0.21 ms，2048² 是 16 MiB / 0.63–0.85 ms；渲染线程再整图 `glTexSubImage2D`。首屏有 L 个这样的 Label 就是 L 次 | 每页每帧 ≤ 1 次**子区域**上传，无新增不上传 |
| 3 | 图集放满即翻倍扩容并全量重建，无上限、无淘汰（`DynamicFont.cpp:248-292`） | 1024² 只装 **298** 个汉字：首屏 300 字必扩容一次，已缓存的 298 字全部重生成（再 +54 ms 量级），镜像涨到 16 MiB；2,000 字扩两次到 4096²，CPU + GPU 各 64 MiB，此后每次上传主线程拷 64 MiB（4.4–5.3 ms） | 固定 1024² 分页，按需增页；8 页封顶后回收 |
| 4 | RGBA8 图集，单值复制进 4 个通道（`FontTexture.cpp:15,39-42`） | 每字 12.9 KB；1024² 占 CPU 4 MiB + GPU 4 MiB | 单通道 R8——设备层已支持，不需要改渲染器 |

四项落地后的首屏 300 字（开发机口径，目标板待测）：主线程文本开销从"约 100–120 ms 生成 + L 次整图拷贝 + 驻留 32 MiB"降到"约 0.6 ms 度量装箱 + 每页至多 1 次子区域上传（整页 1 MiB 的暂存拷贝也只有 0.02–0.04 ms）+ 驻留 4 MiB（2 页）"，字形生成全部移出主线程与渲染线程。

四项里 **2 和 4 可以先行独立落地**（不改线程模型、不改 shader、画面零差异），然后再做分页与工线程。

---

## 1. 目标与约束

| # | 约束 |
|---|---|
| G1 | 字形生成（光栅化 + EDT）不在主线程、渲染线程执行；冷启动路径上主线程只做度量与装箱 |
| G2 | 每个图集页每帧至多上传一次子区域；没有新增字形就不上传 |
| G3 | 图集按需增页，不扩容、不重建已有字形；单字体显存有上界 |

> 本文中的"主线程"指运行 `Engine::render()` 的线程（UI 更新与命令编码），"渲染线程"指执行 GL 命令的线程。

不在范围内：SDF 编码常量（参考字号 44 / spread 8 / onedge 128 / 16 单位每像素）、公共文本 API、字体格式支持。

---

## 2. 现状事实（已对照代码核实）

| # | 事实 | 出处 |
|---|---|---|
| F1 | `GetGlyph` 未命中即同步生成（光栅化 + EDT） | `DynamicFont.cpp:71-88`、`153-246` |
| F2 | 生成结果先入 `m_pendingUploads`；`FlushPendingUploads()` 把各区域写进整图镜像后调 `FlushToGPU()` | `DynamicFont.cpp:235`、`301-310` |
| F3 | `FlushToGPU()` 以**整图尺寸**调 `updateSubTexture2D`；代理侧按区域字节数把源数据整块拷进像素池缓冲 | `FontTexture.cpp:48-62`、`RenderDeviceProxy.cpp:492-510` |
| F4 | `FlushPendingUploads()` 的调用点：每个 Label 布局结束、富文本布局结束各一次 | `MRLabel.cpp:321`、`MRRichTextLabel.cpp:432`、`DynamicFont.cpp:116,316` |
| F5 | 图集放满即宽高 ×2：替换纹理对象、版本号 +1、所有已缓存字形同步重新生成；无上限检查、无淘汰 | `DynamicFont.cpp:248-292` |
| F6 | 共享该字体的所有 Label 在 `update` 里比对图集版本号，不一致就重新布局 | `MRLabel.cpp:172-175` |
| F7 | 图集 RGBA8 + LINEAR；`UpdateRegion` 把单值写进 4 个通道 | `FontTexture.cpp:13-19`、`32-46` |
| F8 | 设备层已支持单通道：`PixelDataFormat::R` → `GL_RED`、每像素 1 字节、`ImageType::TEXT` 解包对齐 1；两个字体 shader 本来就只取 `.r` | `OpenglUtils.cpp:14-15,37-38`、`PixelFormat.cpp:26`、`GLRenderDevice.cpp:381`、`font.frag:19`、`font_shadow.frag:32` |
| F9 | `updateSubTexture2D` 支持 x/y/w/h 局部更新，源数据须按区域宽度紧密排列 | `RenderDeviceProxy.cpp:492-510`、`GLRenderDevice.cpp:373-392` |
| F10 | `Texture` 的句柄 / 信息 / 数据成员是 protected，`render()` 是 virtual；`Material::apply` / `applyBatch` 对每张纹理先 `render(nullptr)` 再 `bindTexture` | `Texture.h:114,145-148`、`Material.cpp:374-384,436-444` |
| F11 | `Texture::m_revision` 私有，只有各 setter 递增；背景模糊的内容签名依赖它；`FontTexture` 更新图集内容时不递增 | `Texture.h:152`、`Material.cpp:585-591`、`BackdropBlurManager.cpp:334-337` |
| F12 | 材质可绑定多张命名纹理：按 `m_textureMap` 逐个分配纹理单元，并把单元号写进同名 sampler uniform；合批相等性比较的是纹理对象身份 | `Material.h:184`、`Material.cpp:374-384`、`447-469` |
| F13 | 纹理单元上限 8，超出的绑定被静默丢弃 | `GLRenderDevice.h:178`、`GLRenderDevice.cpp:338-339` |
| F14 | 文本网格顶点 z 恒为 0；`font.vert` 直接用 `vec4(a_position, 1.0)` 做变换，`font_shadow.vert` 透传 `a_position.z`；读网格顶点的只有 `VertexArray` | `MRLabel.cpp:41-44`、`font.vert:12`、`font_shadow.vert:10`、`VertexArray.cpp:188` |
| F15 | `GetGlyph` / `GetMetrics` 的直接消费方只有 `MRLabel` 与 `MRRichTextLabel`（`MRTextEdit` / `MRLineEdit` 内含 `MRLabel`） | `MRLabel.cpp:249-266,397`、`MRRichTextLabel.cpp:380-394`、`MRTextEdit.cpp:21` |
| F16 | 渲染线程唤醒通道可跨线程调用：`requestRender()` = 原子置位 + `wakeEventLoop()`；`MainThreadDispatcher` 的唤醒回调走的正是它 | `RenderingThread.cpp:21-29`、`Engine.cpp:98-103`、`QNXInputProvider.cpp:222-228` |
| F17 | 帧循环：空闲门 → `drain()` → `onFrameBegin` → Tween → 每窗口 `updateWidgets` → `commitRenderPass` → `endFrame`；两次 `endFrame()` 之间入队的命令按序执行 | `Engine.cpp:335-424` |
| F18 | 关停协议五阶段：阶段 2 释放字体管理器，阶段 3 同步渲染线程，阶段 4 审计存活 GPU 资源应为 0 | `Engine.cpp:139-197`、`GlobalObject.cpp:14-22` |
| F19 | 引擎里三套并存的临时线程机制、没有共享线程池：`Thread` / `ThreadPool`（无人使用）、分离的 `std::thread`（GLTF）、`std::async`（默认字体预读）；引擎代码里没有任何线程优先级设置 | `Thread.h`、`GLTFLoader.cpp:31-37`、`FontManager.cpp:129-137` |
| F20 | EDT 每个字形分配 11 + 4×(W+H) 个临时 vector，用 `long long` 与 `std::lround` | `FontUtils.cpp:16-81`、`129-180` |

由 F3 + F4 + F7 直接得到的两条推论：

- **"首屏文案多时把初始图集设成 2048"（`Engine.h:73-75`）在现状下是双刃剑**：它把扩容推迟到约 1,190 字之后，但每个带新字的 Label 布局都要主线程拷 16 MiB（0.63–0.85 ms）、渲染线程整图上传 16 MiB，并且从第一个字起就驻留 32 MiB。
- **`ARCHITECTURE.md:433` 的"脏区增量上传"与代码不符**：当前每次都是整图。

---

## 3. 实测

开发机（x86-64 桌面 CPU，32 逻辑核，Windows + MinGW GCC 13.1，`-O2`），`MorrowSansCN1.1-Regular.otf`；独立探针直接编译本仓库的 `stb_truetype.h` 与 `FontUtils.cpp`，不经引擎、不经 GL。口径见附录 A。

| 指标 | 数值 |
|---|---|
| 汉字单元（44px 参考字号，含 ±8 spread） | 平均 57.0 × 56.8（3,237 px²），最大边 60 |
| 拉丁单元 | 平均 36.4 × 44.3（1,626 px²） |
| 度量 + 装箱 | 1.8–2.1 µs/字 |
| **单个汉字生成（现实现）** | **0.18–0.21 ms** |
| ├ 光栅化 + 装入单元 | ≈0.02–0.03 ms |
| ├ EDT 两趟距离变换 | ≈0.07–0.09 ms |
| └ 末段逐纹素编码 | ≈0.07–0.09 ms，其中 `std::lround` ≈0.04–0.06 ms |
| 每字堆分配 | ≈470 次 / ≈244 KB（EDT 内 ≈467 次 = 11 + 4×(W+H)） |
| 单个拉丁字形生成 | 0.09–0.10 ms |
| **首屏 300 个不同汉字（单线程，现实现）** | **51–61 ms** |
| 同上，快路径 + 1 / 2 / 4 条工线程 | 33–40 / 18–21 / 9.5–13 ms（墙钟） |
| 快路径单字（复用缓冲 + `int` + 快取整） | 0.12–0.13 ms（−35%），与现实现逐字节一致 |
| 1024² / 2048² 装箱容量 | 298 / 1,190 个汉字 |
| 整图池拷贝（主线程，每次 `FlushToGPU`） | 4 MiB：0.16–0.21 ms；16 MiB：0.63–0.85 ms；64 MiB：4.4–5.3 ms |
| 图集镜像分配 + 清零 | 4 MiB：≈0.85 ms；16 MiB：3.3–3.4 ms；64 MiB：12–13 ms |
| RGBA 展开（`UpdateRegion`） | 1.5–1.6 µs/字 |
| R8 子区域暂存拷贝 | 57×57：0.0002 ms；1024×57：0.0013 ms；整页 1 MiB：0.02–0.04 ms |
| 字体文件 | 8,768,944 字节；热缓存读取 2–10 ms；`stbtt_InitFont` ≈0.5 µs |

**未实测**（需上板）：GL 侧耗时（`glTexSubImage2D` / 空数据 `glTexImage2D`）、目标板单字生成耗时、首屏"引入新字形的 Label 数" L（业务相关）。

### 3.1 首屏 300 个不同汉字的现状账（默认 1024² 图集）

| 步骤 | 主线程 | 渲染线程 |
|---|---|---|
| 生成前 298 个汉字 | 51–62 ms | — |
| 第 299 个字触发扩容：2048² 镜像分配清零 + 重生成 298 字 | ≈3.3 ms + 51–62 ms | 首次 flush 为 16 MiB `glTexImage2D`（未实测） |
| 每个引入新字形的 Label 布局整图上传 | 扩容前 0.16–0.21 ms × L₁，扩容后 0.63–0.85 ms × L₂ | 同字节数的 `glTexSubImage2D`（未实测） |
| 驻留 | CPU 镜像 16 MiB | 显存 16 MiB |

即便只有 60 个不同汉字，主线程生成也有 11–12 ms，已接近一帧（16.7 ms）的全部预算。目标板单核性能低于开发机，数值只会更差。

---

## 4. 设计

### 4.1 总览

```
主线程（Engine::render）                              字形工线程 × N                 渲染线程
──────────────────────────────────────                ───────────────               ─────────────
applyAsyncResults：取走完成队列 → 字形置 Ready → 写页镜像
updateWidgets：MRLabel 布局
  GetGlyph 未命中 → 度量 + 装箱（≈2 µs）→ 登记 Pending → 记入请求
  等待列表里有字刚就绪 → 只重建 Mesh，不重新布局
commitRenderPass：材质绑定页纹理（Texture::render）
  页脏 → 镜像 → 暂存 → 1 次 updateSubTexture2D ─────────────────────────────────► glTexSubImage2D(脏矩形)
dispatchPendingRequests：本帧请求一次性入队 ──►        取任务 → 光栅化 → EDT → SDF
                                                      结果入完成队列 + requestRender()
```

三个要点：

1. **主线程从不光栅化**。每个新字形在主线程只做 `stbtt` 查表与装箱，外加帧首的结果套用。
2. **渲染线程只做子区域上传**。没有新字形的帧没有任何字体相关命令。
3. **工线程不碰渲染设备与主线程对象**。它只读字体字节，产出 SDF 字节。

### 4.2 页

```cpp
class FontPage : public Texture {               // 1024×1024，单通道 R8，LINEAR
public:
    void render(FrameStateSharedPtr) override;  // 句柄无效 → 建句柄 + 只分配显存；页脏 → 一次子区域上传
    // shelf 装箱游标、脏矩形、复用的暂存缓冲
private:
    std::vector<unsigned char> m_mirror;        // 1 MiB，CPU 侧整页镜像
};
```

- **创建**：首个字形到来才建页。显存分配 = `createTexture2D` + `updateTexture2D(pixels = nullptr)`：`glTexImage2D` 空数据只分配不传输（`GLRenderDevice.cpp:416`），`bytes = 0` 时代理侧不拷贝（`RenderDeviceProxy.cpp:484`）。不能走 `Texture::deployTexture()`——它在没有像素时直接返回（`Texture.cpp:302-304`）。
- **内容初值未定义**：只有 `Ready` 的字形会进 Mesh，所以被采样到的一定是已上传的纹素。
- **保留 CPU 镜像**（每页 1 MiB）：脏矩形并集里夹着先前帧已上传的单元，暂存缓冲要按镜像整块拷出（§4.4）；`Texture::debugTexture()` 的导出依赖 CPU 像素指针（`Texture.cpp:289-299`）；页回收时不必清零。
- **容量**：约 298 个汉字 / 约 600 个拉丁字形（后者按平均单元估算）。

**页尺寸：1024² 还是 2048²**

| 维度 | 1024²（定稿） | 2048² |
|---|---|---|
| 每页显存 / CPU 镜像 | 1 MiB / 1 MiB | 4 MiB / 4 MiB |
| 每页容量（汉字） | ≈298 | ≈1,190 |
| 首屏 300 字驻留 | 2 页，CPU + GPU 共 4 MiB | 1 页，共 8 MiB |
| 8 页上限 | ≈2,400 字 | ≈9,500 字 |
| 回收粒度 | ≈300 字 | ≈1,190 字 |
| 每帧上传量 / 采样 / 合批 | 与页尺寸无关（上传量取决于当帧新增字形数） | 同左 |

分页之后页尺寸**不影响**每帧上传量、采样与合批，只影响显存步进与回收粒度。仪表类 UI 常驻字形数百个，1024² 步进更细（首屏后往往只有 1–2 页），所以定稿 1024²。**切换条件**：目标板实测单字体常驻不同字形数长期超过约 2,000（8 页上限留余量）时，把 `FONT_PAGE_SIZE` 改为 2048——只改一个 C++ 常量，shader 只吃归一化 UV，不感知页尺寸。

**格式：R8**。设备层已完整支持（F8），`font.frag` / `font_shadow.frag` 已只取 `.r`，不需要改渲染器与采样公式。相对 RGBA8，上传字节与显存都降到 1/4。

### 4.3 字形记录与装箱

```cpp
enum class GlyphState { Pending, Ready, Failed };

struct FontGlyph {
    // …现有字段不变…
    int32_t page;         // 所在页
    int32_t cellX, cellY; // 页内单元左上角（像素）
    GlyphState state;
};
```

装箱沿用现有逐行 shelf（`ATLAS_PADDING = 1`）。镜像清零，背景纹素为 0（= 距离 −8px，全外），与单元边缘取值连续，双线性不会串到相邻字形。当前页放不下就新建页——**已有字形的 UV 不变，不重建任何 Mesh，也没有任何版本号需要递增**。

`GetGlyph(codepoint, fontSize)`：

1. 命中且 `Ready` / `Pending` → 返回。
2. 未命中 → `stbtt_FindGlyphIndex` + `stbtt_GetGlyphHMetrics` + `stbtt_GetGlyphBitmapBox`，得到 advance 与字形框；装箱、写入字形记录（`Pending`）、追加到请求队列。
3. 立即返回：**几何与 UV 此刻就已确定，后续不会再变**。

> **为什么字形框留在主线程**：它只要约 2 µs，却决定 quad 几何与单元尺寸。若连它也搬到工线程，字形就绪时得重新装箱并改写 UV，所有引用它的 Label 都要重新布局——用复杂度换不到几百微秒。
>
> GlyphSdf 分支共用同一套请求 / 结果接口：`stbtt_GetGlyphSDF` 的单元尺寸同样由字形框 ± padding 决定（`stb_truetype.h:4590-4596`），主线程可以预先装箱。

### 4.4 上传：绑定时脏则上传

每页维护脏矩形（自上次上传以来写入单元的并集）与复用的暂存缓冲。挂点是 `FontPage::render()`：`Material::apply` / `applyBatch` 在绑定每张纹理前都会调 `texture->render(nullptr)`（`Material.cpp:380,440`），此时入队的上传命令必然排在本帧的绘制命令之前，而且与"谁在画"无关——窗口、调试覆盖层、将来的新消费方都自动覆盖。上传后页即干净，同一帧内后续再绑定不再产生命令。

1. 句柄无效：`createTexture2D` + `updateTexture2D(pixels = nullptr)`。
2. 页不脏：返回。
3. 暂存缓冲 ← 镜像的脏矩形区域（按行拷）。
4. `updateSubTexture2D(page, x, y, w, h, staging)`；清脏；`markContentDirty()`。

正确性要点：

- **暂存缓冲必须按镜像整块拷出，不能"清零后只填新单元"**。装箱是顺序追加的，行尾换行时本帧新增单元的并集会跨两行；多条工线程下结果也可能乱序到达，两个已就绪单元之间夹着未完成的单元。并集里含有先前帧的字形，清零会把它们从图集抹掉。
- **`ImageType::TEXT` 必须保留**：它让解包对齐为 1（`GLRenderDevice.cpp:381`），脏矩形宽度为奇数时行才不会错位。
- **"每页每帧至多一次"**：异步模式下结果只在帧首套用，帧内没有新的写入；同步模式下全部生成发生在 `commitRenderPass` 之前。多窗口 + 同步模式是例外：每个窗口至多一次。
- **纹理修订号**：新增受保护的 `Texture::markContentDirty()`，每次上传后调用。现状下图集内容变化总是伴随 Mesh 变化或纹理对象替换，背景模糊缓存"顺带"被刷新；分页 + 异步之后"同一纹理对象、新内容"成为常态，必须显式维护（F11）。

### 4.5 跨页绘制

新字总是进当前页，所以一个 Label 里既有旧页的字又有当前页的字是常态。跨页必须在一个 draw 内解决：

| 环节 | 做法 |
|---|---|
| 顶点 | 文本网格的 `a_position.z` 恒为 0，借它携带页号：`z = 页号` |
| 材质 | 同一字体的 Label 绑定同一组页纹理：`texture`（页 0）、`texturePage1` … `texturePageN`，只绑已存在的页；页数变化时在 `MRLabel::update` 重绑 |
| shader | `flat` 传递页号，`switch` 选择采样器 |
| 合批 | 同字体 Label 的纹理表恒相同，`Material::isEqual` 成立，合批不受分页影响（F12） |

```glsl
// ---- font.vert ----
layout (location = 2) flat out int v_page;
void main() {
    vec3 localPosition = vec3(a_position.xy, 0.0);   // z 携带页号，变换前置 0
    gl_Position = projectionView * instanceModel() * vec4(localPosition, 1.0);
    v_batchID = instanceBatchID();
    v_page = int(a_position.z + 0.5);
    v_texCoord = a_texCoord;
}

// ---- font.frag ----
layout (location = 2) flat in int v_page;
uniform sampler2D u_texture;         // 页 0
uniform sampler2D u_texturePage1;    // 页 1 … u_texturePage7（个数 = FONT_MAX_PAGES）
float sampleSdf(vec2 uv) {
    switch (v_page) {
        case 1: return texture(u_texturePage1, uv).r;
        // case 2 … 7
        default: return texture(u_texture, uv).r;
    }
}
// 解码公式不变：d = (sampleSdf(v_texCoord.st) - SDF_EDGE) * SDF_PX_PER_UNIT
```

- **`FONT_MAX_PAGES = 8`**，来自 `kMaxTextureUnits`（F13）；字体材质没有别的纹理，8 个单元够用。8 页约 2,400 个不同汉字。将来若需更多，把两处同步改到 16 即可（GLES 3.x 保证每阶段至少 16 个纹理单元）。
- **只绑已存在的页**：多数字体只有 1–2 页，逐控件路径的纹理绑定命令数与现状持平。页数变化只发生在新建页的那一帧，所有同字体 Label 在同一帧内重绑，批次重建一次。
- **`font_shadow` 同样处理**：`font_shadow.vert:10` 现在透传 `a_position.z`，必须改为 0；材质绑定同一组页。
- **今后任何读取文本网格 z 的代码都要知道这个约定。** 目前读网格顶点的只有 `VertexArray`（F14）。

### 4.6 字形工线程

- **`GlyphWorker`**：进程级一个，N 条线程（默认 2，`EngineOptions::fontGlyphThreads`；0 = 同步模式）。任务耗尽时线程在条件变量上休眠，不空转。
- **同步模式**（线程数 0）：`GetGlyph` 内联生成，字形立即 `Ready`，上传仍走 §4.4。用于调试、单核目标与截图 / 断言自动化；它也正是前两个里程碑的行为，便于隔离问题。
- **任务**：`{fontId, glyphIndex, cellW, cellH, epoch}`，只带只读数据。每条线程各持一份 `stbtt_fontinfo`（首次用到某字体时 `stbtt_InitFont`，≈0.5 µs）与自己的 EDT 暂存缓冲。
- **结果**：`{fontId, codepoint, epoch, SDF 字节}`，互斥量保护的完成队列；推入后 `requestRender()`。
- **失败处理**：单个任务抛异常或返回失败不得拖垮线程——捕获后该字形标记 `Failed`（按不可见字形处理，只报一次错）。
- **不访问任何渲染设备 API、材质、Mesh**，不持有 `DynamicFont` 的指针；在途任务只持有字体字节的 `shared_ptr`。
- **线程数默认 2**：生成是纯 CPU 工作，开发机上 1 → 2 → 4 条线程接近线性（33–40 / 18–21 / 9.5–13 ms）。目标板核少，更多线程会与主线程、渲染线程争抢 CPU。
- **实施后复核（2026-12-14）**：`fontCache` 的生命周期问题（`stbtt_fontinfo` 持有字体字节裸指针）已修复为 `weak_ptr` + 数据指针校验；`Enqueue()` 每批只调用一次 `notify_one()` 的批量唤醒问题按车机 Cluster 场景（同时显示 <100 字）暂缓。两项细节与复测方法见附录 D（对应 `THREADING_RESOURCE_HANDLE_ASSESSMENT.md` §10 的 10-1、10-2）。

### 4.7 主线程的两个帧挂点

```
m_mainThreadDispatcher->drain();                    // Engine.cpp:373
m_events.onFrameBegin.notify();                     // Engine.cpp:374
FontManager::applyAsyncResults();                   // ← 新增：取走完成队列，字形置 Ready，写页镜像
TweenManager::getInstance().update(m_frameState);
for (每个窗口) { beginRenderPass → updateWidgets → lateUpdateWidgets → commitRenderPass }   // 上传在页首次被绑定时入队
FontManager::dispatchPendingRequests();             // ← 新增：本帧积累的请求一次性入队（1 次加锁 + 1 次通知）
```

- **结果必须在帧首统一套用**：所有 Label 要在同一帧看到同一批就绪字形，懒套用（比如在第一次 `GetGlyph` 时）会让先更新的 Label 与后更新的不一致。
- **请求在帧末派发**：一帧一次加锁；工线程在帧尾与空闲期工作，完成时 `requestRender()` 唤醒主循环。
- **按需渲染**：空闲帧在门控处直接 `continue`（`Engine.cpp:364-370`），两个挂点都不执行；工线程完成时 `requestRender()` 置位并唤醒，下一个迭代即套用结果并出帧。QNX 上 `wakeEventLoop` 契约使等待立即返回（`QNXInputProvider.h:59-64`），延迟不超过一个帧周期。
- **唤醒是现成的跨线程通道**（F16）：`MainThreadDispatcher` 的唤醒回调已在做同一件事，不需要新增同步原语。

**Label 侧**：`createTextMesh()` 只为 `Ready` 的字形生成 quad，并把跳过的字形记进 Label 自己的等待列表。`MRLabel::update` 每帧比对字体的就绪代次，有变化才扫描等待列表（长度 = 本 Label 尚缺的字数），有字刚就绪就只重建 Mesh；列表空了就不再有任何开销。字形就绪前后 advance 不变，**不需要重新布局**。

### 4.8 页满回收

8 页约 2,400 个不同汉字，用满后还需要新字时回收一页：

1. **选页：按存活 Label 的引用计数选**。每个 Label 生成 Mesh 时记下自己用到的页（8 位掩码），布局时向字体登记（`weak_ptr`）。回收时遍历登记表：存活的 Label 为自己用到的每一页 +1，取计数最小的页（并列取最早创建的），顺手清掉已析构 Label 的登记。每次回收遍历一次，O(Label 数)。
   - 不用"最近一次被 Mesh 引用的帧号"：常显文字的 Mesh 建成后长期不重建，所在页的帧号停在建成那一刻，会被当成冷页回收，返回该界面时文字要重新补齐。引用计数没有这个问题——没有存活 Label 引用的页优先被回收，回收对画面无感。
2. 失效：删除该页全部字形记录，重置装箱游标，`glyphEpoch++`。
3. Label：`MRLabel::update` 发现代次变化 → 重新布局；引用了被回收页的 Label 重新请求这些字，走正常请求流程。
4. 纹理**就地复用**，不销毁不重建：页数不变，材质绑定不变，合批不受影响；旧纹素不需要清零，新字形就绪前不绘制。
5. **回收页下一帧帧首才可装箱**：本帧已经更新过的 Label 其 Mesh 还引用着这一页的旧字形，立即复用会让它们显示一帧错误内容。
6. 在途结果带 `epoch`，过期丢弃。

**频率与上限**：首次回收发生在 8 页用满之后；之后每新增约一页容量（≈300 个）的不同字形回收一次，代价是该字体的 Label 重新布局一次。若某一时刻**存活 Label 引用的不同字形总数**超过 8 页容量，会持续回收、重新生成（抖动）。仪表类 UI 远达不到这个量级；出现时的升级路径依次是 `FONT_MAX_PAGES` 8 → 16、页尺寸 1024² → 2048²、纹理数组（§8）。只让引用了被回收页的 Label 重新布局，留作后续优化。

### 4.9 关停

并入现有五阶段协议（F18），在 `GlobalObject::destroyResources()` 首行调用 `FontManager::shutdown()`：置停止标志 → 通知 → `join`，然后才拆除字体与页纹理。`destroy()` 也会调到 `destroyResources()`（`GlobalObject.cpp:28`），两条路径都覆盖，且幂等。

- `join` 之后在途任务已结束，它们本来就只持有字体字节，不引用 `DynamicFont`。
- 页纹理随 `~Texture` 经 `GPUResourceDomain` 删除（`Texture.cpp:63-73`），必须发生在阶段 3 同步与阶段 4 审计之前——这正是把 `shutdown()` 放在阶段 2 首行的原因。
- 工线程从不等待渲染线程或主线程，不引入新的等待链。
- `~FontManager` / `~DynamicFont` 再做一次防御性 `shutdown()`，覆盖引擎先于进程退出而析构的场景。

### 4.10 生成耗时的压缩

单字 0.18–0.21 ms 里光栅化只占 11–13%，其余近 90% 是 EDT（两趟变换、末段编码及其堆分配）。三项**逐字节等价**的改写（开发机上对 2,986 个汉字 + 94 个拉丁字形比对，0 个字节不同）：

| 改写 | 单字耗时变化 | 说明 |
|---|---|---|
| 现实现 | 0.18–0.21 ms | 每字 ≈470 次堆分配 |
| 复用暂存缓冲 | ≈−0.02 ms（约 10%） | 分配不是主要瓶颈 |
| `int` 代替 `long long` | ≈−0.002 ms（约 1%） | 可忽略，顺手做 |
| `std::lround` 换成等价的 double 加法取整 | ≈−0.04–0.06 ms（约 25%） | CRT 函数调用，不是内联指令 |
| **合计** | **0.12–0.13 ms（−35%）** | |

- 满足 G1 靠的是把生成整体搬到工线程；压缩的作用是缩短"文字补齐"的时间与工线程占用。
- **做法**：现实现原样保留，作为比对基准；另提供接口相同的快路径（多一个暂存缓冲参数）。调试开关打开后每个字形两份都算并比对、统计不一致数——仓库没有单测目录，这是唯一确定的在线校验手段。
- 再快只能换算法（输出不再一致）或加工线程，不在本期范围。`std::lround` 的占比来自 x86 / MinGW CRT，ARM 上会有差异。

### 4.11 字体文件读取

- **默认字体**：维持现状——`preloadDefaultFontAsync()` 与 EGL 初始化并行预读，`initialize()` 时汇合（`FontManager.cpp:57-62,129-137`），首帧前已就绪。
- **非默认字体（P2）**：现在 `Engine::addFonts` 在调用线程同步 `fread` 整个文件（`DynamicFont.cpp:22-38`）。改由 `GlyphWorker` 读取、经 `applyAsyncResults()` 零拷贝接管（`AdoptFontData` 已存在），`addFonts` 立即返回。
  - 字体增加加载状态 `Loading / Ready / Failed`。`fonts_internal::getFont()` 在 `Loading` 时也返回字体对象，所以三个消费点都要先判就绪：`MRLabel::update`（未就绪跳过布局，脏标记保持为真，就绪后的下一帧自动完成布局）、`MRRichTextLabel::rebuildLayout`、`getTextExtents()`（未就绪返回 0）。
  - 提供 `Engine::isFontReady(name)`；`EngineOptions::fontAsyncLoad`（默认 true）可退回同步。
  - 同路径按文件路径去重的现状不变。

### 4.12 可观测性

`TextFont_Optimization_Status.md` §2.6 列出的缺口，按新结构补齐。`FontManager` 汇总一份 `FontStatistics`，经 `Engine::getFontStatistics()` 只读暴露，并接入调试覆盖层：

| 类别 | 指标 |
|---|---|
| 字形 | 请求数、缓存命中数、生成数（按同步 / 工线程分开计数）、失败数 |
| 线程 | 主线程上的生成调用次数（线程数 > 0 时恒为 0）、主线程每帧字体相关耗时（套用 + 上传） |
| 上传 | 上传次数、累计字节、单帧最大字节、每页每帧上传次数的最大值 |
| 页 | 当前页数、建页次数、回收次数、各页的存活 Label 引用数 |
| 队列 | 待生成队列长度峰值、字形从请求到就绪的最长 / 平均延迟 |
| 字体 | 文件读取耗时、加载状态 |

---

## 5. 实施步骤

每个里程碑独立可验证、独立合入。吸取 2026-09-19 M2 整体回撤的教训（`PERFORMANCE_OPTIMIZATION_ROADMAP.md` §12）：不与 R-1…R-6 捆绑，逐条落地。

### Step 0 基线（必须最先做）

- Windows 上跑 `TextDemo`（含字号阶梯与阴影）、`ListNavigationDemo`、`DebugDemo`，截图存档。
- 记录：`addFonts` 耗时、冷启动首帧耗时、首帧到首屏文字完整的耗时、首屏期间主线程与渲染线程的单帧最大耗时、首屏字形上传总字节数。
- 条件允许时在目标板同步采集。§6 的前后对比完全依赖这份基线。

### M1 子区域上传 + 单通道（不改线程、不改 shader）

- `FontTexture` 改为 R8 镜像 + 脏矩形 + 暂存缓冲；`render()` 覆写为"脏则上传"；删除整图路径与 `FlushToGPU` / `FlushPendingUploads` / `UpdateRegion` 的外部调用（F4 的四处）。
- `Texture` 增加受保护的 `markContentDirty()`。
- 本阶段图集仍是翻倍扩容，扩容后的新纹理在首次被绑定时一次性上传，行为与现状等价。
- **验收**：画面零差异；新增计数器显示"只新增一个字时上传矩形 = 该字单元（约 3.2 KB）"、静止画面上传命令数为 0。

### M2 固定分页 + 跨页绘制

- 新增 `FontPage`，取代 `ExpandTextureAtlas` / `CreateTextureAtlas` 的扩容逻辑。
- `FontGlyph` 增加页号与单元坐标；`font.vert` / `font.frag`、`font_shadow.vert` / `font_shadow.frag` 改多采样器并置零 z。
- `MRLabel`：顶点写页号、按页绑定、页数变化时重绑；`GetTextureAtlasVersion` 退役。
- **验收**：灌入 600 个不同汉字，页数 0 → 1 → 2 → 3，无字形重建、已有 Mesh 不重建；跨页 Label 渲染正确；同字体连续 Label 仍合为一批。

### M3 工线程生成

- 新增 `GlyphWorker`；`GetGlyph` 改为登记 + 入请求队列；字形状态机；Label 等待列表。
- `Engine::render` 两个挂点；`GlobalObject::destroyResources()` 首行 `shutdown()`；`EngineOptions::fontGlyphThreads`。
- **验收**：线程数 > 0 时主线程生成调用计数为 0；字形就绪前后 Label 不重新布局；按需渲染下静止画面出新字能自动出帧；退出、窗口重建无卡死，阶段 4 审计存活资源为 0。

### M4 回收 + 快路径 + 统计 + 文档

- 页满回收（§4.8）；EDT 快路径 + 调试比对开关（§4.10）；`FontStatistics` + 调试覆盖层（§4.12）。
- **验收**：§6。

### P2（按需）

| 项 | 内容 |
|---|---|
| 非默认字体后台读取 | §4.11 |
| 描边 / 柔化 | 现有实例布局还有空位：`color1` → 描边色，`stateAttr.y/z` → 描边宽度 / 柔化。只改 `FontSSBOLayout` 绑定表与 `font.frag`，实例结构体不变，uniform 变体自动跟随。注意可描边范围受 quad 限制（字形框外扩 8 × sdfScale 控件像素） |
| 屏幕空间抗锯齿带宽 | 现状 `smoothstep(-0.5, 0.5, d × sdfScale)` 的带宽恒为 1 **控件**像素，控件被缩放 k 倍后变成 k 屏幕像素（放大发糊、缩小锯齿）。改为按 `fwidth` 取带宽后恒为 1 屏幕像素，k = 1 时与现状一致。引擎已是 `#version 320 es`，无需新扩展；需上板验证 |
| 显式精度 | `font.frag` 没写 precision，被引擎注入 `precision mediump float`（`MaterialUtil.h:63-70`）；`font_shadow.frag:1` 自己声明了 highp。按 mediump 实现为半精度的 GPU 上，UV 在 1024 宽图集上会量化到约 0.5 纹素。建议 `font.frag` 同样显式 highp，先上板确认 |
| 遗留清理 | `TextTexture.h/.cpp`（`update()` 是空壳，无使用方）、`TextTextureInfo.h`、`FontManager::getTextWidth/Height/NoWrap` 三个恒返回 0 的桩、`DynamicFont::UploadBitmapToTexture`、无调用方的 `CalculateTextWidth` / `EnsureStringGlyphs`、`FontUtils::edt1d / edt2d`、无人使用的 `Thread.h`；`m_aaQuality` / `SetAntialiasingQuality` 已注明不生效 |
| 预烘焙（T-2） | 分页 + 字形表就绪后，离线预生成的图集可以直接作为"预填页"装载（页内容 + 字形记录全 `Ready`），固定文案零运行时生成，动态文案走后续页 |

---

## 6. 验收计划

| 类别 | 用例 | 通过标准 |
|---|---|---|
| G1 主线程 | 首屏 300 个不同汉字 | 主线程生成调用次数为 0；主线程字体相关耗时单帧 ≤ 2 ms、首屏累计 ≤ 5 ms（初始阈值，上板校准） |
| G1 渲染线程 | 同上 | 渲染线程上没有光栅化 / EDT |
| G2 上传 | 静止画面 | 上传命令数为 0 |
| | 只新增一个字 | 每页 1 次上传，矩形等于该字单元（约 3.2 KB） |
| | 首屏 300 字 | 每页每帧上传次数 ≤ 1（计数器断言） |
| G3 分页 | 灌入 600 个不同汉字 | 页数 0 → 1 → 2 → 3；无字形重建；已有 Mesh 不重建 |
| | 8 页用满后继续新增 | 回收引用最少的页；被回收字重新请求并正常显示，无花字、无丢字 |
| 跨页 | 同屏多个跨页 Label | 渲染正确；同字体连续 Label 仍合为一批 |
| 画质 | 字号阶梯 16 / 20 / 24 / 30 / 38 / 64 px；中文长句 + 生僻字；Transform 0.5×–4× 缩放 | 与 Step 0 基线截图一致 |
| 行为 | 字形就绪前后 | 未就绪的字不显示、无花字；就绪后出现；文本宽度、换行、行高、基线位置与改造前一致；没有字刚就绪的 Label 不重建 Mesh |
| | 孤立单个 Label | uniform 变体路径渲染正确 |
| | 带阴影文字 | 阴影与文字跨页一致 |
| 按需渲染 | 静止画面下工线程完成字形 | 自动出帧；就绪到上屏 ≤ 2 个帧周期 |
| 自动化 | 截图 / 断言 | 使用 `fontGlyphThreads = 0` 或 `prewarm`，第 N 帧文字完整、结果可复现 |
| 稳定性 | 多线程模式长跑、反复切页、窗口重建、退出 | 无竞态、无卡死、无泄漏（页数与显存稳定）；关停审计存活资源为 0 |
| 确定性 | 调试比对开关打开跑完上述用例 | 快路径与基准实现逐字节一致 |
| QNX | 真机 | 上述用例通过；单字生成耗时、字体冷读耗时、GL 侧上传耗时上板实测，据此校准阈值 |

回归基线：Step 0 的截图与数据。

---

## 7. 风险与注意事项

1. **文字逐步补齐**（M3 引入的行为变化）。冷启动头几帧文字不完整，补齐时间取决于工线程数与目标板单字耗时。缓解：`FontManager::prewarm(fontName, text)` 在渲染循环开始前预生成首屏文案；自动化用同步模式。
2. **`a_position.z` 被借作页号**。`font` 与 `font_shadow` 两个 shader 都必须在变换前把 z 置 0，否则字形会因深度不同而排序错乱。
3. **页纹理创建时不清零**，依赖"只绘制 `Ready` 字形"这一不变量。调试时若看到花字，先查是否有路径在字形就绪前把它放进了 Mesh。
4. **暂存缓冲的组成方式**（§4.4）是最容易写错的一处：清零后只填新单元会让先前帧的字形消失，且只在行尾换行或多线程乱序时复现。
5. **工线程与关停**。遵守 §4.9 的顺序；工线程不得新增任何对渲染线程的等待。
6. **与主线程争抢 CPU**。目标板核少时工线程会拖慢主线程与渲染线程。引擎目前没有任何线程优先级设置（F19），是否需要在 QNX 上把工线程降优先级，上板看数据再定。
7. **C++ / shader 常量一致**是既有要求，新增一条：`FONT_MAX_PAGES` 与 shader 采样器个数必须一致，且不超过 `kMaxTextureUnits`。
8. **`sdfScale` 缺省为 0**（`SSBOFieldBinding.cpp:19`）会把整个 quad 画成 50% 灰。现有消费方都会设置；新增消费方（如描边）要保持。
9. **GlyphSdf 分支对 CFF / OTF 中文字体不可靠**（三次贝塞尔未被处理，`stb_truetype.h:4486-4495,4615-4672`），保持默认 BitmapEdt。
10. **GL 侧耗时未实测**：子区域 `glTexSubImage2D`、空数据 `glTexImage2D`（个别驱动可能有一次清零开销）、每次上传后的一次 `glGetError()`（`GLRenderDevice.cpp:387`）。
11. **T-1 曾随 M2 回撤**，根因未定位（`PERFORMANCE_OPTIMIZATION_ROADMAP.md` §12）。M1 只动 `FontTexture` 与四处调用点，范围比当时更小，仍须单独验证后再进下一条。
12. **容量上限**。存活 Label 引用的不同字形总数超过 8 页容量（≈2,400 个汉字）时会持续回收、重新生成（§4.8）。产品形态若属于长文本阅读类，应在集成前把 `FONT_PAGE_SIZE` / `FONT_MAX_PAGES` 这两个编译期常量调大一档，而不是上线后再调。
13. **字形工线程的批量唤醒（暂缓）**。`GlyphWorker::Enqueue()` 当前只发 `notify_one()`，见附录 D.1；默认 2 线程时，首屏一次性入队的大批字形可能只由一条线程算完。车机 Cluster 场景暂不处理，后续批量文字场景再按附录 D.1 修复并重测。
14. **字体缓存的生命周期（已修复）**。`WorkerLoop()` 的 `fontCache` 曾保存带字体字节裸指针的 `stbtt_fontinfo`；现改为 `weak_ptr` + 数据指针校验并清理失效项，见附录 D.2。

---

## 8. 决策记录

| # | 事项 | 结论 | 落点 |
|---|---|---|---|
| 1 | 页尺寸 | 1024²；常驻字形数长期超过约 2,000 时改 2048 | §4.2 |
| 2 | 页格式 | 单通道 R8，保留 1 MiB CPU 镜像 | §4.2 |
| 3 | 页上限 | 8 页，用满后按存活 Label 的引用计数回收，纹理就地复用 | §4.5、§4.8 |
| 4 | 上传挂点 | 页纹理被绑定时脏则上传，不新增帧循环挂点 | §4.4 |
| 5 | 字形生成线程 | 工线程，默认 2 条；0 为同步模式 | §4.6 |
| 6 | 度量与装箱 | 留在主线程，字形就绪不改 UV、不重新布局 | §4.3 |
| 7 | 首帧是否等待字形 | 不等待；需要首帧带字的场景用 `prewarm` | §7-1 |
| 8 | 帧挂点 | 帧首套用结果、帧末派发请求，共两处 | §4.7 |
| 9 | 生成算法 | 现实现保留作比对基准，另提供逐字节一致的快路径 | §4.10 |
| 10 | 默认字体读取 | 维持"并行预读 + 初始化时汇合"，首帧前就绪 | §4.11 |
| 11 | 编码常量与公共 API | 不变 | §1 |

待上板后定：性能阈值校准、工线程优先级、`font.frag` 显式 highp。

**未采用的备选**

| 方案 | 问题 |
|---|---|
| 只调大初始图集（现状建议的 2048） | 把问题推迟到约 1,190 字之后，每次上传的主线程拷贝与显存驻留都 ×4（§2 推论） |
| 只做脏矩形上传（T-1 原范围） | 只解决问题 2；扩容重建与主线程生成仍在。路线图在 S-5 里已注明"扩容改为新增页" |
| 纹理数组（`sampler2DArray`） | 运行时最干净（1 个采样器、不受 8 页限制），但要改设备层：新的纹理目标、`glTexImage3D` / `glTexSubImage3D`、新命令；层数需一次定死，与按需增页冲突。超过 8 页时再评估 |
| 跨页 Label 拆成多个渲染项 | `MeshRenderer` 固定取第一个 `MeshFilter`（`MeshRenderer.cpp:24-31`），需要子控件承载；draw 数随 Label 数线性增长 |
| 只靠预烘焙（T-2） | 覆盖不了动态文案；与运行时路径互补而非替代（见 P2） |

---

## 9. 既有文档待同步

| 文档 | 位置 | 问题 | 处理 |
|---|---|---|---|
| `ARCHITECTURE.md` | :433 | 写"脏区增量上传（FontTexture）"，实际是整图上传 | M1 落地后改为"每页每帧至多一次子区域上传" |
| | :442-443 | "图集扩容触发整图重建，`fontAtlasInitialSize` 可预分配" | M2 落地后改写为分页说明 |
| `TextFont_Optimization_Status.md` | :13、:108-113 | 仍描述"初始 512×512""各字号独立创建 `DynamicFont` 实例"，与单一参考字号 + 1024² 的现状不符 | 按 SDF 现状重写；§2.1 / §2.5 / §2.6 的状态随 M1–M4 更新 |
| `PERFORMANCE_OPTIMIZATION_ROADMAP.md` | :97、:471 | T-1"未实施（曾实施已回撤）"；"全量分页机制仍可等" | 本方案是 T-1 的重做范围（扩大为分页 + 异步），落地后更新状态 |
| `FontUtils.h` | :14 | 引用 `tools/sdf_compare.cpp`，仓库内不存在该文件 | 删除引用或补入工具 |
| `Engine.h` / `DynamicFont.h` / `FontManager.h` | `Engine.h:73-75` 等 | "CJK 首屏文案多时建议 2048"（§2 推论） | M1 后该建议不再必要；M2 后 `fontAtlasInitialSize` 退役或改为页尺寸 |

---

## 附录 A：实测口径

- 开发机：x86-64 桌面 CPU（Intel Family 6 Model 183，32 逻辑核），Windows，MinGW GCC 13.1，`-O2`。
- 字体：`assets/fonts/MorrowSansCN1.1-Regular.otf`（8,768,944 字节）。字形集合：`U+4E00` 起步长 7 等间隔采样 2,986 个汉字 + 可见 ASCII 94 个。
- 独立探针：直接编译本仓库的 `src/extern/common/stb_truetype.h` 与 `src/fonts/FontUtils.cpp`，逐字复刻 `GenerateGlyphToAtlas` 的 BitmapEdt 分支与逐行装箱；不经引擎、不经 GL。每项取多次运行的最小值，4 次运行间离散约 ±10%，表中给出区间。
- 快路径与现实现的比对：对全部 2,986 + 94 个字形逐字节比较，0 个字节不同（两个变体：仅复用缓冲；复用 + `int` + 快取整）。
- 分项计时口径：光栅化含单元装配（清零 + 拷入）；"EDT 两趟"含两次带源追踪的 2D 变换；"末段编码"含 `sqrt`、覆盖率查表、`boundaryTexel` 与取整。
- 工线程墙钟含派发与结果汇总，不含线程创建（常驻线程）。
- 上传成本只测 CPU 侧：整图池拷贝对应 `RenderDeviceProxy::updateSubTexture2D` 的 `buf->assign`；GL 侧未测。
- 探针源码未入库，建议随 M1 放入 `probes/`，作为 EDT 改动的离线回归。

## 附录 B：常量对照

| 常量 | 值 | 说明 |
|---|---|---|
| `REFERENCE_FONT_SIZE` | 44.0f | 不变（`DynamicFont.h:28`） |
| `SDF_SPREAD` / `SDF_ONEDGE` / `SDF_PIXEL_DIST_SCALE` | 8 / 128 / 16.0f | 不变（`DynamicFont.h:142-144`） |
| `ATLAS_PADDING` | 1 | 不变（`DynamicFont.h:148`） |
| `FONT_PAGE_SIZE`（新增） | 1024 | 页边长；shader 不感知 |
| `FONT_MAX_PAGES`（新增） | 8 | 与 shader 采样器个数一致，≤ `kMaxTextureUnits` |
| `fontGlyphThreads`（新增） | 2 | `EngineOptions`；0 = 同步模式 |

---

## 附录 C：实施记录（2026-12-10）

P1 四个里程碑 + 描边/柔化特效全部落地，提交序列（本地 dev 分支，未推送时以 `git log` 为准）：

| 提交 | 内容 |
|---|---|
| `47a7cf8` | M1：单通道 R8 + 脏矩形子区域上传（绑定时惰性上传），删除整图路径 |
| `00ad76f` | 本方案文档 |
| `9863c60` | M2：固定 1024² 分页 + 跨页单 draw 绘制（顶点携带页号，多采样器） |
| `f011238` | M3：字形工线程异步生成 + 帧首套用 / 帧末派发 + 关停接入（顺带删除死代码 TextTexture） |
| `e664cf0` | M4：页回收（Label 引用计数 + 隔离）+ EDT 等价快路径 + FontStatistics |
| `04eb627` | 描边/柔化特效（font shader 逐实例参数）+ TextDemo 特效展示 |

**验证**：Windows/OpenGL（MinGW g++ 13.1，-O2）编译通过含公共面两道门禁；
仓库内快路径与参照实现对 10,077 个字形（拉丁 + CJK + 符号全块步进采样）逐字节
比对 0 差异；探针口径见附录 A。§6 验收计划中的目标板（QNX 真机）用例与
Step 0 基线截图对比待执行。

**与方案的偏差（经实现修正）**：

1. **页回收选页**：按存活 Label 的页掩码引用计数（`MRLabel::createTextMesh`
   登记 / 析构注销），并列取最早创建的页；方案 §4.8 的"记录最近引用帧号"
   未采用——常显文字的 Mesh 建成后长期不重建，按帧号会把热页误判为冷页。
2. **回收隔离**：零引用页立即复用；仍被引用的页隔离到下一帧帧首
   （`OnFrameBegin` 清除），隔离帧内该页不可装箱——极端情况下（8 页全部被
   存活 Label 引用且回收页之外无空间）单个字形延迟到下一帧，下次布局自愈。
3. **代次拆分**：就绪代次（`GetGlyphReadyEpoch`，等待列表 Mesh 级重建）与
   布局代次（`GetGlyphLayoutEpoch`，页回收整次重布局）分开，避免每批字形
   就绪都触发全量重布局。
4. **上传挂点**：落在 `FontPage::render()`（材质绑定前调用），帧循环只新增
   帧首 `applyAsyncResults` / 帧末 `dispatchPendingRequests` 两个挂点，比
   方案 §4.7 的草图少一个上传挂点。
5. **`fontAtlasInitialSize` 保留字段、标记废弃**（公共 API 兼容）， plumbing
   全部移除；`FontManager::setInitialAtlasSize` 删除。
6. **同批落地 P2 项**：描边 / 柔化（`color1` + `stateAttr.y/z`）、
   `font.frag` 缺省防护（sdfScale 为 0 的灰盒隐患）、死代码清理
   （TextTexture / 桩接口 / `FontUtils.h` 失效引用）。屏幕空间 AA 带宽
   （fwidth）与显式 highp 未做，留待上板评估。

## 附录 D：实施后复核补充（2026-12-14）

复核基线 `dev` @ `7b7e378`，仅做源码走查；对应 `THREADING_RESOURCE_HANDLE_ASSESSMENT.md` §10
的 10-1、10-2。当前实现的可观测性（`FontStatistics`）尚未包含每线程任务数与排队延迟，
建议与下面的修复一并补上，作为复测依据。

**实施状态（2026-12-14）**：D.2 已修复并随本轮落地；D.1 按车机 Cluster 场景（同时显示 <100 字）
暂缓；D.3 观测项未实施。

### D.1 单次批量入队只唤醒一条工线程

【代码】`GlyphWorker::Enqueue()`（`src/fonts/GlyphWorker.cpp:78-94`）在把整批任务放入
`m_queue` 后只调用一次 `m_cv.notify_one()`（`:93`）；`FontManager::dispatchPendingRequests()`
每帧最多调用一次 `Enqueue()`（`src/fonts/FontManager.cpp:195-218`）。工线程被唤醒后，
因为谓词 `m_stopping || !m_queue.empty()` 持续为真，会连续从队尾取任务直到队列为空
（`GlyphWorker.cpp:137-149`），其余工线程不会因"还有任务"被显式唤醒。默认 `fontGlyphThreads = 2`
时，同一帧产生的一批新字形（如首屏 CJK 文案）通常由一条线程串行处理。

- **修复方向**：队列由空变非空（或入队数量大于当前可唤醒线程数）时改用 `notify_all()`；
  默认线程数很小，惊群成本可忽略。若以后线程数增大，可改为按任务数唤醒或每线程独立信号量。
- **影响**：不改变正确性，但会让 §4.6 的线程扩展结论在"单批任务"场景下不成立；需要重测。
  修复时应把任务分配策略（目前从 `m_queue.back()` 弹出，LIFO）一并确认，避免持续入队时
  老任务长期饥饿。
- **验收建议**：一次 `Enqueue()` 100 个互不重复字形，统计每条工线程完成的任务数（在
  `Result` 或统计结构里记录 worker index）。当前预期一条线程完成全部、另一条为 0；
  修复后两条应均有任务。再与 `fontGlyphThreads = 0` 的同步耗时对比。

### D.2 `fontCache` 中的 `stbtt_fontinfo` 指向字体字节

【代码】`WorkerLoop()` 每线程维护 `std::unordered_map<const std::vector<unsigned char>*, stbtt_fontinfo> fontCache`
（`GlyphWorker.cpp:135-136`），以 `task.fontData.get()` 为键，首次命中时
`stbtt_InitFont(&info, task.fontData->data(), 0)` 后把值拷入缓存（`:158-168`）。
`stbtt_fontinfo` 的 `data` 成员是".ttf file"指针（`src/extern/common/stb_truetype.h:716`）。
`Task::fontData` 的 `shared_ptr` 只保证任务执行期间存活；任务结束后缓存中的指针仍然保留，
且当前没有任何淘汰或字体代数校验。

风险路径：应用运行中卸载一个字体 → 字体字节的最后一个 `shared_ptr` 释放 → 之后加载的新字体
恰好在该地址分配新数据 → 旧键命中的 `stbtt_fontinfo` 指向已失效内存，生成的 SDF 可能是
垃圾或触发越界读取。即便地址没有复用，缓存也会保留不再使用的条目。

- **修复方向**：缓存项改存字体数据的 `weak_ptr`（不要强持有整份字体字节），每次命中前
  `lock()` 校验，失效则重新初始化并替换条目；或给 `Task` 增加字体数据代次/epoch，缓存按
  `(fontId, epoch)` 索引。键仍可用数据地址，但必须有失效校验。
- **验收建议**：在字体增删场景中反复加载/卸载不同字体并重新请求字形；Debug/ASAN 构建下
  运行，确认不读取已释放内存且字形结果与新字体一致。

**已实施（2026-12-14）**：`GlyphWorker.cpp` 的每线程缓存改为 `CachedFont { weak_ptr owner;
const unsigned char* data; stbtt_fontinfo info; }`，命中时同时校验 `weak_ptr` 存活与 `data`
指针一致；失效项在重建缓存前清理，不再强持有字体字节。

### D.3 建议补充的观测

- 每线程累计处理任务数、当前排队任务数、任务从入队到完成的峰值/平均延迟；
- 便于确认 D.1 的修复是否真的让两条线程并行，以及 `fontGlyphThreads` 在目标板上的收益拐点；
- 与现有 `FontStatistics`（`include/morrow/FontStatistics.h`）一起经 `Engine::getFontStatistics()`
  暴露，避免为目标板观察引入临时日志。
