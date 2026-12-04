//
// Created by lance on 2022/10/11.
//

#include "morrow/elements/MRBounce.h"
#include "morrow/utils/Log.h"
#include "morrow/helpers/Tween.h"
#include "morrow/base/Transform.h"
#include "renderer/resource/ssbo/layouts/BounceSSBOLayout.h"

#include <algorithm>

namespace morrow
{
MRBounceSharedPtr MRBounce::create()
{
    return std::shared_ptr<MRBounce>(new MRBounce());
}

MRBounce::MRBounce()
{
    setWidgetType("MRBounce");
    m_material->setShader("bounce");
    m_material->setSSBOLayout(std::make_shared<BounceSSBOLayout>());
}

void MRBounce::update(FrameStateSharedPtr frameState)
{
    // bounce.vert 按 scaleRange 在对象空间放大顶点，最多超出 Transform 尺寸
    // scaleRange × 半边长；超出部分需计入包围盒（背景模糊的区域 / 相交判定依赖）
    const Vector3 size = getComponent<Transform>()->getSize();
    m_material->setBoundsMargin(std::max(size.x, size.y) * 0.5f * m_material->getFloatOr("scaleRange", 0.0f));
    UIWidget::update(frameState);
}
}
