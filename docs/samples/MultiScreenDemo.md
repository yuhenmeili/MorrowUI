# MultiScreenDemo

- 对应源码：`samples/MultiScreenDemo.cpp`
- 编译目标：`MultiScreenDemo`

## Demo 用途

多屏渲染开关（`ScreenRenderMode`）演示：QNX 双屏（两个 `displayId`）下的
Mirror（镜像）与 Independent（独立）两种模式。设计调研与实施记录见
[DUAL_DISPLAY_FEASIBILITY.md](../design/DUAL_DISPLAY_FEASIBILITY.md)。

## 运行方式

```bash
cmake --build build --target MultiScreenDemo --parallel 8
./build/MultiScreenDemo.exe
```

**双屏仅 QNX/EGL 平台生效**：Windows 平台忽略 `extraWindowInfos`（单窗口运行，
启动时有 WARN），仍可用于开发主屏 UI 内容。

## 示例做了什么

1. `EngineOptions` 配主屏（`displayId = 3`，1920×1080）+ 副屏（`displayId = 4`，
   1920×720，分辨率故意与主屏不同，演示 Mirror 的等比缩放 + letterbox 黑边）；
   副屏经 `extraWindowInfos.push_back` 追加，`displayId` 以 QNX `initDisplay`
   枚举到的实际 ID 为准。
2. **Mirror 模式**（默认）：主屏 UI 只渲染一次到离屏 RT，副屏作为缩放贴图上屏，
   两块屏内容一致；widget 仍全部挂在主窗口。
3. **Independent 模式**：把 `screenMode` 改为 `ScreenRenderMode::Independent` 后，
   两屏各自挂各自的 widget 子树、各自清屏色、各自渲染；副屏有自己的按钮和点击
   计数，验证按来源窗口的输入路由（`TouchEvent.windowIndex`）。
4. 主屏"隐藏副屏"按钮经 `engine->getWindow(displayId)` 拿副屏窗口门面，
   `Window::setVisible` 切换显隐（QNX 走 Screen 合成器，隐藏期间副屏渲染与
   present 一并跳过）。

## 相关组件

### `ScreenRenderMode` / `EngineOptions::extraWindowInfos`
- `screenMode = Mirror`（默认）：多屏同内容，只有主屏真正渲染，其余屏贴图上屏；
- `screenMode = Independent`：每屏独立场景树与渲染；widget 不能同时挂两个窗口
  （`addChild` 自动从旧父节点摘除）。

### `Window` 窗口门面
- `engine->getWindow()` 取主窗口，`engine->getWindow(displayId)` 按物理屏的
  `WindowInfo.displayId` 查找（Windows 等忽略 `extraWindowInfos` 的平台查不到，
  返回空）；场景根、清屏色、显隐等窗口能力都在 `Window` 上。
