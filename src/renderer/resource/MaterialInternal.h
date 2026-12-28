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
#include <memory>
#include <string_view>

namespace morrow {

struct SSBOMaterialPlan;

struct MaterialInternal {
    /// 当前 shader 的 program 句柄（未构建时返回无效句柄）
    static HwGPUProgram shader(const Material& material);

    /// SSBO 批路径变体的 program 句柄（未构建时返回无效句柄）
    static HwGPUProgram batchShader(const Material& material);

    /// 构建（或复用）program；enableSSBO 对应批路径变体
    static HwGPUProgram buildShader(Material& material, bool enableSSBO = false, bool instancedQuad = false);

    /// 实例化四边形批路径的 program 句柄（未构建时返回无效句柄）
    static HwGPUProgram instancedQuadBatchShader(const Material& material);

    /// 以指定批路径应用材质（program + 管线状态 + 纹理）；instancedQuad 选择
    /// ENABLE_SSBO + MORROW_INSTANCED_QUAD 变体
    static void applyBatch(Material& material, bool instancedQuad);

    /// 顶点 shader 是否声明 `#pragma morrow instanced_quad`（可走共享单位四边形）
    static bool supportsInstancedQuad(const Material& material);

    /// 材质参数名字集合修订号（仅在参数名新增/删除时递增，值变化不变）
    static uint64_t paramNameRevision(const Material& material);

    /// SSBO 填充计划（按布局/参数名修订缓存于材质）
    static const SSBOMaterialPlan* ssboPlan(const Material& material);
    static void setSSBOPlan(Material& material, std::shared_ptr<const SSBOMaterialPlan> plan);

    /// 参数值节点稳定地址（不存在返回 nullptr；仅参数名集合变化前有效）
    static const float* findFloat(const Material& material, std::string_view name);
    static const VectorVariant* findVector(const Material& material, std::string_view name);
};

} // namespace morrow

#endif // MORROW_RENDERER_MATERIALINTERNAL_H_
