//
// Created by 0060328 on 25-10-20.
//

#ifndef BATCHDATADEFINE_H
#define BATCHDATADEFINE_H
#include <memory>
#include <vector>
#include "Vector3.h"
#include "Vector4.h"
#include "morrow/ClipRect.h"
#include "ResourceHandle.h"

namespace morrow {
class VertexArray;
class SSBOData;
// SSBO is now a ResourceHandle alias (HwSSBO), defined in ResourceHandle.h
class Transform;
class MeshFilter;
class Material;
class Mesh;
class ShaderStorageBuffer;
class SSBOLayoutComponent;
using SSBOLayoutComponentSharedPtr = std::shared_ptr<const SSBOLayoutComponent>;

using namespace Math;

struct RenderBatch {
    std::string shaderName;
    bool isSSBOShader = false;
    std::shared_ptr<VertexArray> vertexArray;
    std::vector<std::shared_ptr<Material>> materials;
    std::vector<std::shared_ptr<MeshFilter>> meshFilters;
    std::vector<std::shared_ptr<Transform>> transforms;
    ClipRect clipRect;
    std::shared_ptr<ShaderStorageBuffer> ssbo;
    SSBOLayoutComponentSharedPtr ssboLayout;
    // 分段渲染标记（KAWASE_BACKDROP_BLUR_PROPOSAL.md §5.1）：canBatch 保证组内
    // displayLayer 一致，取组首项即可。underlay 批次始终画进 backdrop 段（§8.2）。
    int32_t displayLayer = 0;
    bool isUnderlay = false;
    // 本批次 SSBO 数据最近一次上传所属的主线程上传纪元（SSBOManager::beginUploadEpoch）。
    // 同帧重复绘制（backdrop 多区域 + 屏幕路径）只重填一次，后续 draw 仅重新绑定区间。
    uint64_t ssboUploadEpoch = 0;
};

}
#endif //BATCHDATADEFINE_H
