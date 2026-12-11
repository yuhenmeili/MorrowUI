//
// Created by 0060328 on 25-9-18.
//

#include "WGLPlatform.h"
#include "morrow/utils/Log.h"

#include <algorithm>

#include "GlobalObject.h"
#include "WGLWindow.h"
#include "WGLInputProvider.h"

namespace morrow {
WGLPlatform::WGLPlatform(const WindowInfo& info) {
    m_requestedSamples = std::max(info.samples, 1);
    m_inputManager = std::make_shared<InputEventsManager>();
    m_wglInputProvider = std::make_shared<WGLInputProvider>();
    m_inputManager->setInputProvider(m_wglInputProvider);
    m_wglWindow = std::make_shared<WGLWindow>(info);
    setWindow(m_wglWindow);
    m_wglInputProvider->setWindow(m_wglWindow->nativeWindowHandle());
};

void WGLPlatform::initialize(bool multithread, const RenderDeviceOptions& deviceOptions) {
    Platform::initialize(multithread, deviceOptions);
    m_window->initializeIfNeeded();
    RENDERINGTHREAD->makeCurrent(m_wglWindow->nativeWindowHandle());
    ensureRenderCapabilitiesInitialized();
}

bool WGLPlatform::beginFrame(FrameStateSharedPtr frameState) {
    glfwPollEvents();
    m_inputManager->poll();
    // 逐帧能力注入前移到输入阶段：Engine 的多窗口渲染循环直接调
    // window->beginRenderPass，不再经过 platform->beginRenderPass
    frameState->isSSBOSupport = m_isSSBOSupport;
    resolveInputTargets(frameState);
    return true;
}

void WGLPlatform::waitForEvents(double timeoutSeconds) {
    glfwWaitEventsTimeout(timeoutSeconds);
}

void WGLPlatform::wakeEventLoop() {
    glfwPostEmptyEvent();
}

void WGLPlatform::beginRenderPass(FrameStateSharedPtr frameState) {
    frameState->isSSBOSupport = m_isSSBOSupport;
    m_window->beginRenderPass(frameState);
}

void WGLPlatform::updateWidgets(FrameStateSharedPtr frameState) {
    m_window->updateWidgets(frameState);
}

void WGLPlatform::commitRenderPass(FrameStateSharedPtr frameState) {
    m_window->commitRenderPass(frameState);
}

void WGLPlatform::endFrame() {
    RENDERINGTHREAD->present(m_wglWindow->nativeWindowHandle());
    RENDERINGTHREAD->endFrame();
}

void WGLPlatform::releaseGpuResources() {
    // 关停协议阶段 2：窗口 GPU 资源所有者先于设备销毁释放（删除命令经资源域
    // 出口入队，阶段 3 sync 执行）；原生窗口与上下文由 terminate()（阶段 5）拆除
    if (m_window) {
        m_window->releaseGpuOwners();
    }
}

void WGLPlatform::terminate() {
    m_window->terminate();
}

InputEventsManagerSharedPtr WGLPlatform::getInputManager() {
    return m_inputManager;
}
} // morrow
