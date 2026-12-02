#ifndef MORROW_GUI_MRCHECKBOX_H
#define MORROW_GUI_MRCHECKBOX_H

#include <memory>

#include "morrow/elements/MRColor.h"
#include "morrow/elements/MRSelectableButton.h"

namespace morrow {

class MRCheckBox : public MRSelectableButton {
public:
    /// 创建一个带勾选指示器的复选框。
    static std::shared_ptr<MRCheckBox> create();

    /// 设置复选框文字，并在文字变化后重新布局指示器。
    void setText(const std::wstring& text, const std::string& fontName) {
        MRButton::setText(text, fontName);
        layoutIndicator();
    }

    /// 设置指示器方块的内部填充颜色。
    void setIndicatorColor(const Vector4& color);

    /// 使用 RGBA 分量设置指示器方块的内部填充颜色。
    void setIndicatorColor(float r, float g, float b, float a);

    /// 设置指示器方块的边框颜色（悬停/按下时自动提亮）。
    void setIndicatorBorderColor(const Vector4& color);

    /// 使用 RGBA 分量设置指示器方块的边框颜色。
    void setIndicatorBorderColor(float r, float g, float b, float a);

    /// 设置选中时对勾的颜色。
    void setIndicatorCheckedColor(const Vector4& color);

    /// 使用 RGBA 分量设置选中时对勾的颜色。
    void setIndicatorCheckedColor(float r, float g, float b, float a);

protected:
    MRCheckBox();

    void updateVisualState() override;

private:
    void initializeIndicator();

    void layoutIndicator();

    /// 指示器外框（显示为边框色）。
    MRColorSharedPtr m_indicator;
    /// 指示器内部填充（比外框内缩边框宽度）。
    MRColorSharedPtr m_indicatorFill;
    /// 选中时显示的对勾（check_mark shader 绘制）。
    std::shared_ptr<UIWidget> m_checkMark;
    Vector4 m_indicatorColor = Vector4(0.14f, 0.15f, 0.18f, 1.0f);
    Vector4 m_indicatorBorderColor = Vector4(0.47f, 0.50f, 0.56f, 1.0f);
    Vector4 m_indicatorCheckedColor = Vector4(0.92f, 0.94f, 0.97f, 1.0f);
};

using MRCheckBoxSharedPtr = std::shared_ptr<MRCheckBox>;

}  // namespace morrow

#endif  // MORROW_GUI_MRCHECKBOX_H
