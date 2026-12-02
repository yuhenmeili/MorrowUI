#include "morrow/elements/MRCheckBox.h"

#include <algorithm>

#include "morrow/base/Transform.h"
#include "renderer/resource/ssbo/layouts/CheckMarkSSBOLayout.h"

namespace morrow {
namespace {

/// 对勾指示器：check_mark shader 以 SDF 折线绘制（圆头圆角、边缘抗锯齿），
/// 仅作为 MRCheckBox 的选中标记，不对外暴露。
class CheckMark : public UIWidget {
public:
    static std::shared_ptr<CheckMark> create() {
        return std::shared_ptr<CheckMark>(new CheckMark());
    }

    void setColor(const Vector4& color) {
        m_material->setVector("color", color);
    }

private:
    CheckMark() : UIWidget(true) {
        setWidgetType("MRCheckMark");
        m_material->setShader("check_mark");
        m_material->setSSBOLayout(std::make_shared<CheckMarkSSBOLayout>());
        m_material->setFloat("rounding", 0.0f);
        m_material->setVector("color", Vector4(0.92f, 0.94f, 0.97f, 1.0f));
        m_material->setVector("displaySize", getComponent<Transform>()->getSize());
        getComponent<Transform>()->addSizeChangeListener([this]() {
            m_material->setVector("displaySize", getComponent<Transform>()->getSize());
        });
    }
};

Vector4 lighten(const Vector4& color, float amount) {
    return Vector4(
        color.x + (1.0f - color.x) * amount,
        color.y + (1.0f - color.y) * amount,
        color.z + (1.0f - color.z) * amount,
        color.w);
}

}  // namespace

std::shared_ptr<MRCheckBox> MRCheckBox::create() {
    auto button = std::shared_ptr<MRCheckBox>(new MRCheckBox());
    button->initializeIndicator();
    return button;
}

MRCheckBox::MRCheckBox() {
    setWidgetType("MRCheckBox");
    setTextAlign(HorizontalAlignment::LEFT, VerticalAlignment::CENTER);
    getComponent<Transform>()->addSizeChangeListener([this]() { layoutIndicator(); });
}

void MRCheckBox::updateVisualState() {
    MRSelectableButton::updateVisualState();
    // 边框随交互态提亮（Godot 语义：悬停/按下更亮，选中略提亮，禁用变暗）
    float emphasis = 0.0f;
    switch (m_currentState) {
        case ButtonState::HOVER:
            emphasis = 0.22f;
            break;
        case ButtonState::PRESSED:
            emphasis = 0.38f;
            break;
        case ButtonState::NORMAL:
            emphasis = isChecked() ? 0.10f : 0.0f;
            break;
        case ButtonState::DISABLED:
        default:
            break;
    }
    if (m_indicator) {
        Vector4 border = lighten(m_indicatorBorderColor, emphasis);
        if (m_currentState == ButtonState::DISABLED)
            border.w *= 0.45f;
        m_indicator->setColor(border);
    }
    if (m_indicatorFill) {
        Vector4 fill = m_indicatorColor;
        if (m_currentState == ButtonState::DISABLED)
            fill.w *= 0.45f;
        m_indicatorFill->setColor(fill);
    }
    if (m_checkMark) {
        if (auto mark = std::dynamic_pointer_cast<CheckMark>(m_checkMark))
            mark->setColor(m_indicatorCheckedColor);
        m_checkMark->setVisible(isChecked());
    }
}

void MRCheckBox::setIndicatorColor(const Vector4& color) {
    m_indicatorColor = color;
    updateVisualState();
}

void MRCheckBox::setIndicatorColor(float r, float g, float b, float a) {
    setIndicatorColor(Vector4(r, g, b, a));
}

void MRCheckBox::setIndicatorBorderColor(const Vector4& color) {
    m_indicatorBorderColor = color;
    updateVisualState();
}

void MRCheckBox::setIndicatorBorderColor(float r, float g, float b, float a) {
    setIndicatorBorderColor(Vector4(r, g, b, a));
}

void MRCheckBox::setIndicatorCheckedColor(const Vector4& color) {
    m_indicatorCheckedColor = color;
    updateVisualState();
}

void MRCheckBox::setIndicatorCheckedColor(float r, float g, float b, float a) {
    setIndicatorCheckedColor(Vector4(r, g, b, a));
}

void MRCheckBox::initializeIndicator() {
    m_indicator = MRColor::create();
    m_indicator->setRounding(5.0f);
    m_indicatorFill = MRColor::create();
    m_indicatorFill->setRounding(3.5f);
    m_checkMark = CheckMark::create();
    m_indicator->addChild(m_indicatorFill);
    m_indicator->addChild(m_checkMark);
    addChild(m_indicator);
    layoutIndicator();
    updateVisualState();
}

void MRCheckBox::layoutIndicator() {
    if (!m_indicator)
        return;
    const Vector3 size = getComponent<Transform>()->getSize();
    constexpr float indicatorSize = 24.0f;
    constexpr float borderWidth = 2.0f;
    constexpr float leftPadding = 12.0f;
    constexpr float textOffset = 48.0f;
    const float innerSize = indicatorSize - borderWidth * 2.0f;
    m_indicator->getComponent<Transform>()->setSize(indicatorSize, indicatorSize);
    m_indicator->getComponent<Transform>()->setPosition(leftPadding, (size.y - indicatorSize) * 0.5f, 0.0f);
    m_indicatorFill->getComponent<Transform>()->setSize(innerSize, innerSize);
    m_indicatorFill->getComponent<Transform>()->setPosition(borderWidth, borderWidth, 0.0f);
    m_checkMark->getComponent<Transform>()->setSize(indicatorSize, indicatorSize);
    m_checkMark->getComponent<Transform>()->setPosition(0.0f, 0.0f, 0.0f);
    if (m_label) {
        m_label->getComponent<Transform>()->setPosition(textOffset, 0.0f, 0.0f);
        m_label->getComponent<Transform>()->setSize(std::max(0.0f, size.x - textOffset - 8.0f), size.y);
    }
}

}  // namespace morrow
