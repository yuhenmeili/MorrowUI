#include "EyeIconSSBOLayout.h"

#include <cstddef>

#include "../SSBOLayoutBuilder.h"

namespace morrow {

// color0 = color（图标颜色），geomAttr = (displaySize.x, displaySize.y, rounding, alpha)，
// stateAttr = (mode, 0, 0, 0)：mode 0 睁眼 / 1 闭眼，形状在片元着色器内由 SDF 求得。
EyeIconSSBOLayout::EyeIconSSBOLayout() {
    m_layout = makeLayout<UIInstanceData>("eye_icon");
    std::array<SSBOComponentSource, 4> state = zeroSlot();
    state[0] = materialFloat("mode");
    m_layout.fields = {
        makeWorldMatrixField("model", offsetof(UIInstanceData, model)),
        makeMaterialVectorField("color0", offsetof(UIInstanceData, color0), SSBOValueSource::MaterialVector4, "color"),
        uiSlotField("color1", offsetof(UIInstanceData, color1), defaultColorSlot()),
        uiSlotField("geomAttr", offsetof(UIInstanceData, geomAttr), displayGeomSlot()),
        uiSlotField("stateAttr", offsetof(UIInstanceData, stateAttr), state),
        uiSlotField("extraAttr", offsetof(UIInstanceData, extraAttr), zeroSlot())};
}

}  // namespace morrow
