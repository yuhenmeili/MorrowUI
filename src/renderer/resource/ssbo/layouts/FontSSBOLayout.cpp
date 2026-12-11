#include "FontSSBOLayout.h"

#include <cstddef>

#include "../SSBOLayoutBuilder.h"

namespace morrow {

// color0 = fontColor，color1 = outlineColor（描边色，默认全透明 = 关闭），
// geomAttr = (0, 0, 0, alpha)，
// stateAttr = (sdfScale, outlineWidth, outlineSoftness, 0)：
//   sdfScale = 目标字号 / 参考字号 44px（shader 内缩放距离与 AA 带宽）；
//   outlineWidth = 描边宽度 px（0 = 关闭）；
//   outlineSoftness = 边缘过渡带宽 px（默认 0.5 = 与无描边 AA 一致，调大即柔光）。
// outlineColor 用整 vec4 单次读取（MaterialVector4 源，缺失默认全透明）：
// 每实例每帧 1 次参数查找代替 4 次分量查找；关闭描边时 shader 在读到
// outlineWidth <= 0 后提前返回，不消费 color1。
FontSSBOLayout::FontSSBOLayout() {
    m_layout = makeLayout<UIInstanceData>("font");
    m_layout.fields = {
        makeWorldMatrixField("model", offsetof(UIInstanceData, model)),
        makeMaterialVectorField("color0", offsetof(UIInstanceData, color0), SSBOValueSource::MaterialVector4, "fontColor"),
        makeMaterialVectorField("color1", offsetof(UIInstanceData, color1), SSBOValueSource::MaterialVector4, "outlineColor"),
        uiSlotField("geomAttr", offsetof(UIInstanceData, geomAttr), alphaGeomSlot()),
        uiSlotField("stateAttr", offsetof(UIInstanceData, stateAttr),
                    {materialFloat("sdfScale"), materialFloat("outlineWidth"), materialFloat("outlineSoftness"), constantFloat(0.0f)}),
        uiSlotField("extraAttr", offsetof(UIInstanceData, extraAttr), zeroSlot())};
}

}  // namespace morrow
