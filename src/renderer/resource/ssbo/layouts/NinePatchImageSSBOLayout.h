#pragma once

#include "../SSBOLayoutComponent.h"

namespace morrow {

/// image_nine_patch 的实例绑定：color1/stateAttr/extraAttr 装九宫格参数，
/// color0 固定默认值 (1,1,1,1)。九宫格设计见
/// docs/road_map/NINE_PATCH_TEXTURE_PROPOSAL.md §4.3。
class NinePatchImageSSBOLayout final : public SSBOLayoutComponent {
public:
    NinePatchImageSSBOLayout();
};

}  // namespace morrow
