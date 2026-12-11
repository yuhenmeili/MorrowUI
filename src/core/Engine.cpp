#include "morrow/Engine.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <stdexcept>

#if !defined(_WIN32)
#include <signal.h>
#endif

#include "morrow/BatchStatistics.h"
#include "FontManager.h"
#include "MathUtils.h"
#include "morrow/base/Widget.h"
#include "GlobalObject.h"
#include "PlatformFactory.h"
#include "PlatformWindow.h"
#include "Platform.h"
#include "InputEventsManager.h"
#include "MainThreadDispatcher.h"
#include "FPSController.h"
#include "ui/effects/BackdropBlurManager.h"
#include "debug/SceneDumper.h"
#include "GPUResourceDomain.h"
#include "RenderBatchPool.h"
#include "morrow/StaticAtlasManager.h"
#if MORROW_ENABLE_DEBUG_OVERLAY
#include "debug/DebugPlane.h"
#endif
#include "morrow/helpers/Tween.h"
#include "renderer/device/RenderDeviceProxy.h"

namespace morrow {
Engine::Engine(const EngineOptions& options) {
    // 重建策略（决策点 1 = 明确禁止）：全局服务一经 destroy() 不再重建，
    // 同进程重建引擎不受支持——确需重启请另起新进程。替代原先在此处
    // 解引用已销毁 FontManager 的段错误（1.5 形态 2）。
    if (!GlobalObject::getInstance().getRenderingThread()) {
        LOG_E("Engine: same-process re-creation after engine shutdown is not " "supported; start a new process instead");
        throw std::runtime_error("MorrowUI: engine re-creation in the same process after shutdown is " "not supported (start a new process instead)");
    }

    WindowInfo windowInfo = options.windowInfo;
    windowInfo.samples = std::max(options.samples, 1);

    LOG_I("multithread {}, enableRequestRender {}, samples {}",
          options.multithread,
          options.enableRequestRender,
          windowInfo.samples);
    m_requestRenderEnabled = options.enableRequestRender;
    m_maxFrames = options.maxFrames;
    m_sceneDumpDirectory = options.sceneDumpDirectory;
    m_sceneDumpTriggerEnabled = options.sceneDumpTriggerEnabled;
    // 场景 dump 目录：未显式配置时按平台取默认（参照 shaderBinaryCacheDir
    // 的先例），保证按钮 / 信号 / requestSceneDump 开箱即用。
    if (m_sceneDumpDirectory.empty()) {
#ifdef QNX
        m_sceneDumpDirectory = "/var/data/scene_dump";
#else
        m_sceneDumpDirectory = "scene_dump";
#endif
        LOG_I("scene dump directory (default): {}", m_sceneDumpDirectory);
    }
    if (m_sceneDumpTriggerEnabled) {
        // 现场操作提示：广播文件 dump 所有启用进程，pid 文件只 dump 本进程
        LOG_I("scene dump trigger polling enabled: touch {}/trigger (broadcast) "
              "or {}/trigger-{} (this process) to dump",
              m_sceneDumpDirectory, m_sceneDumpDirectory, sceneDump::processId());
    }

    // 字体配置须在平台初始化（ensureRenderCapabilities → FontManager::initialize）前生效。
    auto& fontManager = *GlobalObject::getInstance().getFontManager();
    fontManager.setDefaultFontEnabled(!options.skipDefaultFont);
    fontManager.setGlyphWorkerThreads(options.fontGlyphThreads);
    // 字形工线程完成时的唤醒回调：requestRender 可跨线程调用（原子标志 +
    // wakeEventLoop）。捕获 weak_ptr，关停后自然失效，工线程不再触碰单例。
    std::weak_ptr<RenderingThread> weakRenderingThreadForWake =
        GlobalObject::getInstance().getRenderingThread();
    fontManager.setGlyphWakeCallback([weakRenderingThreadForWake]() {
        if (const auto renderingThread = weakRenderingThreadForWake.lock()) {
            renderingThread->requestRender();
        }
    });
    if (!options.skipDefaultFont && options.asyncFontPreload) {
        // 默认字体读盘与下方 EGL 初始化/窗口创建并行。
        fontManager.preloadDefaultFontAsync();
    }

    // shader 二进制缓存：未显式配置时按平台取默认（QNX 常驻分区可写，桌面默认关闭）。
    RenderDeviceOptions deviceOptions = options.deviceOptions;
#ifdef QNX
    if (deviceOptions.shaderBinaryCacheDir.empty()) {
        deviceOptions.shaderBinaryCacheDir = "/var/data/shaders";
    }
#endif
    if (!deviceOptions.shaderBinaryCacheDir.empty()) {
        LOG_I("shader binary cache enabled: {}", deviceOptions.shaderBinaryCacheDir);
    }

    m_platform = PlatformFactory::create(windowInfo, options.extraWindowInfos, options.screenMode);
    m_platform->initialize(options.multithread, deviceOptions);
    std::weak_ptr<RenderingThread> weakRenderingThread =
        GlobalObject::getInstance().getRenderingThread();
    m_mainThreadDispatcher = std::make_unique<MainThreadDispatcher>();
    m_mainThreadDispatcher->setWakeCallback([weakRenderingThread]() {
        if (const auto renderingThread = weakRenderingThread.lock()) {
            renderingThread->requestRender();
        }
    });

    // 内部 WindowEvents → 公共 EngineEvents 转播：仅桥接主窗口（index 0），
    // 多屏时其他窗口的事件由应用经 Window::events()（getWindow(displayId)）订阅
    if (auto window = m_platform->getWindow()) {
        m_rawKeyBridge = window->events().onRawKeyboardInput.connect(
            [this](const TouchEvent& event) { m_events.onRawKeyboardInput.notify(event); });
        m_framebufferBridge = window->events().onFramebufferSizeChanged.connect(
            [this](const Vector2& size) { m_events.onFramebufferSizeChanged.notify(size); });
    }

    m_camera = std::make_shared<OrthographicCamera>(0.0f, 11000.0f);
    m_camera->setPosition(0.0f, 0.0f, 10000.0f);
    m_camera->setDirection(0.0f, 0.0f, -1.0f);
    m_camera->setUp(0.0f, 1.0f, 0.0f);

    // 背景模糊启动档位（Off 档等价 setEnabled(false)，RT 链不分配）
    BackdropBlurManager::getInstance().setQuality(options.backdropBlur);

    m_fpsController = std::make_shared<FPSController>(options.targetFPS); // 0 = 不限帧
    m_frameState = std::make_shared<FrameState>();
    // m_frameState->esContext = m_esContext;
    m_frameState->camera = m_camera;
    m_frameState->inputEventsManager = m_platform->getInputManager();
#if MORROW_ENABLE_DEBUG_OVERLAY
    // DebugPlane 懒创建（见 ensureDebugPlane）：避免启动路径上的额外布局成本。
    if (options.debugOverlayVisible) {
        setDebugOverlayVisible(true);
    }
#else
    if (options.debugOverlayVisible) {
        LOG_W("debugOverlayVisible ignored because MORROW_ENABLE_DEBUG_OVERLAY=OFF");
    }
#endif
}

Engine::~Engine() {
    // ── 显式关停协议（docs/road_map/GPU_RESOURCE_LIFECYCLE_PROPOSAL.md §3.3）──
    // 五阶段，每阶段有后置条件；GPU 删除统一经 GPUResourceDomain 出口，
    // 顺序正确性由本协议保证，不再依赖散落的注释约定。

    // 阶段 1：停帧循环、停输入、停任务队列 —— 主线程不再产生新的渲染命令
    m_mainThreadDispatcher->shutdown();
    LOG_I("ENGINE_DTOR: stage1 done (frame loop stopped)");

    // 阶段 2：释放引擎持有的资源所有者，全部删除命令在设备存活时入队。
    // 顺序沿用既有约定：窗口门面 → 调试覆盖层 → 帧上下文 → 平台 GPU 资源
    //（窗口 BatchManager / Scene2D、PresentStage 的 RT/VBO）→ 批次池 → 静态图集
    // → 模糊链 / 字体 / 纹理管理器（含内建缺省白纹理）。
    // 注意：平台对象本体与原生窗口留到阶段 5 拆除（渲染设备持有平台强引用，
    // 窗口对象可能存活到设备拆除之后，但其 GPU 资源已在此阶段全部释放）。
    LOG_I("ENGINE_DTOR: begin");
    m_windowFacades.clear();
    m_debugPlane.reset();
    m_frameState.reset();
    if (m_platform) {
        m_platform->releaseGpuResources();
    }
    RenderBatchPool::getInstance().clear();
    StaticAtlasManager::getInstance().releaseGpuTextures();
    GlobalObject::getInstance().destroyResources();
    LOG_I("ENGINE_DTOR: stage2 done (owners released) platformCount={}", m_platform.use_count());

    // 阶段 3：同步在途删除命令 —— 阶段 2 入队的删除全部执行完（GL 对象已删）。
    // 同步命令因缓冲溢出被丢弃时返回 false：渲染线程可能仍在执行，阶段 4 的
    // 注册表直读没有保护，跳过审计（R4，评估文档 4.1）
    bool stage3Synced = true;
    if (const auto renderingThread = GlobalObject::getInstance().getRenderingThread()) {
        if (const auto& device = renderingThread->getDevice()) {
            stage3Synced = device->syncRenderThread();
        }
    }
    LOG_I("ENGINE_DTOR: stage3 done (pending deletes executed)");

    // 阶段 4：关停审计 —— 注册表存活计数应为 0；违规者已由审计逐类型打印
    //（MORROW_RESOURCE_AUDIT_ASSERT 构建下断言失败，其余构建仅 LOG_E）。
    // 前置条件是"已 sync、渲染线程空闲"：阶段 3 未真正同步时跳过
    uint32_t liveResources = 0;
    if (stage3Synced) {
        if (const auto renderingThread = GlobalObject::getInstance().getRenderingThread()) {
            if (const auto& device = renderingThread->getDevice()) {
                liveResources = device->auditLiveGpuResources("ENGINE_DTOR audit");
            }
        }
    } else {
        LOG_E("ENGINE_DTOR: stage3 sync failed (command buffer overflow), skip stage4 audit");
    }
#if defined(MORROW_RESOURCE_AUDIT_ASSERT)
    assert(liveResources == 0 && "GPU resources leaked at engine shutdown (see audit log above)");
#endif
    LOG_I("ENGINE_DTOR: stage4 done", liveResources, m_platform.use_count());

    // 阶段 5：销毁设备与上下文 → 拆除原生窗口与图形上下文 → 资源域关闭；
    // 此后任何删除都是带计数的空操作。
    // 拆设备前先解除当前上下文（多线程下经命令在渲染线程执行，单线程直调）：
    // QNX 的 eglDestroySurface 不能在上下文仍 current 于（即将退出的）渲染
    // 线程时执行，而这之后 EGLWindow::terminate 已取不到设备（4.1 R2）。
    if (const auto renderingThread = GlobalObject::getInstance().getRenderingThread()) {
        if (const auto& device = renderingThread->getDevice()) {
            device->makeCurrent(nullptr);
            device->syncRenderThread();
        }
    }
    GlobalObject::getInstance().destroy();
    LOG_I("ENGINE_DTOR: stage5 device down platformCount={}", m_platform.use_count());
    if (m_platform) {
        m_platform->terminate();
        m_platform.reset();
    }
    GPUResourceDomain::current().close();
    LOG_I("ENGINE_DTOR: done (droppedDeletes={})", GPUResourceDomain::current().pendingDeleteCount());
}

std::shared_ptr<Window> Engine::getWindow() const {
    return getWindowAt(0);
}

std::shared_ptr<Window> Engine::getWindow(int32_t displayId) const {
    if (!m_platform) {
        return nullptr;
    }
    // 按窗口创建时绑定的物理屏 displayId（WindowInfo.displayId）查找，
    // 命中多个时返回第一个（重复 displayId 属配置错误）。displayId 不存在
    //（含 GLFW 等丢弃 extraWindowInfos 的平台）返回 nullptr
    const auto& windows = m_platform->getWindows();
    for (size_t i = 0; i < windows.size(); ++i) {
        if (windows[i] && windows[i]->getDisplayId() == displayId) {
            return getWindowAt(static_cast<int32_t>(i));
        }
    }
    return nullptr;
}

int32_t Engine::windowCount() const {
    return m_platform ? static_cast<int32_t>(m_platform->getWindows().size()) : 0;
}

std::shared_ptr<Window> Engine::getWindowAt(int32_t index) const {
    if (!m_platform || index < 0 || index >= static_cast<int32_t>(m_platform->getWindows().size())) {
        return nullptr;
    }
    const auto& implWindow = m_platform->getWindows()[static_cast<size_t>(index)];
    if (!implWindow) {
        return nullptr;
    }
    // 门面对象按窗口缓存：重复取同一窗口返回同一实例
    if (static_cast<int32_t>(m_windowFacades.size()) <= index) {
        m_windowFacades.resize(static_cast<size_t>(index) + 1);
    }
    auto& facade = m_windowFacades[static_cast<size_t>(index)];
    if (!facade) {
        facade.reset(new Window(implWindow));
    }
    return facade;
}

void Engine::setBackdropBlurQuality(BackdropBlurQuality quality) {
    BackdropBlurManager::getInstance().setQuality(quality);
}

void Engine::setBackdropBlurEnabled(bool enabled) {
    BackdropBlurManager::getInstance().setEnabled(enabled);
}

bool Engine::isBackdropBlurEnabled() const {
    return BackdropBlurManager::getInstance().isEnabled();
}

BackdropBlurQuality Engine::getBackdropBlurQuality() const {
    return BackdropBlurManager::getInstance().getQuality();
}

void Engine::invalidateBackdropBlur() {
    BackdropBlurManager::getInstance().invalidate();
}

const BackdropBlurStats& Engine::getBackdropBlurStats() const {
    return BackdropBlurManager::getInstance().getStats();
}

void Engine::resetBackdropBlurStats() {
    BackdropBlurManager::getInstance().resetStats();
}

void Engine::dumpFrameBuffer(int32_t rectX, int32_t rectY, int32_t rectWidth, int32_t rectHeight) const {
    if (!m_frameState) {
        return;
    }
    RENDERINGTHREAD->dumpFrameBuffer(0, 0, m_frameState->framebufferWidth, m_frameState->framebufferHeight, rectX, rectY, rectWidth, rectHeight, 4);
}

FrameStateSharedPtr Engine::getFrameState() const {
    return m_frameState;
}

void Engine::addFonts(const std::vector<FontInfo>& fontsUrl) {
    GlobalObject::getInstance().getFontManager()->addFonts(fontsUrl);
}

const FontStatistics& Engine::getFontStatistics() const {
    static const FontStatistics empty{};
    const auto fontManager = GlobalObject::getInstance().getFontManager();
    return fontManager ? fontManager->GetStatistics() : empty;
}

void Engine::setFPS(int32_t fps) {
    m_fpsController->setFPS(fps);
}

EngineEvents& Engine::events() {
    return m_events;
}

MainThreadDispatcher& Engine::mainThreadDispatcher() {
    return *m_mainThreadDispatcher;
}

#if MORROW_ENABLE_DEBUG_OVERLAY
DebugPlane* Engine::ensureDebugPlane() {
    if (!m_debugPlane) {
        m_debugPlane = std::make_shared<DebugPlane>();
        if (auto window = m_platform->getWindow()) {
            m_debugPlane->initialize(window->scene2D());
        }
    }
    return m_debugPlane.get();
}
#endif

void Engine::setDebugOverlayVisible(bool visible) {
#if MORROW_ENABLE_DEBUG_OVERLAY
    if (visible) {
        ensureDebugPlane()->setVisible(true);
    } else if (m_debugPlane) {
        m_debugPlane->setVisible(false);
    }
#else
    (void)visible;
#endif
}

void Engine::toggleDebugOverlay() {
#if MORROW_ENABLE_DEBUG_OVERLAY
    ensureDebugPlane()->toggleVisible();
#endif
}

bool Engine::isDebugOverlayVisible() const {
#if MORROW_ENABLE_DEBUG_OVERLAY
    return m_debugPlane && m_debugPlane->isVisible();
#else
    return false;
#endif
}

void Engine::render() {
    m_lastHeartbeatTime = Math::getCurrentMonotonicTime();
    uint32_t renderedFrameCount = 0;
    constexpr double idleWaitSeconds = 1.0 / 60.0;
    const auto renderingThread = GlobalObject::getInstance().getRenderingThread();
    while (!m_platform->shouldClose()) {
        updateFrameState();

        // ── 阶段 1: 输入 ──
        if (!m_platform->beginFrame(m_frameState)) {
            break;
        }
        processDebugShortcuts();
        m_platform->dispatchEvents(m_frameState);
        if (m_platform->shouldClose()) {
            break;
        }

        // ── requestSceneDump / 触发文件的场景 dump ──
        // 置于按需渲染空闲 gate 之前，空闲帧也响应；主线程空闲等待超时
        // 1/60s，触发后延迟上限约一帧。dump 在主线程一次性执行。
        const bool sceneDumpRequested =
            sceneDump::consumeRequest()
            || (m_sceneDumpTriggerEnabled
                && sceneDump::consumeTriggerFile(m_sceneDumpDirectory));
        if (!m_sceneDumpDirectory.empty() && sceneDumpRequested) {
            writeSceneDump(m_sceneDumpDirectory);
        }

        if (m_requestRenderEnabled &&
            renderingThread &&
            !renderingThread->consumeRenderRequest()) {
            heartbeat();
            m_platform->waitForEvents(idleWaitSeconds);
            continue;
        }

        // ── 阶段 2: 主线程任务与动画准备 ──
        m_mainThreadDispatcher->drain();
        m_events.onFrameBegin.notify();
        // 字形工线程结果统一在本帧开头套用：所有 Label 在同一帧看到同一批
        // 就绪字形（懒套用会让先更新的 Label 与后更新的不一致）。
        GlobalObject::getInstance().getFontManager()->applyAsyncResults();
        TweenManager::getInstance().update(m_frameState);

        // ── 阶段 3: 渲染管线 ──
        // Mirror（多屏镜像）：主窗口 UI 管线进离屏 RT，其余屏由 PresentStage
        // 贴图上屏；Independent / 单窗口：每窗口各自完整管线
        const bool mirrorActive = m_platform->isMirrorActive();
        if (mirrorActive) {
            m_platform->beginContentPass(m_frameState);
        }
        const auto& windows = m_platform->getWindows();
        for (const auto& window : windows) {
            if (mirrorActive && window != windows.front()) {
                continue;   // 镜像模式仅主窗口承载 UI 管线
            }
            window->beginRenderPass(m_frameState);      // GPU 准备
            window->updateWidgets(m_frameState);        // Widget 树遍历 (standard update)
            window->lateUpdateWidgets(m_frameState);    // Widget 树 lateUpdate (依赖其他组件已更新)
            window->commitRenderPass(m_frameState);     // GPU 提交
        }
        if (mirrorActive) {
            m_platform->endContentPass(m_frameState);
        }
        // 本帧积累的字形生成请求统一在渲染项提交之后一次性入队工线程
        //（一帧一次加锁 + 一次通知；工线程在帧尾与空闲期工作）。
        GlobalObject::getInstance().getFontManager()->dispatchPendingRequests();
        // ── 阶段 4: 帧后处理 ──
        m_frameState->frameNumber++;
        heartbeat();
#if MORROW_ENABLE_DEBUG_OVERLAY
        if (m_debugPlane) {
            m_debugPlane->update(m_frameState);
        }
#endif
        // 本帧已画完、尚未上屏：默认帧缓冲仍是本帧内容，回读类工作
        //（dumpFrameBuffer 等）在此执行
        m_events.onBeforePresent.notify();
        m_platform->endFrame();

        callAfterRenderFunctions();
        m_events.onFrameEnd.notify();
        ++renderedFrameCount;
        // 按目标帧率节流：渲染帧补足剩余帧时间。放在帧尾（present 之后），
        // 不与 present 的垂直同步等待叠加；不限帧（targetFPS = 0）时直接返回
        m_fpsController->sleep();
        if (m_maxFrames > 0 && renderedFrameCount >= m_maxFrames) {
            break;
        }
    }

    m_mainThreadDispatcher->shutdown();
    // 平台关停不在渲染循环末尾执行：GPU 资源所有者释放（releaseGpuResources）
    // 与原生窗口/上下文拆除（terminate）已分别落位到 ~Engine 的协议阶段 2 / 阶段 5。
}

bool Engine::writeSceneDump(const std::string& directory) const {
    const std::string& targetDirectory = directory.empty() ? m_sceneDumpDirectory : directory;
    if (!m_platform || targetDirectory.empty()) {
        return false;
    }
    std::vector<std::shared_ptr<Window>> windows;
    windows.reserve(static_cast<size_t>(windowCount()));
    for (int32_t index = 0; index < windowCount(); ++index) {
        if (auto window = getWindowAt(index)) {
            windows.push_back(std::move(window));
        }
    }
    if (windows.empty()) {
        return false;
    }
    const uint64_t frame = m_frameState ? m_frameState->frameNumber : 0;
    return sceneDump::writeSceneDump(windows, frame, targetDirectory);
}

void Engine::requestSceneDump() {
    sceneDump::requestDump();
}

void Engine::processDebugShortcuts() {
#if MORROW_ENABLE_DEBUG_OVERLAY
    if (!m_frameState || !m_frameState->inputEventsManager) {
        return;
    }
    for (const auto& event : m_frameState->inputEventsManager->getInputEvents()) {
        if (event.eventType == TOUCH_EVENT_TYPE_KEY_DOWN &&
            event.keyCode == TOUCH_KEY_F3) {
            toggleDebugOverlay();
            return;
        }
    }
#endif
}

void Engine::updateFrameState() {
    double currentTime = Math::getCurrentMonotonicTime();
    if (m_monotonicTime <= 0) {
        //first frame
        m_monotonicTime = currentTime;
    }
    m_frameState->deltaTime = currentTime - m_monotonicTime;
    if (m_frameState->deltaTime < 0.0) m_frameState->deltaTime = 0.0;
    m_monotonicTime = currentTime;
    m_frameState->callAfterRender.clear();
    m_frameState->callAfterTouched.clear();
    m_frameState->debugWidgetsAfterAnimate.clear();
    m_frameState->drawCallCount = 0;
    if (m_frameState->batchStatistics) m_frameState->batchStatistics->reset();
    m_frameState->screenRenderTarget = HwRenderTarget{0};
    m_frameState->batchManager = nullptr;
    m_frameState->ssboManager = GlobalObject::getInstance().getSSBOManager();
}

void Engine::callAfterRenderFunctions() {
    for (const auto& callback : m_frameState->callAfterRender) {
        callback();
    }
    for (const auto& widget : m_frameState->debugWidgetsAfterAnimate) {
        widget->debugTraversal("debugWidgetsAfterAnimate");
    }
}

void Engine::heartbeat() {
    double deltaTime = m_monotonicTime - m_lastHeartbeatTime;
    auto logGap = 2.0f;
    if (deltaTime >= logGap) {
        m_lastHeartbeatTime = m_monotonicTime;
        int32_t fps = 30;
        if (m_frameState->frameNumber >= m_lastHeartbeatFrameNumber) {
            const uint64_t rendered = m_frameState->frameNumber - m_lastHeartbeatFrameNumber;
            // 四舍五入：限帧精确时帧数 / 时长在目标值附近抖动，向上取整会多报 1
            fps = static_cast<int32_t>(std::lround(static_cast<double>(rendered) / deltaTime));
        }
        m_lastHeartbeatFrameNumber = m_frameState->frameNumber;
        m_frameState->fps = fps;
        // LOG_I("Render FPS : {}", fps);
    } else if (deltaTime < 0) {
        m_lastHeartbeatTime = m_monotonicTime;
        LOG_E("Time hopping");
    }
}
}
