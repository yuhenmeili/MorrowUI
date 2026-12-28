//
// MaterialInternal — 引擎内部入口：实现层把 Material 的 program 句柄转交给
// 其他引擎内部接口（updateVBO / VertexArray::updateFromMeshes /
// UniformBuffer::bind 等）。
//
// 句柄值不进公共 API（INTEGRATION.md §3："用户接触不到 program 句柄"；
// ARCHITECTURE.md §8.1："公共资源对象不暴露句柄语义"）。公共头经
// friend struct MaterialInternal 授权（fonts_internal::getFont 同型；friend
// 一个带句柄返回值的自由函数会把句柄类型重新带进公共头，故收进 struct）。
//

#ifndef MORROW_RENDERER_MATERIALINTERNAL_H_
#define MORROW_RENDERER_MATERIALINTERNAL_H_

#include "morrow/Material.h"
#include "ResourceHandle.h"

namespace morrow {

struct MaterialInternal {
    /// 当前 shader 的 program 句柄（未构建时返回无效句柄）
    static HwGPUProgram shader(const Material& material);

    /// SSBO 批路径变体的 program 句柄（未构建时返回无效句柄）
    static HwGPUProgram batchShader(const Material& material);

    /// 构建（或复用）program；enableSSBO 对应批路径变体
    static HwGPUProgram buildShader(Material& material, bool enableSSBO = false);

    /// 材质参数名字集合修订号（仅在参数名新增/删除时递增，值变化不变）
    static uint64_t paramNameRevision(const Material& material);
};

} // namespace morrow

#endif // MORROW_RENDERER_MATERIALINTERNAL_H_
