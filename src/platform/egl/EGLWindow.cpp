//
// Created by lance on 2023/7/18.
//

#include "EGLWindow.h"
#include "BatchManager.h"
#include "morrow/utils/Log.h"
#include "GlobalObject.h"
#include "morrow/OrthographicCamera.h"
#include "morrow/base/Transform.h"

namespace morrow
{
EGLWindowSharedPtr EGLWindow::create(EGLOperationsQNXSharedPtr platform, const WindowInfo& info)
{
    return std::shared_ptr<EGLWindow>(new EGLWindow(platform, info));
}

EGLWindow::EGLWindow(EGLOperationsQNXSharedPtr platform, const WindowInfo& windowInfo)
{
    m_widgetName = windowInfo.name;
    m_displayId = windowInfo.displayId;
    m_pipeline = windowInfo.pipeline;
    m_zorder = windowInfo.zorder;
    m_windowAlpha = static_cast<int32_t>(windowInfo.alpha * 255.0f);
    m_winSensitivity = windowInfo.sensitivity;

    m_windowPosition.x = float(windowInfo.x);
    m_windowPosition.y = float(windowInfo.y);
    m_windowSize.x = float(windowInfo.width);
    m_windowSize.y = float(windowInfo.height);

    m_platform = platform;
}

EGLWindow::~EGLWindow()
{
    terminate();
}

bool EGLWindow::initializeIfNeeded() {
    while (!m_windowInited && m_initAttemptCounts <= 3) {
        initialize();
    }
    return m_windowInited;
}

bool EGLWindow::recreate() {
    if (!m_windowInited) {
        return initializeIfNeeded();
    }
    // 多线程渲染下命令异步执行：先解除当前 surface，并等渲染线程执行完已
    // 提交的命令，之后再销毁——否则在途的 present / makeCurrent 仍可能引用
    // 旧 surface。单线程渲染下两步都不产生等待
    RENDERINGTHREAD->makeCurrent(nullptr);
    RENDERINGTHREAD->syncRenderThread();
    terminate();
    const bool ready = initializeIfNeeded();
    LOG_I("window {} recreate, ready={}", m_widgetName.c_str(), ready);
    if (m_recreatedCallback) {
        m_recreatedCallback(); // 原生窗口句柄已变：平台层刷新句柄登记
    }
    return ready;
}

void EGLWindow::setVisible(bool visible) {
    // widget 树同步显隐：隐藏期间 update/命中测试一并停
    if (auto scene = PlatformWindow::scene2D()) {
        scene->setVisible(visible);
    }
    if (m_screenVisible == visible) {
        return;
    }
    m_screenVisible = visible;
    // 窗口尚未初始化时只记状态，initWindow 创建完 buffer 后按此值应用
    if (m_windowInited) {
        const int32_t screenVisible = visible ? 1 : 0;
        screen_set_window_property_iv(screen_win, SCREEN_PROPERTY_VISIBLE, &screenVisible);
    }
}

void EGLWindow::initialize()
{
    if(m_initAttemptCounts <= 3) {
        // A manual pipeline binds the display inside initWindow, before the
        // buffers. Setting DISPLAY again would invalidate that pipeline.
        if (EXIT_SUCCESS == initWindow()
            && (m_displayBound || EXIT_SUCCESS == initDisplay())
            && EXIT_SUCCESS == initSurface()) {
            m_windowInited = true;
        } else {
            LOG_I("window {} init failed", m_widgetName.c_str());
        }
        m_initAttemptCounts++;
    }
}

int32_t EGLWindow::initWindow()
{
    int32_t rc = screen_create_window(&screen_win, m_platform->getContext()->screen_ctx);
    if (rc) {
        LOG_I("screen_create_window failed");
        return EXIT_FAILURE;
    }

    int32_t setWindowPos[2] = {int32_t(m_windowPosition.x), int32_t(m_windowPosition.y)};
    int32_t setWindowSize[2] = {int32_t(m_windowSize.x), int32_t(m_windowSize.y)};

    screen_set_window_property_iv(screen_win, SCREEN_PROPERTY_POSITION, setWindowPos);
    screen_set_window_property_iv(screen_win, SCREEN_PROPERTY_SIZE, setWindowSize);
    screen_set_window_property_iv(screen_win, SCREEN_PROPERTY_GLOBAL_ALPHA, &m_windowAlpha);
    screen_set_window_property_iv(screen_win, SCREEN_PROPERTY_ALPHA_MODE, &m_windowAlphaMode);
    screen_set_window_property_iv(screen_win, SCREEN_PROPERTY_ZORDER, &m_zorder);
    // WindowInfo 公共默认即 SCREEN_SENSITIVITY_MASK_ALWAYS（旧 DEFAULT_MASK 哨兵
    // 已随 PlatformWindow.h 公共化移除），窗口创建时始终应用 sensitivity 配置。
    {
        auto eglSensitivity = getWindowSensitivity(m_winSensitivity);
        screen_set_window_property_iv(screen_win, SCREEN_PROPERTY_SENSITIVITY, &eglSensitivity);
    }
    screen_set_window_property_iv(screen_win, SCREEN_PROPERTY_FORMAT, (const int32_t[]) {SCREEN_FORMAT_RGBA8888});
    if (m_pipeline >= 0) {
        // Buffer matches the window: no scale and no rotation.
        int32_t pixelSize[2] = {static_cast<int32_t>(m_windowSize.x), static_cast<int32_t>(m_windowSize.y)};
        int32_t sourcePos[2] = {0, 0};
        const int32_t rotation = SCREEN_ROTATION_NONE;
        screen_set_window_property_iv(screen_win, SCREEN_PROPERTY_BUFFER_SIZE, pixelSize);
        screen_set_window_property_iv(screen_win, SCREEN_PROPERTY_SOURCE_SIZE, pixelSize);
        screen_set_window_property_iv(screen_win, SCREEN_PROPERTY_SOURCE_POSITION, sourcePos);
        screen_set_window_property_iv(screen_win, SCREEN_PROPERTY_ROTATION, &rotation);

        int32_t usage = 0;
        if (screen_get_window_property_iv(screen_win, SCREEN_PROPERTY_USAGE, &usage) != 0) {
            usage = 0;
        }
        usage |= SCREEN_USAGE_OPENGL_ES3 | SCREEN_USAGE_OVERLAY;
        screen_set_window_property_iv(screen_win, SCREEN_PROPERTY_USAGE, &usage);

        // screen.h: set DISPLAY before PIPELINE. Setting DISPLAY invalidates PIPELINE.
        if (initDisplay() != EXIT_SUCCESS) {
            LOG_I("bind display before pipeline {} failed", m_pipeline);
            return EXIT_FAILURE;
        }
        m_displayBound = true;
        if (screen_set_window_property_iv(screen_win, SCREEN_PROPERTY_PIPELINE, &m_pipeline) != 0) {
            LOG_I("set pipeline {} failed", m_pipeline);
            return EXIT_FAILURE;
        }
    } else {
        screen_set_window_property_iv(screen_win, SCREEN_PROPERTY_USAGE, (const int32_t[]) {SCREEN_USAGE_OPENGL_ES3});
    }

    rc = screen_create_window_buffers(screen_win, 2);
    if (rc) {
        LOG_I("screen_create_window_buffers failed");
        return EXIT_FAILURE;
    }

    // 应用懒初始化前设置的显隐状态（初始化前调 setVisible 只记状态）
    const int32_t screenVisible = m_screenVisible ? 1 : 0;
    screen_set_window_property_iv(screen_win, SCREEN_PROPERTY_VISIBLE, &screenVisible);
    return EXIT_SUCCESS;
}

int32_t EGLWindow::initDisplay()
{
    int32_t ndisplays = 0;
    int32_t displayId = 0;
    int32_t displaySize[2] = {0, 0};
    screen_get_context_property_iv(m_platform->getContext()->screen_ctx, SCREEN_PROPERTY_DISPLAY_COUNT, &ndisplays);
    if (!ndisplays) {
        LOG_I("screen_get_context_property_iv failed");
        return EXIT_FAILURE;
    }
    screen_display_t screen_display = nullptr;
    screen_display_array = (screen_display_t*) calloc(ndisplays, sizeof(screen_display_t));
    screen_get_context_property_pv(m_platform->getContext()->screen_ctx, SCREEN_PROPERTY_DISPLAYS, (void**) screen_display_array);
    for (int32_t i = 0; i < ndisplays; i++) {
        screen_get_display_property_iv(screen_display_array[i], SCREEN_PROPERTY_ID, &displayId);
        screen_get_display_property_iv(screen_display_array[i], SCREEN_PROPERTY_SIZE, displaySize);

       LOG_I("TargetDisplayId={}, displayId: {}, displaySize.x: {}, displaySize.y: {}", m_displayId, displayId, displaySize[0], displaySize[1]);

        if (m_displayId == displayId) {
            screen_display = screen_display_array[i];
        }
    }
    if (!screen_display) {
        LOG_I("!m_display failed");
        return EXIT_FAILURE;
    }
    screen_set_window_property_pv(screen_win, SCREEN_PROPERTY_DISPLAY, (void**) &screen_display);
    return EXIT_SUCCESS;
}

int32_t EGLWindow::initSurface()
{
    const EGLint egl_surface_attrib_list[] = {
        EGL_RENDER_BUFFER, EGL_BACK_BUFFER,
        EGL_NONE
    };

    m_eglSurface = eglCreateWindowSurface(m_platform->getContext()->eglDisplay, m_platform->getContext()->egl_conf, (EGLNativeWindowType) screen_win, egl_surface_attrib_list);
    if (m_eglSurface == EGL_NO_SURFACE) {
        LOG_I("eglCreateWindowSurface failed");
        return EXIT_FAILURE;
    }
    RENDERINGTHREAD->makeCurrent(m_eglSurface);
    return EXIT_SUCCESS;
}

void EGLWindow::terminate()
{
    // 只在渲染线程服务仍存活时解除当前上下文：关停协议阶段 5 先拆设备
    //（GlobalObject::destroy 置空渲染线程服务）再走这里，此时解绑已由
    // Engine 在拆设备前经设备下发（4.1 R2）——经已置空的服务取设备是
    // 空指针解引用。~EGLWindow 在阶段 5 之后触发时同此路径
    if (const auto renderingThread = GlobalObject::getInstance().getRenderingThread()) {
        if (const auto& device = renderingThread->getDevice()) {
            device->makeCurrent(nullptr);
        }
    }
    if (m_eglSurface) {
        eglDestroySurface(m_platform->getContext()->eglDisplay, m_eglSurface);
        m_eglSurface = nullptr;
    }
    if (screen_win) {
        screen_destroy_window_buffers(screen_win);
        screen_destroy_window(screen_win);
        screen_win = nullptr;
    }
    if (screen_display_array) {
        free(screen_display_array);
        screen_display_array = nullptr;
    }
    m_windowInited = false;
    m_initAttemptCounts = 0;
    // 窗口已不存在，display 绑定状态一并复位：recreate() 后的 initialize()
    // 走与首次创建完全相同的路径（配置了 pipeline 时由 initWindow 重新绑定）
    m_displayBound = false;
}

int32_t EGLWindow::getWindowSensitivity(WindowMask mask) {
    // WindowInfo.h 的 SCREEN_SENSITIVITY_MASK_* 值与 screen API 的灵敏度掩码
    // 逐位一致（公共化时即按 screen 语义建模），此处恒等映射即可；位组合
    // （如 ALWAYS | POINTER_BRUSH）也因此天然支持。
    return static_cast<int32_t>(mask);
}

void EGLWindow::setClearColor(float r, float g, float b, float a)
{
    if(m_clearColor.x != r || m_clearColor.y != g || m_clearColor.z != b || m_clearColor.w != a) {
        m_clearColor.set(r, g, b, a);
        LOG_I("setClearColor {}, {}, {}, {}", r, g, b, a);
        requestRender("setClearColor");
    }
}

void EGLWindow::setScreenAlpha(float alpha)
{
    if (m_screenAlpha != alpha) {
        m_screenAlpha = alpha;
        LOG_I("setScreenAlpha {}", alpha);
        requestRender( "setScreenAlpha");
    }
}

void EGLWindow::beginRenderPass(FrameStateSharedPtr frameState)
{
    if (!m_windowInited || !m_screenVisible) return;

    // 多窗口必需：单 context 依次 current 到各 surface。单窗口场景被
    // GLRenderDevice::makeCurrent 的去重判断短路，无额外开销
    RENDERINGTHREAD->makeCurrent(m_eglSurface);

    if (auto transform = m_scene2D->getComponent<Transform>()) {
        const Vector3 size = transform->getSize();
        if (size.x != m_windowSize.x || size.y != m_windowSize.y) {
            transform->setSize(m_windowSize.x, m_windowSize.y);
        }
    }

    frameState->screenAlpha = m_screenAlpha;
    frameState->framebufferWidth = static_cast<int32_t>(m_windowSize.x);
    frameState->framebufferHeight = static_cast<int32_t>(m_windowSize.y);
    frameState->currentClip = {};
    frameState->clipStack.clear();
    frameState->camera->update(m_windowPosition.x, m_windowPosition.y, m_windowSize.x, m_windowSize.y);
    frameState->batchManager = m_batchManager;
    frameState->clearColor = m_clearColor;
    RENDERINGTHREAD->setClearColor(m_clearColor.x, m_clearColor.y, m_clearColor.z, m_clearColor.w);
    RENDERINGTHREAD->setViewPort(0, 0, int32_t(m_windowSize.x), int32_t(m_windowSize.y));
    RENDERINGTHREAD->setScissorRect(false, 0, 0, 0, 0);
    RENDERINGTHREAD->clear();
    m_batchManager->clear();
}

void EGLWindow::updateWidgets(FrameStateSharedPtr frameState)
{
    if (m_windowInited && m_screenVisible) {
        PlatformWindow::updateWidgets(frameState);
    }
}

void EGLWindow::commitRenderPass(FrameStateSharedPtr frameState)
{
    if (m_windowInited && m_screenVisible) {
        m_batchManager->renderBatches(frameState);
    }
}

void EGLWindow::updateWindowSensitivity(WindowMask sensitivity)
{
    if (m_windowInited) {
        if (m_winSensitivity != sensitivity) {
            m_winSensitivity = sensitivity;
            auto eglSensitivity = getWindowSensitivity(m_winSensitivity);
            screen_set_window_property_iv(screen_win, SCREEN_PROPERTY_SENSITIVITY, &eglSensitivity);
        }
    }
}
}
