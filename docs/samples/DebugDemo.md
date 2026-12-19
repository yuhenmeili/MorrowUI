# DebugDemo

- 对应源码：`samples/DebugDemo.cpp`
- 编译目标：`DebugDemo`
- 拆分说明：本 demo 的能力原内嵌在旧 `ImageDemo` 中，现独立出来专门演示引擎调试设施

## Demo 用途

集中演示 `Engine` 的调试 / 观测设施，同时提供一个**合批回归验收基准**：

| 设施 | 用法 | 说明 |
|---|---|---|
| 批渲染统计 JSON | `--report-json` | 退出时输出 `batchStatistics`，并断言合批预期，失败返回码 2 |
| 帧数限制 | `--frames N` | 渲染 N 帧后退出，适合自动化 / 截图测试 |
| 按需渲染 | `--request-render` | 无脏事件不重绘，验证 request-render 路径 |
| 调试 overlay | `--overlay` 或运行中按 **F3** | 屏幕上显示 FPS / 批次 / draw call |
| 场景 dump | `--scene-dump-dir PATH` + 触发 | Widget 树全量 JSON（类型/显隐/变换/组件列表/控件详情），文件名带时间戳+帧号 |

### 场景 dump 触发方式

- **Dump 按钮**（Windows 主要方式）：非 `--report-json` 模式下场景左上角有
  Dump 按钮，点击即调 `Engine::writeSceneDump()`；
- **触发文件**（QNX 主要方式）：轮询**默认开启**（`EngineOptions::
  sceneDumpTriggerEnabled`），外部 `touch <dump目录>/trigger-<pid>`（寻址
  单进程，pid 见启动日志）或 `touch <dump目录>/trigger`（广播：该目录下
  所有启用的进程都响应）触发，延迟 ≤1 帧——台架/车机复现问题时无需重启
  进程即可抓取现场；相比信号通道不占用 SIGUSR1、无宿主 handler 冲突与
  EINTR 风险，多实例场景稳定；
- **headless 自动触发**：`--scene-dump-frame N` 在第 N 帧末自动 dump 一次，
  配 `--frames` 做无头验证；
- 也可在应用代码里直接调 `Engine::writeSceneDump(dir)` /
  `Engine::requestSceneDump()`（线程安全，主循环下一帧执行）。

## 启动参数

```text
DebugDemo [options]
  --report-json                    print batch statistics JSON and assert batch acceptance
  --frames N                       stop after N frames
  --request-render                 on-demand rendering mode
  --overlay                        start with the debug overlay visible (F3 toggles)
  --scene-dump-dir PATH            scene dump JSON output directory
  --scene-dump-frame N             write a scene dump after frame N (headless verification)
```

## 运行方式

```bash
cmake --build build --target DebugDemo --parallel 8

# 最常用：跑 5 帧输出统计并验收
./build/DebugDemo.exe --frames 5 --report-json

# 打开调试 overlay + 点击 Dump 按钮导出场景 JSON
./build/DebugDemo.exe --overlay --scene-dump-dir ./out

# headless：第 3 帧末自动 dump，跑满 5 帧退出
./build/DebugDemo.exe --frames 5 --scene-dump-dir ./out --scene-dump-frame 3
```

## 验收基准

场景刻意保持简单且确定：**10 张共享同一纹理的 `MRImage` + 1 个带阴影的 `MRColor`
+ 1 个带阴影的 `MRImage`**。桌面 GL（SSBO 可用）下的预期统计（`--report-json`
模式不创建 Dump 按钮，保持基准场景不变）：

```json
{"renderItems":14,"batches":5,"ssboBatches":1,"standardBatches":4,"batchDrawCalls":5,"drawCalls":5,"cacheHits":1,"cacheMisses":0,"ssboSupported":true}
```

- 10 张图片同纹理同材质 → 合并为 **1 个 SSBO 批次**（`ssboBatches=1`）；
- 色块材质与阴影材质各自成批（`standardBatches=4`）；
- `--report-json` 对以上数字做硬断言，任何合批回归（材质哈希、SSBO 布局、
  批次拆分逻辑的改动）都会使命令以返回码 2 失败。

## 示例做了什么

1. 解析调试参数并填入 `EngineOptions`（`maxFrames` / `enableRequestRender` /
   `debugOverlayVisible` / `sceneDumpDirectory`；触发文件轮询沿用引擎默认
   开启，无需参数）。
2. 搭建验收基准场景（见上）；非验收模式另加一个 Dump 按钮
   （`onClicked` → `Engine::writeSceneDump()`）。
3. `--scene-dump-frame N` 时连接 `EngineEvents::onFrameEnd` 计帧触发 dump。
4. 启动时打印操作提示（F3 切 overlay、dump 触发方式等）。
5. `engine->render()` 主循环；`--report-json` 时输出统计 JSON 并执行断言。

## 相关组件

### `EngineOptions` 调试字段
- `maxFrames`：0 表示一直运行到窗口关闭；配合 `--report-json` 会自动取 5。
- `enableRequestRender`：按需渲染开关。
- `sceneDumpDirectory`：场景 dump 输出目录；触发 dump 时生成
  `scene-dump-<时间戳>-frame-<帧号>.json`（重名自动追加序号）。未配置时
  按平台取默认（QNX: `/var/data/scene_dump`，桌面: 当前目录下 `scene_dump/`）。
- `sceneDumpTriggerEnabled`：触发文件轮询，**默认开启**（主循环每帧检查
  `<sceneDumpDirectory>/trigger` 与 `/trigger-<pid>`，命中即删除并 dump；
  每帧开销 2 次 stat 量级；Windows 亦生效）。置 false 可关闭。

### 场景 dump（`src/debug/SceneDumper`）
- 每个 Widget 输出：uuid / 类型 / 名称 / `visible`（继承可见）/ `visibleSelf`
  （自身显隐）/ displayLayer / alpha / 变换（position、size、scale、旋转四元数
  + 欧拉角、pivot、anchor）/ 世界位置 / world+screen AABB / 组件列表（类型 +
  enabled）/ 控件详情（`MRLabel` 等的文本、`MRSelectableButton` 选中态、
  `MRSlider`/`MRScrollBar`/`MRSpinBox` 值、`MRProgressBar` 进度）。
- 只读遍历 + 一次性写盘，主线程执行；无编译开关，关闭时每帧只有一次 bool 判断。

### 调试 overlay
- 运行中按 **F3**（或 `--overlay` 起始可见）切换，显示 FPS / 批次数 /
  draw call 等实时统计；构建开关 `MORROW_ENABLE_DEBUG_OVERLAY`。

### `batchStatistics`
- `FrameState::batchStatistics` 提供 renderItems / batches / ssboBatches /
  standardBatches / cacheHit/Miss 等计数，是验证 SSBO 批渲染是否生效的直接手段；
  本 demo 展示了把它固化成回归断言的模式，其他 demo 也可复制。
