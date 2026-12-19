//
// Created by lance on 2025/10/2.
//

#ifndef MORROW_GUI_MRTEXTUREBUTTON_H
#define MORROW_GUI_MRTEXTUREBUTTON_H
#include "morrow/base/BaseButton.h"
#include "morrow/elements/MRImage.h"

namespace morrow {
/// 根据交互状态切换纹理的图片按钮组件。
class MRTextureButton : public BaseButton {
public:
    /// 创建一个纹理按钮。
    static std::shared_ptr<MRTextureButton> create();

    /// 设置默认状态纹理。
    void setNormalTexture(TextureSharedPtr normalTexture);

    /// 设置悬停状态纹理。
    void setHoverTexture(TextureSharedPtr hoverTexture);

    /// 设置按下状态纹理。
    void setPressedTexture(TextureSharedPtr pressedTexture);

    /// 设置禁用状态纹理。
    void setDisabledTexture(TextureSharedPtr disabledTexture);

    /// 设置获得焦点时使用的纹理。
    void setFocusedTexture(TextureSharedPtr focusedTexture);

    /// 九宫格：设置四条边框宽度（源图像素）。全 0 关闭，回到整图显示。
    /// 各状态贴图需同尺寸，否则边框随状态错位。
    void setPatchMargins(float left, float top, float right, float bottom);

    /// 九宫格：设置横 / 纵轴缩放模式（拉伸 / 平铺 / 整数平铺）。
    void setPatchAxisMode(NinePatchAxisMode horizontal, NinePatchAxisMode vertical);

    /// 九宫格：是否绘制中心区（默认绘制）。
    void setPatchDrawCenter(bool drawCenter);

    /// 九宫格：四角不变形所需的控件最小尺寸。
    Vector2 getPatchMinimumSize() const;

    /// 每帧更新当前交互状态对应的纹理绘制。
    void update(FrameStateSharedPtr frameState) override;

protected:
    void updateVisualState() override;

private:
    MRTextureButton();

    TextureSharedPtr currentTexture() const;

    bool patchRequested() const;

    /// 脏标记置位时重算源尺寸并按结果切换 image_nine_patch / texture_button。
    void recalcPatch();

    TextureSharedPtr m_normalTexture;
    TextureSharedPtr m_hoverTexture;
    TextureSharedPtr m_pressedTexture;
    TextureSharedPtr m_disabledTexture;
    TextureSharedPtr m_focusedTexture;

    // ── 九宫格参数 ──
    Vector4 m_patchMargins;
    NinePatchAxisMode m_patchAxisH = NinePatchAxisMode::STRETCH;
    NinePatchAxisMode m_patchAxisV = NinePatchAxisMode::STRETCH;
    bool m_patchDrawCenter = true;
    bool m_patchDirty = false;
    bool m_patchMissingLogged = false;
    float m_patchSourceWidth = 0.0f;
    float m_patchSourceHeight = 0.0f;
};
} // morrow

#endif //MORROW_GUI_MRTEXTUREBUTTON_H
