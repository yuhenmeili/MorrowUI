#pragma once

#include "../SSBOLayoutComponent.h"

namespace morrow {

/// eye_icon shader 的实例布局：SDF 眼睛图标。
/// color0 = color（图标颜色），geomAttr = (displaySize.x, displaySize.y, rounding, alpha)，
/// stateAttr = (mode, 0, 0, 0)，mode 0 睁眼 / 1 闭眼；形状在片元着色器内由 SDF 求得。
class EyeIconSSBOLayout final : public SSBOLayoutComponent {
public:
    EyeIconSSBOLayout();
};

}  // namespace morrow
