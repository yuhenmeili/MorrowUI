#include "TextureButtonSSBOLayout.h"

#include <cstddef>

#include "../SSBOLayoutBuilder.h"

namespace morrow {

// geomAttr = (displaySize.x, displaySize.y, rounding, alpha)；
// stateAttr = mesh UV 矩形（实例化四边形路径用）。
TextureButtonSSBOLayout::TextureButtonSSBOLayout() {
    m_layout = makeLayout<UIInstanceData>("texture_button");
    m_layout.fields = {
        makeWorldMatrixField("model", offsetof(UIInstanceData, model)),
        uiSlotField("color0", offsetof(UIInstanceData, color0), defaultColorSlot()),
        uiSlotField("color1", offsetof(UIInstanceData, color1), defaultColorSlot()),
        uiSlotField("geomAttr", offsetof(UIInstanceData, geomAttr), displayGeomSlot()),
        makeMeshUVRectField("stateAttr", offsetof(UIInstanceData, stateAttr)),
        uiSlotField("extraAttr", offsetof(UIInstanceData, extraAttr), zeroSlot())};
}

}  // namespace morrow
