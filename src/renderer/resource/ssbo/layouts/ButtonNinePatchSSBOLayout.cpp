#include "ButtonNinePatchSSBOLayout.h"

#include <cstddef>

#include "../SSBOLayoutBuilder.h"

namespace morrow {

// color0 = 材质参数 color（状态底色染色，image_nine_patch.frag 乘 instanceColor），
// 其余槽位与 NinePatchImageSSBOLayout 一致：color1 = patchMargins，
// geomAttr = displaySize/rounding/alpha，stateAttr = patchRegion，
// extraAttr = patchParams。useTexture 参数在此变体不适用（九宫格必有纹理），
// 启用前由 MRButton 移除（Material::removeFloat）。
ButtonNinePatchSSBOLayout::ButtonNinePatchSSBOLayout() {
    m_layout = makeLayout<UIInstanceData>("button_nine_patch");
    m_layout.fields = {
        makeWorldMatrixField("model", offsetof(UIInstanceData, model)),
        makeMaterialVectorField("color0", offsetof(UIInstanceData, color0), SSBOValueSource::MaterialVector4, "color"),
        uiSlotField("color1", offsetof(UIInstanceData, color1), materialVector4Slot("patchMargins")),
        uiSlotField("geomAttr", offsetof(UIInstanceData, geomAttr), displayGeomSlot()),
        uiSlotField("stateAttr", offsetof(UIInstanceData, stateAttr), materialVector4Slot("patchRegion")),
        uiSlotField("extraAttr", offsetof(UIInstanceData, extraAttr), materialVector4Slot("patchParams"))};
}

}  // namespace morrow
