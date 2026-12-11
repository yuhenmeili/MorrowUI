//
// Created by 0060328 on 25-9-18.
//

#include "PlatformWindow.h"
#include "morrow/utils/Log.h"

#include "BatchManager.h"
#include "GlobalObject.h"

namespace morrow {
PlatformWindow::PlatformWindow() {
    m_batchManager = std::make_shared<BatchManager>();
    m_scene2D = std::make_shared<Scene2D>();
}

bool PlatformWindow::initializeIfNeeded() {
    return true;
}

bool PlatformWindow::isWindowShouldClose() {
    return false;
}

std::shared_ptr<Scene2D> PlatformWindow::scene2D() const {
    return m_scene2D;
}

void PlatformWindow::requestRender(const char* /*reason*/) {
    // 与原 UIWidget::requestRender 等价：唤醒按需渲染（GlobalObject 单例）。
    if (auto renderingThread = GlobalObject::getInstance().getRenderingThread()) {
        renderingThread->requestRender();
    }
}

void PlatformWindow::beginRenderPass(FrameStateSharedPtr frameState) {
    // 子类实现
}

void PlatformWindow::updateWidgets(FrameStateSharedPtr frameState) {
    m_scene2D->update(frameState);
}

void PlatformWindow::lateUpdateWidgets(FrameStateSharedPtr frameState) {
    m_scene2D->lateUpdate(frameState);
}

void PlatformWindow::commitRenderPass(FrameStateSharedPtr frameState) {
    // 子类实现
}

void PlatformWindow::setClearColor(float r, float g, float b, float a) {
}

void PlatformWindow::setCursorShape(CursorShape /*shape*/) {
}

WindowEvents& PlatformWindow::events() {
    return m_events;
}

void PlatformWindow::terminate() {
}

PlatformWindow::~PlatformWindow() = default;

void PlatformWindow::releaseGpuOwners() {
    // 窗口对象可能因设备持有平台强引用而存活到关停协议阶段 5（设备拆除）
    // 之后，但其 GPU 资源必须先于设备销毁释放，否则 ~BatchManager /
    // ~UniformBuffer 的删除命令会被资源域计数丢弃（阶段 4 审计即报告违规）。
    // UI 树是父子强引用环（addChild 时子节点持父 shared_ptr），仅 reset 根
    // 引用不会析构整棵树，须先递归断环再释放。
    if (m_scene2D) {
        m_scene2D->detachChildrenRecursive();
    }
    m_batchManager.reset();
    m_scene2D.reset();
}

Vector2 PlatformWindow::framebufferSize() const {
    return {0.0f, 0.0f};
}

void PlatformWindow::setClipboardText(const std::string& /*text*/) {
}

std::string PlatformWindow::clipboardText() const {
    return {};
}
}
