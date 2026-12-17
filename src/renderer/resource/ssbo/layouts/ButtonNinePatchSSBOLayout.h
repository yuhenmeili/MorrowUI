#pragma once

#include "../SSBOLayoutComponent.h"

namespace morrow {

/// MRButton 九宫格背景的实例绑定：与 NinePatchImageSSBOLayout 唯一差别是
/// color0 绑定材质参数 color（按钮状态底色，对着色结果染色）。layout 名不同
/// （button_nine_patch），九宫格按钮与普通九宫格图片不会合并为同一批。
class ButtonNinePatchSSBOLayout final : public SSBOLayoutComponent {
public:
    ButtonNinePatchSSBOLayout();
};

}  // namespace morrow
