# BackblurDemo — Kawase 共享背景模糊与按需刷新

对应源码：`samples/BackblurDemo.cpp`（编译目标同名）。
设计文档：[KAWASE_BACKDROP_BLUR_PROPOSAL.md](../road_map/KAWASE_BACKDROP_BLUR_PROPOSAL.md)
（模糊链与分段渲染）、
[BACKDROP_BLUR_VIDEO_DECOUPLING_PROPOSAL.md](../road_map/BACKDROP_BLUR_VIDEO_DECOUPLING_PROPOSAL.md)
（按需刷新：帧结构反转、空间解耦、区域 RT）。

## 用途

演示 `BackdropBlur` 组件驱动的毛玻璃 / acrylic 背景模糊，覆盖两个阶段的验收场景：

1. **分段渲染语义**：卡片墙置于 `displayLayer = -5`（分段边界以下，属于模糊源）；
   毛玻璃面板在默认层 0；前景清晰条与切换按钮在层 3（边界以上，保持锐利）；
2. **三级半径分级**：轻 8px（L0）/ 中 24px ×2 面板（L1，验证层级内合批）/ 重 56px
   （L2），全部采样同一条共享链，模糊强度肉眼可辨地递增；面板之间不互相出现在
   对方的模糊背景里；
3. **半径动画（双层混合插值）**：`setBlurLevel(0..2)` 往返动画——层级固定、链
   不变，小数部分在相邻层级纹理间插值（每顶点混合因子，动画面片仍合并为
   1 draw）；
4. **裁剪容器**：660px 宽容器内的 900px 模糊面板，溢出部分被精确剪掉（面片按
   `currentClip` 分组施加 scissor），横向缓动验证运行中裁剪；
5. **按需刷新**：背景每帧直绘屏幕；模糊链只在"玻璃下的内容变化"时重算，且只
   重算面片外扩余量后归并出的刷新区域——
   - `--static` 停止全部动画：稳态只剩面片绘制，链不跑；
   - `--dynamic-outside`：动态纹理移到所有玻璃之外，逐帧换内容但链不重算
     （空间解耦）；
   - `--panel-slide`：面板在静态内容上滑动，滑出已算区域时整屏刷新一次，其后
     不再重算（有效区域规则）；
   - `--avm-layout` / `--avm-no-panel`：按 AVM 设计稿布局（两段视频上压 5 个小
     按钮 + 设置面板），验证多区域 + 分级余量；
6. **运行中开/关与档位切换**：按钮翻转 `setEnabled` / 循环 `setQuality`
   （Off / Standard / LowCost），关闭后毛玻璃降级为 tint 半透明面板
   （"关闭 ≠ 删组件"），档位切换懒重建 RT 链。

**动态纹理用例**（默认在面板 A 下）：同一 `Texture`、同一 buffer 指针逐帧原地换
内容，复现视频 / 相机帧的提交路径——落在玻璃影响区内的纹理换帧必须驱动链重算，
否则玻璃下画面冻结。

上采样为 9-tap tent：低分辨率层级放大在近景文字边缘更平滑。

## 运行方式

```bash
BackblurDemo                            # 交互模式：呼吸 + 半径动画 + 动态纹理 + 两枚切换按钮
BackblurDemo --static                   # 背景静止（链稳态不重算）
BackblurDemo --dynamic-only             # 仅动态纹理换内容，且在玻璃下（链必须每帧重算）
BackblurDemo --dynamic-outside          # 动态纹理移到所有玻璃之外（链稳态不重算）
BackblurDemo --panel-slide              # 只留一块玻璃 B2，在静态卡片上下滑 90px
BackblurDemo --avm-layout               # AVM 设计稿布局：视频上压毛玻璃
BackblurDemo --avm-no-panel             # AVM 布局，去掉设置面板
BackblurDemo --quality lowcost          # 1/4 基准链（低配档位）
BackblurDemo --quality off              # 全程退化路径（等价 --no-blur）
BackblurDemo --overlay                  # 启动即开启调试面板（F3 也可切换），
                                        # 可看到 "Blur:6q/10d"（--static 下 6q/5d）
BackblurDemo --report-json              # 限 5 帧（--panel-slide 为 60 帧），输出统计
                                        # JSON 并按模式做验收断言，失败退出码 2
BackblurDemo --frames N --screenshot    # 第 N 帧画完、上屏前导出帧缓冲
                                        # /data/log/framebuffer<uuid>.png
BackblurDemo --fps 60 --frames 1200 --report-json   # 按目标帧率限帧，测帧间隔与 CPU 耗时
BackblurDemo --fps 0 --frames 1200 --report-json    # 不限帧，测真实吞吐
```

各专项模式都可叠加 `--quality standard|lowcost` 分别验收。

`--fps N`：渲染循环的目标帧率，`0` 为不限帧；不指定时用引擎缺省（不限帧，
见下文"帧率与测量"）。

## 统计字段（--report-json）

| 字段 | 含义 |
|---|---|
| `drawCalls` / `batchDrawCalls` | 末帧总 draw call / 其中来自批次管线的部分（含模糊子系统） |
| `backdropQuads` | 末帧提交的模糊面片数 |
| `backdropDrawCalls` | 末帧模糊子系统的 draw = 链 pass（每个刷新区域、每个所需层级 1 次）+ 面片分组；稳态只剩面片。区域内的背景重绘计在 `drawCalls`，不计入本项 |
| `renderedFrames` | 累计：模糊活跃的渲染帧数 |
| `chainFrames` | 累计：实际重算了 backdrop RT + 链的帧数 |
| `fullScreenRefreshes` | 累计：其中按整屏刷新的次数（面片移出已算区域） |
| `regionPermille` | 最近一次刷新的区域面积占屏比（‰），整屏刷新为 1000 |
| `textureRevisions` | 动态纹理的内容修订号（验证纹理确实在逐帧换内容） |
| `avgFrameMs` / `p95FrameMs` / `maxFrameMs` | 帧间隔（相邻两帧起点之间，含限帧等待与 swap 等待）的平均 / 95 分位 / 最大值；跳过启动期 60 帧，总帧数不足 61 时为 0 |
| `cpuMs` | CPU 侧帧耗时（帧起点 → 上屏前：更新 + 提交，不含等待） |
| `measuredFps` | 1000 / `avgFrameMs` |

## 帧率与测量

- 引擎缺省**不限帧**（`EngineOptions::targetFPS = 0`）：帧率由 present（垂直
  同步 / 显卡）决定。配置 `targetFPS = N`（或运行中 `Engine::setFPS(N)`）后，
  每帧结束时 `FPSController` 把帧间隔补足到 1/N：下一帧的目标起点按固定节拍
  推进，长期平均帧率等于目标值；落后超过一帧（卡顿 / 断点）时重新对齐，不追帧。
  Windows 上用高精度等待定时器——`sleep_for` 按系统时钟节拍（约 15.6 ms）向上
  取整，旧实现目标 60 实测不到 40 FPS。
- 开发机实测（240 Hz 屏，单线程渲染）：目标 20 / 24 / 30 / 40 / 50 / 60 / 75 /
  90 / 100 / 120 / 144 FPS 均得到相同帧率（无卡顿的运行，均值与目标相差不到
  0.01 ms）；不限帧时约 240 FPS。偶发的系统级卡顿（数百毫秒）会拉低当次均值，
  属环境噪声，可由 `maxFrameMs` 识别。
- 开发机上**帧率不能反映模糊的 GPU 开销**：不限帧时循环被锁在屏幕刷新率上
  （240 FPS，4.17 ms/帧），CPU 每帧只用 0.5~3.5 ms，模糊开 / 关、各档位帧率相同。
  GPU 收益须上板用 GPU 计数器对比 `--quality off` 与开启；开发机上用
  `--report-json` 的 `chainFrames` / `regionPermille` 确认链的工作量。

## 验收断言（--report-json）

| 模式 | 断言 |
|---|---|
| 默认（呼吸 + 半径动画 + 动态纹理） | `backdropQuads = 6`；`backdropDrawCalls` 9~10（LowCost 10~11）= 链 pass（Standard 5 / LowCost 6：各面板的余量归并成 1 个区域）+ 面片 4~5 组：L0 / L1(B+B2) / L2 / 动画双层组 / 裁剪组（动画恰落在整数层级时并入同层组，少 1）；`chainFrames == renderedFrames` |
| `--dynamic-only` | 同默认：纹理内容修订号必须驱动重算 |
| `--static` | `backdropQuads = 6`、`backdropDrawCalls = 5`（只剩面片）；`chainFrames ≤ 2`（启动期字体 / 网格首次就绪带来的重算） |
| `--dynamic-outside` | 同 `--static`，且 `textureRevisions ≥ frames`（视频没停，链不跑） |
| `--panel-slide` | `backdropQuads = 1`、`backdropDrawCalls = 1`；`fullScreenRefreshes = 1`；`chainFrames = 1 + 2`（整屏 1 次 + 启动期 2 次，其后 clean） |
| `--avm-layout` | `backdropQuads = 6`；`regionPermille` 440~470（LowCost 560~620）；`chainFrames == renderedFrames` |
| `--avm-no-panel` | `backdropQuads = 5`；`regionPermille` 30~45（LowCost 50~70） |
| `--quality off` | `backdropQuads = 0`、`backdropDrawCalls = 0`，且 `drawCalls == batchDrawCalls`（模糊子系统零成本） |

断言区间按 Windows 开发机实测标定；`regionPermille` 的区间对应"多区域 + 分级
余量"的几何估算（LowCost 档基准分辨率减半，同样的屏幕像素余量对应更大的面积）。

## 实测数值

Windows 开发机，1920×1080，2026-12-04。每格为
`drawCalls / backdropQuads / backdropDrawCalls / chainFrames / regionPermille`；
`drawCalls`、`backdropDrawCalls` 取末帧，`chainFrames` 为累计（5 帧，
`--panel-slide` 为 60 帧）。15 组断言全部通过。

| 模式 | Standard | LowCost |
|---|---|---|
| 默认 | 103 / 6 / 10 / 5 / — | 104 / 6 / 11 / 5 / — |
| `--static` | 61 / 6 / 5 / 2 / — | 61 / 6 / 5 / 2 / — |
| `--dynamic-only` | 103 / 6 / 10 / 5 / — | 104 / 6 / 11 / 5 / — |
| `--dynamic-outside` | 61 / 6 / 5 / 2 / — | 61 / 6 / 5 / 2 / — |
| `--panel-slide` | 47 / 1 / 1 / 3 / 1000‰ | 47 / 1 / 1 / 3 / 1000‰ |
| `--avm-layout` | 31 / 6 / 14 / 5 / 448‰ | 35 / 6 / 18 / 5 / 593‰ |
| `--avm-no-panel` | 18 / 5 / 4 / 5 / 32‰ | 21 / 5 / 7 / 5 / 59‰ |
| `--quality off` | 62 / 0 / 0 / 0 / — | — |

读法：

- **空间解耦**：`--dynamic-outside` 的 `textureRevisions` 与 `--dynamic-only` 一样
  逐帧递增（5 帧 → 7），但 `chainFrames` 停在 2（仅启动期）；同一张纹理移到玻璃下
  （`--dynamic-only`）后 `chainFrames == renderedFrames`，模糊不冻结。
- **区域 RT**：`--avm-layout` 链每帧跑，但每帧只重绘约 45% 屏幕面积的背景；去掉
  设置面板后只刷 5 个小按钮周围，约 3%（`--avm-no-panel` Standard 档：
  3 个区域 × 1 个 pass + 面片 1 = 4）。
- **链只跑到所需层级**：面片都在 L0 时只跑 L0 的 1 个 pass；LowCost 档的 L0 在
  1/4，backdrop RT（½）到 L0 多一次降采样——每个刷新区域各多 1 个 draw。
- 动画模式下 `regionPermille` 随帧变化（面板余量归并结果在变），故不设断言。

GPU 耗时与带宽折算须在目标 SoC 实测（见刷新解耦提案 §3.8 / §4 的名义估算）。

## 相关组件与 API

| 名称 | 位置 | 说明 |
|---|---|---|
| `BackdropBlur` | `include/morrow/effects/BackdropBlur.h`、`src/ui/effects/BackdropBlur.cpp` | 组件式 opt-in：`setBlurRadius`（量化到 L0/L1/L2：≤12 / ≤40 / >40 px）/ `setBlurLevel`（连续 0..2，半径动画双层插值）/ `setTintColor` / `setRounding(FollowOwner)`；启用时向共享链提交面片（含 currentClip），关闭时降级为 tint 面板；setter 值真变才请求渲染 |
| `BackdropBlurStats` | `include/morrow/effects/BackdropBlur.h` | 刷新统计（累计帧数 / 链重算帧数 / 整屏刷新次数 / 最近刷新区域占比） |
| `Engine` 门面 | `include/morrow/Engine.h` | `EngineOptions::backdropBlur`（启动档位）、`setBackdropBlurEnabled` / `setBackdropBlurQuality`、`getBackdropBlurStats` / `resetBackdropBlurStats` / `invalidateBackdropBlur`（强制下一帧重算）、`dumpFrameBuffer` |
| `EngineOptions::targetFPS` | `include/morrow/Engine.h` | 渲染循环目标帧率，缺省 0 = 不限帧；`Engine::setFPS` 运行中调整 |
| `EngineEvents::onBeforePresent` | `include/morrow/EngineEvents.h` | 本帧画完、尚未上屏时通知——帧缓冲回读的时机（`onFrameEnd` 在上屏之后） |
| `BackdropBlurManager` | `src/ui/effects/BackdropBlurManager.h`（引擎内部） | 单例：判脏（结构签名 + 内容签名）、刷新区域归并、三级 RT 链、面片分组绘制（9-tap tent 上采样 + 双层插值） |
| shader | `assets/shaders/backdrop*.vert/.frag` | `backdrop_downsample`（降采样）/ `backdrop_kawase`（模糊迭代）/ `backdrop`（tent + 双层插值 + 圆角 + acrylic 混色）/ `backdrop_tint`（降级纯色面板） |

## 注意事项

- 属主面板应使用**透明背景**（模糊面片即面板背景，不透明替换其下的清晰
  内容）；普通子内容叠在其上；
- `tint.a` 是混色强度而非透视度（`结果 = mix(模糊背景, tint.rgb, tint.a)`）；
- 模糊源只包含分段边界以下的内容；边界以下的内容每帧照常直绘屏幕，玻璃下的
  视频流不会被模糊缓存冻结；
- 层内半径不连续可调（分级量化）；
- 裁剪容器内的模糊：面片按 clipRect 施加 scissor；判脏重算时 RT 段的 scissor 为
  "批次裁剪 ∩ 刷新区域"；
- `MR3DSceneView` 的画面在 update 阶段直绘屏幕，不进模糊源：玻璃压在 3D 画面上
  时，模糊到的是其下的 2D 内容（未做组合用例验证）；
- 引擎看不到的内容变化（例如生产者原地写 OES 缓冲、但应用没有逐帧调
  `setTextureData`）需要调用 `Engine::invalidateBackdropBlur()`；
- 时间解耦（玻璃下的动态内容允许模糊落后 N 帧）未实施：玻璃下的视频仍按视频
  帧率重算，只是每次只算各面片周围的区域。
