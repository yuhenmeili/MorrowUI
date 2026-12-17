//
// Created by lance on 2025/10/2.
//

#include "morrow/elements/MRTextureButton.h"

#include <algorithm>
#include <utility>

#include "morrow/base/Transform.h"
#include "renderer/resource/ssbo/layouts/NinePatchImageSSBOLayout.h"
#include "renderer/resource/ssbo/layouts/TextureButtonSSBOLayout.h"

namespace morrow {
std::shared_ptr<MRTextureButton> MRTextureButton::create() {
    return std::shared_ptr<MRTextureButton>(new MRTextureButton());
}

void MRTextureButton::setNormalTexture(TextureSharedPtr normalTexture) {
    m_normalTexture = std::move(normalTexture);
    updateVisualState();
    requestRender("setNormalTexture");
}

void MRTextureButton::setHoverTexture(TextureSharedPtr hoverTexture) {
    m_hoverTexture = std::move(hoverTexture);
    updateVisualState();
    requestRender("setHoverTexture");
}

void MRTextureButton::setPressedTexture(TextureSharedPtr pressedTexture) {
    m_pressedTexture = std::move(pressedTexture);
    updateVisualState();
    requestRender("setPressedTexture");
}

void MRTextureButton::setDisabledTexture(TextureSharedPtr disabledTexture) {
    m_disabledTexture = std::move(disabledTexture);
    updateVisualState();
    requestRender("setDisabledTexture");
}

void MRTextureButton::setFocusedTexture(TextureSharedPtr focusedTexture) {
    m_focusedTexture = std::move(focusedTexture);
    updateVisualState();
    requestRender("setFocusedTexture");
}

void MRTextureButton::setPatchMargins(float left, float top, float right, float bottom) {
    const Vector4 margins(std::max(0.0f, left), std::max(0.0f, top), std::max(0.0f, right), std::max(0.0f, bottom));
    if (m_patchMargins == margins) {
        return;
    }
    m_patchMargins = margins;
    m_patchMissingLogged = false;
    m_patchDirty = true;
    requestRender("setPatchMargins");
}

void MRTextureButton::setPatchAxisMode(NinePatchAxisMode horizontal, NinePatchAxisMode vertical) {
    if (m_patchAxisH == horizontal && m_patchAxisV == vertical) {
        return;
    }
    m_patchAxisH = horizontal;
    m_patchAxisV = vertical;
    m_patchDirty = true;
    requestRender("setPatchAxisMode");
}

void MRTextureButton::setPatchDrawCenter(bool drawCenter) {
    if (m_patchDrawCenter == drawCenter) {
        return;
    }
    m_patchDrawCenter = drawCenter;
    m_patchDirty = true;
    requestRender("setPatchDrawCenter");
}

Vector2 MRTextureButton::getPatchMinimumSize() const {
    return Vector2(m_patchMargins.x + m_patchMargins.z, m_patchMargins.y + m_patchMargins.w);
}

void MRTextureButton::update(FrameStateSharedPtr frameState) {
    if (m_patchDirty) {
        recalcPatch();
    }
    BaseButton::update(frameState);
}

TextureSharedPtr MRTextureButton::currentTexture() const {
    TextureSharedPtr texture = m_normalTexture;
    switch (m_currentState) {
        case ButtonState::NORMAL:
            texture = m_normalTexture;
            break;
        case ButtonState::HOVER:
            texture = m_hoverTexture;
            break;
        case ButtonState::PRESSED:
            texture = m_pressedTexture;
            break;
        case ButtonState::DISABLED:
            texture = m_disabledTexture;
            break;
        case ButtonState::FOCUSED:
            texture = m_focusedTexture;
            break;
    }
    if (!texture) {
        texture = m_normalTexture;
    }
    return texture;
}

void MRTextureButton::updateVisualState() {
    const TextureSharedPtr texture = currentTexture();
    m_material->setTexture("texture", texture);
    // 九宫格激活时状态贴图切换会改源纹理，标记重算（各态贴图需同尺寸）
    if (patchRequested()) {
        m_patchDirty = true;
    }
}

bool MRTextureButton::patchRequested() const {
    return m_patchMargins.x > 0.0f || m_patchMargins.y > 0.0f || m_patchMargins.z > 0.0f || m_patchMargins.w > 0.0f;
}

void MRTextureButton::recalcPatch() {
    m_patchDirty = false;
    m_patchSourceWidth = 0.0f;
    m_patchSourceHeight = 0.0f;
    const TextureSharedPtr texture = currentTexture();
    if (patchRequested() && texture && texture->getImageType() == ImageType::IMAGE) {
        // 与首次绘制的解码是同一件事，把尺寸就绪提前到 update
        texture->prepare();
        m_patchSourceWidth = static_cast<float>(texture->getWidth());
        m_patchSourceHeight = static_cast<float>(texture->getHeight());
    }
    if (patchRequested() && m_patchSourceWidth > 0.0f && m_patchSourceHeight > 0.0f) {
        const float axisModes = static_cast<float>(static_cast<int>(m_patchAxisH) + 4 * static_cast<int>(m_patchAxisV));
        m_material->setVector("displaySize", getComponent<Transform>()->getSize());
        m_material->setVector("patchMargins", m_patchMargins);
        m_material->setVector("patchRegion", Vector4(0.0f, 0.0f, 1.0f, 1.0f));
        m_material->setVector("patchParams", Vector4(m_patchSourceWidth, m_patchSourceHeight, axisModes, m_patchDrawCenter ? 1.0f : 0.0f));
        m_material->setShader("image_nine_patch");
        m_material->setSSBOLayout(std::make_shared<NinePatchImageSSBOLayout>());
    } else {
        // 清理九宫格路径专属参数（displaySize / patch*），合并批不触发参数绑定护栏
        m_material->removeVector("displaySize");
        m_material->removeVector("patchMargins");
        m_material->removeVector("patchRegion");
        m_material->removeVector("patchParams");
        m_material->setShader("texture_button");
        m_material->setSSBOLayout(std::make_shared<TextureButtonSSBOLayout>());
        if (patchRequested() && !m_patchMissingLogged) {
            m_patchMissingLogged = true;
            LOG_W("MRTextureButton: patch margins set but source texture unavailable, "
                  "falling back to plain texture_button");
        }
    }
    requestRender("patchState");
}

MRTextureButton::MRTextureButton() {
    setWidgetType("MRTextureButton");
    m_material->setShader("texture_button");
    m_material->setSSBOLayout(std::make_shared<TextureButtonSSBOLayout>());
    // 九宫格激活时尺寸直接进 displaySize（texture_button 布局不消费该参数，
    // 激活前不写，避免合并批护栏告警）
    getComponent<Transform>()->addSizeChangeListener([this]() {
        if (patchRequested()) {
            m_material->setVector("displaySize", getComponent<Transform>()->getSize());
            requestRender("transformSizeChanged");
        }
    });
}
} // morrow
