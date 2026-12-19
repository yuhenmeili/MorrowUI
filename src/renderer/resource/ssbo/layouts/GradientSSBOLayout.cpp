#include "GradientSSBOLayout.h"

#include <cstddef>

#include "../SSBOLayoutBuilder.h"

namespace morrow {

// color0 / color1 = 渐变两端颜色，
// geomAttr = (displaySize.x, displaySize.y, rounding, alpha)，
// stateAttr = (mode, direction, param, thickness)：
//   mode 0 双色线性 / 1 色相条 / 2 SV 面板 / 3 透明度棋盘 / 4 圆环光标；
//   direction：0 = 左→右，1 = 下→上；param / thickness 的含义随 mode 见 gradient.frag。
GradientSSBOLayout::GradientSSBOLayout() {
    m_layout = makeLayout<UIInstanceData>("gradient");
    m_layout.fields = {
        makeWorldMatrixField("model", offsetof(UIInstanceData, model)),
        makeMaterialVectorField("color0", offsetof(UIInstanceData, color0), SSBOValueSource::MaterialVector4, "color0"),
        makeMaterialVectorField("color1", offsetof(UIInstanceData, color1), SSBOValueSource::MaterialVector4, "color1"),
        uiSlotField("geomAttr", offsetof(UIInstanceData, geomAttr), displayGeomSlot()),
        uiSlotField("stateAttr", offsetof(UIInstanceData, stateAttr),
                    {materialFloat("mode"), materialFloat("direction"), materialFloat("param"), materialFloat("thickness")}),
        uiSlotField("extraAttr", offsetof(UIInstanceData, extraAttr), zeroSlot())};
}

}  // namespace morrow
