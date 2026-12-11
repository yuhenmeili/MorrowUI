#ifndef MORROW_ENGINE_H_
#define MORROW_ENGINE_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "morrow/base/TouchEvent.h"
#include "morrow/base/Scene2D.h"
#include "morrow/EngineEvents.h"
#include "morrow/FontInfo.h"
#include "morrow/OrthographicCamera.h"
#include "morrow/RenderDeviceOptions.h"
#include "morrow/Window.h"
#include "morrow/WindowInfo.h"
#include "morrow/effects/BackdropBlur.h"
#include "morrow/scene3d/FrameState.h"

namespace morrow
{
class DebugPlane;
class Platform;
class MainThreadDispatcher;
class FPSController;
struct FontStatistics;

struct EngineOptions {
    bool multithread = true;
    bool enableRequestRender = false;
    int32_t samples = 1;
    uint32_t maxFrames = 0; // 0 = run until the platform window closes
    /// 渲染循环的目标帧率：每帧结束时把帧间隔补足到 1/targetFPS（按固定节拍
    /// 推进，长期平均帧率等于目标值）。0 = 不限帧（缺省：帧率由 present /
    /// 垂直同步决定，与不配置时一致）；需要稳定帧节奏或省电时配置，如 60。
    /// 运行中可经 Engine::setFPS 调整。
    int32_t targetFPS = 0;
    bool debugOverlayVisible = false;
    /// 场景 dump（诊断）输出目录：触发 dump 时在此目录生成
    /// scene-dump-<时间戳>-frame-<帧号>.json。为空时按平台取默认
    /// （QNX: "/var/data/scene_dump"，桌面: 当前目录下 "scene_dump/"），
    /// 保证按钮 / 信号 / requestSceneDump 开箱即用。
    std::string sceneDumpDirectory;
    /// 是否轮询触发文件以触发场景 dump（QNX 现场诊断，替代信号通道：
    /// 信号处置是进程级的，开信号会覆盖宿主已有 handler 或被宿主反向
    /// 覆盖，且 QNX 无 SA_RESTART；触发文件无所有权冲突、无 EINTR 风险、
    /// 可按 pid 寻址）。开启后主循环每帧检查 <sceneDumpDirectory>/trigger
    /// （广播：该目录下所有启用的进程都响应）与 <sceneDumpDirectory>/
    /// trigger-<pid>（寻址：仅本进程），命中即删除并在下一帧 dump。
    /// 每帧开销 2 次 stat 量级，可忽略。默认开启：台架/车机复现问题时
    /// 无需重启进程，连接设备 touch 触发文件即可抓取现场（启动日志打印
    /// 本进程 pid 触发文件路径）。Windows 亦生效（_getpid）。
    bool sceneDumpTriggerEnabled = true;
    WindowInfo windowInfo = {};
    /// 多屏配置：第二块屏起的窗口（displayId 须与主窗口不同）。仅 QNX/EGL
    /// 平台生效；其他平台忽略并打日志。
    std::vector<WindowInfo> extraWindowInfos;
    /// 多屏渲染模式开关（仅配置了多块屏时生效）：
    /// Mirror（默认）= UI 只渲染一次到离屏 RT，各屏贴图上屏（等比缩放 + 黑边）；
    /// Independent = 每块屏各自渲染各自的 Scene2D 子树（经 getScene2D(index)）。
    ScreenRenderMode screenMode = ScreenRenderMode::Mirror;

    // ── 启动速度 / 轻量化配置 ──
    /// 渲染设备启动配置：CommandBuffer 容量、shader 二进制缓存目录、
    /// SSBO 能力预设。shaderBinaryCacheDir 为空时按平台取默认
    /// （QNX: "/var/data/shaders"，桌面平台: 关闭）。
    RenderDeviceOptions deviceOptions;
    /// 跳过引擎默认字体（约 8.4MB 同步读盘）。应用通过 addFonts 提供
    /// 自己的字体时置 true。
    bool skipDefaultFont = false;
    /// 默认字体异步预读（与 EGL 初始化并行），关闭则回退同步读盘。
    bool asyncFontPreload = true;
    /// 已废弃：字形图集改为固定 1024² 分页（按需增页，不扩容不重建，
    /// 见 docs/road_map/FONT_ATLAS_PAGING_ASYNC_PROPOSAL.md），该字段不再生效。
    /// 保留字段以兼容既有配置代码，未来版本移除。
    int32_t fontAtlasInitialSize = 0;
    /// 字形工线程数（默认 2）：字形光栅化 + EDT 全部在工线程执行，主线程只做
    /// 度量与装箱；0 = 同步模式（GetGlyph 内联生成，调试 / 单核 / 截图自动化）。
    /// 冷启动头几帧文字逐步补齐；需要首帧带完整文字的场景可在渲染循环开始前
    /// 调 FontManager::prewarmGlyphs（引擎内部）或配置为 0。
    int32_t fontGlyphThreads = 2;

    // ── 背景模糊（KAWASE_BACKDROP_BLUR_PROPOSAL.md §5.7）──
    /// 启动档位：Off = 全程退化路径（RT 链不分配，毛玻璃降级为 tint 面板）；
    /// Standard = 1/2 基准链；LowCost = 1/4 基准链。运行中可经
    /// setBackdropBlurQuality 切换（懒重建）。
    BackdropBlurQuality backdropBlur = BackdropBlurQuality::Standard;
};

// ---------------------------------------------------------------------------
// Engine — 引擎入口。
//
// Platform 为引擎内部对象；窗口经公共门面 morrow::Window 暴露（§6.7 修订，
// 多屏后 Engine 不再是单窗口 facade）：应用经 EngineOptions::windowInfo 配置
// 主窗口（多屏另配 extraWindowInfos + screenMode，见 WindowInfo.h 的
// ScreenRenderMode），经 getWindow() / getWindow(displayId) 持有各窗口——
// 清屏色 / 剪贴板 / 光标 / framebuffer 查询 / 显隐 / 各窗口事件 / Scene2D
// 根都在 Window 上（getWindow()->scene2D() 搭建界面）。Engine 只保留引擎
// 全局能力：字体 / FPS / 背景模糊档位 / 调试覆盖层 / EngineEvents（仅转播
// 主窗口的原始键盘与 framebuffer 事件）/ 主线程队列 / 渲染循环。
// ---------------------------------------------------------------------------
class Engine
{
public:
    explicit Engine(const EngineOptions& options = {});

    virtual ~Engine();

    /// 窗口门面：主窗口（等价 getWindow(windowInfo.displayId)，但不受
    /// displayId 配置影响）。
    std::shared_ptr<Window> getWindow() const;

    /// 窗口门面：按窗口创建时绑定的物理屏 displayId（WindowInfo.displayId）
    /// 查找。displayId 不存在——含非 QNX 平台丢弃了 extraWindowInfos——返回
    /// nullptr；同一窗口重复取返回同一实例。
    std::shared_ptr<Window> getWindow(int32_t displayId) const;

    /// 窗口总数（主窗口 + extraWindowInfos 中被平台接受的窗口）。
    [[nodiscard]] int32_t windowCount() const;

    /// 不透明帧上下文（deltaTime / 帧号等只读视图）。
    [[nodiscard]] FrameStateSharedPtr getFrameState() const;

    void addFonts(const std::vector<FontInfo>& fontsUrl);

    /// 字体子系统累计统计（字形请求/命中/失败、页数与回收、子区域上传量等；
    /// 见 FontStatistics.h）。只读视图，接入调试覆盖层与验收断言用。
    [[nodiscard]] const FontStatistics& getFontStatistics() const;

    /// 运行中调整渲染循环的目标帧率（语义同 EngineOptions::targetFPS；
    /// 0 = 不限帧）。
    void setFPS(int32_t fps);

    /// 背景模糊运行档位（懒重建，见 EngineOptions::backdropBlur）。
    void setBackdropBlurQuality(BackdropBlurQuality quality);

    /// 背景模糊运行时开关/档位查询（毛玻璃降级为 tint 面板）。
    void setBackdropBlurEnabled(bool enabled);

    [[nodiscard]] bool isBackdropBlurEnabled() const;

    [[nodiscard]] BackdropBlurQuality getBackdropBlurQuality() const;

    /// 显式使背景模糊缓存失效：下一渲染帧强制重算。给引擎看不到的内容变化
    /// 留的逃逸口（如生产者原地写 OES 缓冲、应用没有逐帧调 setTextureData）。
    void invalidateBackdropBlur();

    /// 背景模糊刷新统计（累计；验收断言与性能定位用）。
    [[nodiscard]] const BackdropBlurStats& getBackdropBlurStats() const;

    void resetBackdropBlurStats();

    EngineEvents& events();

    /// 主线程一次性任务队列（worker → Engine 主线程）。
    MainThreadDispatcher& mainThreadDispatcher();

    void setDebugOverlayVisible(bool visible);

    void toggleDebugOverlay();

    [[nodiscard]] bool isDebugOverlayVisible() const;

    void render();

    /// 把默认帧缓冲的一块区域存成 PNG（/data/log/framebuffer<uuid>.png）。
    /// 须在渲染帧内、上屏之前调用（EngineEvents::onBeforePresent）。放在 Engine
    /// 上是因为渲染设备只在引擎内部取得到，宿主无法直接访问。
    void dumpFrameBuffer(int32_t rectX, int32_t rectY, int32_t rectWidth, int32_t rectHeight) const;

    /// 场景 dump（诊断）：遍历所有窗口 Scene2D 树，把每个 Widget 的类型/
    /// 名称/显隐/变换/组件列表/控件详情写成 JSON 到 directory（为空用
    /// EngineOptions::sceneDumpDirectory）。仅主线程调用；返回输出路径
    /// 写盘是否成功。也可由 QNX 信号 / requestSceneDump 触发。
    bool writeSceneDump(const std::string& directory = {}) const;

    /// 线程安全的场景 dump 请求：仅置原子标志，主循环下一帧在主线程执行
    /// dump（供任意线程 / 应用自有 IPC 通道触发）。
    void requestSceneDump();

private:
    /// 按窗口序号取/建门面（两个公共 getWindow 重载共用）
    std::shared_ptr<Window> getWindowAt(int32_t index) const;

    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    EngineEvents m_events;
    std::unique_ptr<MainThreadDispatcher> m_mainThreadDispatcher;

    //debug
    double m_lastHeartbeatTime = 0.0;
    uint64_t m_lastHeartbeatFrameNumber = 0;

    FrameStateSharedPtr m_frameState;
    OrthographicCameraSharedPtr m_camera;
    double m_monotonicTime = 0.0;
    //manager
    std::shared_ptr<FPSController> m_fpsController;
    bool m_requestRenderEnabled = false;
    uint32_t m_maxFrames = 0;
    std::string m_sceneDumpDirectory;
    bool m_sceneDumpTriggerEnabled = false;

    std::shared_ptr<Platform> m_platform;
    std::shared_ptr<DebugPlane> m_debugPlane;

    /// getWindow 的门面缓存（与 Platform::getWindows() 序号对齐）
    mutable std::vector<std::shared_ptr<Window>> m_windowFacades;

    // 内部 WindowEvents → EngineEvents 转播连接
    Observable<const TouchEvent&>::Connection m_rawKeyBridge;
    Observable<const Vector2&>::Connection m_framebufferBridge;

private:
    void updateFrameState();

    void callAfterRenderFunctions();

    void heartbeat();

    void processDebugShortcuts();

#if MORROW_ENABLE_DEBUG_OVERLAY
    /// DebugPlane 懒创建：首帧构造 2 个 MRLabel 并参与布局，即使不可见也有
    /// 启动成本；推迟到首次 setVisible(true)/toggle 时创建。
    DebugPlane* ensureDebugPlane();
#endif
};

using EngineSharedPtr = std::shared_ptr<Engine>;
}

#endif /* MORROW_ENGINE_H_ */
