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
    SSBOLayoutComponentSharedPtr ssboLayout;
    // 分段渲染标记（KAWASE_BACKDROP_BLUR_PROPOSAL.md §5.1）：canBatch 保证组内
    // displayLayer 一致，取组首项即可。underlay 批次始终画进 backdrop 段（§8.2）。
    int32_t displayLayer = 0;
    bool isUnderlay = false;
    // 该批走共享单位四边形 + glDrawElementsInstanced（否则仍走合并 VBO + a_batch）
    bool isInstancedQuad = false;
    // 本批次实例数据最近一次进入共享实例 arena 的提交纪元（SSBOManager::beginSubmission）。
    // 同次提交重复绘制（backdrop 多区域 + 屏幕路径）只重绑区间，不重填。
    uint64_t ssboUploadEpoch = 0;
    // 实例数据在 arena 当前分段内的区间（字节偏移/字节数，offset 按偏移对齐）
    uint32_t ssboArenaOffset = 0;
    uint32_t ssboArenaSize = 0;
};

}
#endif //BATCHDATADEFINE_H
