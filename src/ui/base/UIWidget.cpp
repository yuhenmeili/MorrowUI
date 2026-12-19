//
// Created by lance on 2025/10/3.
//

#include "morrow/base/UIWidget.h"
#include "ScreenBounds.h"
#include "morrow/base/Transform.h"
#include "morrow/scene3d/FrameState.h"

namespace morrow {
UIWidget::UIWidget(bool createRenderComponents)
    : Widget() {
    addComponent<Transform>();

    if (createRenderComponents) {
        m_meshFilter = addComponent<MeshFilter>();
        m_meshRenderer = addComponent<MeshRenderer>();
        m_material = m_meshRenderer->getMaterial();
        m_material->setFloat("alpha", 1.0f);
    }
}

std::shared_ptr<Transform> UIWidget::getTransform() {
    return getComponent<Transform>();
}

std::shared_ptr<Transform> UIWidget::getTransform() const {
    return getComponent<Transform>();
}

Math::Rect UIWidget::getWorldSpaceAABB() const {
    return transformWorldBounds(getTransform());
}

Math::Rect UIWidget::getScreenSpaceAABB() const {
    // 事件坐标已在 Platform::resolveInputTargets 统一转换为世界系，输入
    // 命中请改用 getWorldSpaceAABB；本函数仅供需要 framebuffer 像素
    // （左上原点、Y 向下）的渲染 clip / scissor 等路径使用。
    if (!getTransform())
        return Math::Rect(0.0f, 0.0f, 0.0f, 0.0f);

    const Widget* root = this;
    while (root->m_parent) {
        root = root->m_parent.get();
    }

    Vector3 screenSize;
    if (const auto rootTransform = root->getComponent<Transform>()) {
        screenSize = rootTransform->getSize();
    }

    return worldBoundsToScreen(getWorldSpaceAABB(), screenSize);
}

void UIWidget::setClipChildren(bool clip) {
    if (m_clipChildren == clip)
        return;
    m_clipChildren = clip;
    requestRender("setClipChildren");
}

bool UIWidget::getClipChildren() const {
    return m_clipChildren;
}

void UIWidget::update(FrameStateSharedPtr frameState) {
    m_componentManager->updateComponents(frameState);

    ClipRect previousClip;
    bool pushedClip = false;
    if (frameState && m_clipChildren) {
        previousClip = frameState->currentClip;
        frameState->clipStack.push_back(previousClip);
        const Math::Rect bounds = getScreenSpaceAABB();
        frameState->currentClip = previousClip.intersected(
            ClipRect::fromBounds(
                bounds.Min.x, bounds.Min.y, bounds.Max.x, bounds.Max.y));
        pushedClip = true;
    }

    if (!frameState || !frameState->currentClip.empty()) {
        for (auto& child : m_children) {
            if (child->getVisible()) {
                child->update(frameState);
            }
        }
    }

    if (pushedClip) {
        frameState->currentClip = frameState->clipStack.back();
        frameState->clipStack.pop_back();
    }
}

void UIWidget::setAlpha(float alpha) {
    if (m_alpha != alpha) {
        m_alpha = alpha;
        if (m_material) {
            m_material->setFloat("alpha", alpha);
        }
        requestRender("setAlpha");
    }
}

void UIWidget::setUVData(const Vector2& uv0, const Vector2& uv1) {
    if (m_meshFilter) {
        m_meshFilter->setUVData(uv0, uv1);
    }
}

void UIWidget::initialize() {
}
} // morrow
