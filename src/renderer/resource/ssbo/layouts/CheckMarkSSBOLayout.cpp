#include "CheckMarkSSBOLayout.h"

#include <cstddef>

#include "../SSBOLayoutBuilder.h"

namespace morrow {

// color0 = color（钩子颜色），geomAttr = (displaySize.x, displaySize.y, rounding, alpha)。
// 钩子形状在片元着色器内按 displaySize 归一化后由 SDF 求得，无需额外参数槽。
CheckMarkSSBOLayout::CheckMarkSSBOLayout() {
    m_layout = makeLayout<UIInstanceData>("check_mark");
    m_layout.fields = {
        makeWorldMatrixField("model", offsetof(UIInstanceData, model)),
        makeMaterialVectorField("color0", offsetof(UIInstanceData, color0), SSBOValueSource::MaterialVector4, "color"),
        uiSlotField("color1", offsetof(UIInstanceData, color1), defaultColorSlot()),
        uiSlotField("geomAttr", offsetof(UIInstanceData, geomAttr), displayGeomSlot()),
        uiSlotField("stateAttr", offsetof(UIInstanceData, stateAttr), zeroSlot()),
        uiSlotField("extraAttr", offsetof(UIInstanceData, extraAttr), zeroSlot())};
}

}  // namespace morrow
