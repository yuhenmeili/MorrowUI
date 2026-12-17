#include "NinePatchImageSSBOLayout.h"

#include <cstddef>

#include "../SSBOLayoutBuilder.h"

namespace morrow {

// geomAttr 同 ImageSSBOLayout（displaySize / rounding / alpha）；
// color1 = patchMargins(L,T,R,B)，stateAttr = patchRegion(u0,v0,du,dv)，
// extraAttr = patchParams(srcW,srcH,axisModes,drawCenter)。实例仍是统一的
// 144 字节 UIInstanceData，color0 取默认值。
NinePatchImageSSBOLayout::NinePatchImageSSBOLayout() {
    m_layout = makeLayout<UIInstanceData>("image_nine_patch");
    m_layout.fields = {
        makeWorldMatrixField("model", offsetof(UIInstanceData, model)),
        uiSlotField("color0", offsetof(UIInstanceData, color0), defaultColorSlot()),
        uiSlotField("color1", offsetof(UIInstanceData, color1), materialVector4Slot("patchMargins")),
        uiSlotField("geomAttr", offsetof(UIInstanceData, geomAttr), displayGeomSlot()),
        uiSlotField("stateAttr", offsetof(UIInstanceData, stateAttr), materialVector4Slot("patchRegion")),
        uiSlotField("extraAttr", offsetof(UIInstanceData, extraAttr), materialVector4Slot("patchParams"))};
}

}  // namespace morrow
