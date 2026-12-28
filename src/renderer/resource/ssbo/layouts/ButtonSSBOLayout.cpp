#include "ButtonSSBOLayout.h"

#include <cstddef>

#include "../SSBOLayoutBuilder.h"

namespace morrow {

// color0 = color，geomAttr = (displaySize.x, displaySize.y, rounding, alpha)，
// stateAttr.x = useTexture；extraAttr = mesh UV 矩形（实例化四边形路径用）。
ButtonSSBOLayout::ButtonSSBOLayout() {
    m_layout = makeLayout<UIInstanceData>("button");
    m_layout.fields = {
        makeWorldMatrixField("model", offsetof(UIInstanceData, model)),
        makeMaterialVectorField("color0", offsetof(UIInstanceData, color0), SSBOValueSource::MaterialVector4, "color"),
        uiSlotField("color1", offsetof(UIInstanceData, color1), defaultColorSlot()),
        uiSlotField("geomAttr", offsetof(UIInstanceData, geomAttr), displayGeomSlot()),
        uiSlotField("stateAttr", offsetof(UIInstanceData, stateAttr),
                    {materialFloat("useTexture"), constantFloat(0.0f), constantFloat(0.0f), constantFloat(0.0f)}),
        makeMeshUVRectField("extraAttr", offsetof(UIInstanceData, extraAttr))};
}

}  // namespace morrow
