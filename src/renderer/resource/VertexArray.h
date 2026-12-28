//
// Created by lance on 2023/12/4.
//

#ifndef MORROW_RENDERER_VERTEXARRAY_H_
#define MORROW_RENDERER_VERTEXARRAY_H_

#include <cstdint>
#include <memory>
#include <vector>
#include "GpuTypes.h"    // HwVBO, HwGPUProgram（无需拉入完整设备接口）

namespace morrow {
struct FrameState;
class Mesh;
class MeshFilter;
using namespace Math;

class VertexArray {
public:
    ~VertexArray();

    void updateFromMeshes(std::shared_ptr<FrameState> frameState, HwGPUProgram program, const std::vector<std::shared_ptr<MeshFilter>>& meshFilters);

    void draw(std::shared_ptr<FrameState> frameState, int32_t instanceCount = 1);

private:
    struct UploadedMeshState {
        // 以 Mesh 唯一 ID + 内容修订号判定缓存是否仍有效：池化复用 VertexArray
        // 时，即使上一任批次的 Mesh 已释放、堆地址被新对象复用，ID 也不会误命中；
        // 同一网格组合则允许跳过重传（批次分组变化不再放大成全部 VBO 重传）。
        uint64_t meshId = 0;
        uint64_t revision = 0;
    };

    bool needsMeshUpload(HwGPUProgram program, const std::vector<std::shared_ptr<MeshFilter>>& meshFilters) const;

    void recordUploadedMeshes(HwGPUProgram program, const std::vector<std::shared_ptr<MeshFilter>>& meshFilters);

    HwVBO m_vbo{0};
    HwVBO m_instanceVBO{0};
    HwGPUProgram m_uploadedProgram{0};
    std::vector<UploadedMeshState> m_uploadedMeshes;
};

using VertexArraySharedPtr = std::shared_ptr<VertexArray>;
}


#endif //MORROW_RENDERER_VERTEXARRAY_H_
