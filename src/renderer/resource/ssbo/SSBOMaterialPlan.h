#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "morrow/Material.h"
#include "ssbo/SSBOFieldBinding.h"

namespace morrow {

// 单分量解析结果：指向 Material 参数节点内稳定地址（unordered_map 节点在
// rehash 后地址不变；参数名删除/新增会推进 paramNameRevision 触发计划重建）。
struct SSBOResolvedComponent {
    enum class Kind : uint8_t {
        Constant,
        MaterialFloat,
        MaterialVectorComponent,
    };
    Kind kind = Kind::Constant;
    float constant = 0.0f;
    const float* floatSource = nullptr;
    const VectorVariant* vectorSource = nullptr;
    int component = 0;
};

struct SSBOResolvedField {
    SSBOFieldKind kind = SSBOFieldKind::Custom;
    size_t offset = 0;
    ShaderDataType type = ShaderDataType::Vector4;
    const VectorVariant* vectorSource = nullptr;  // MaterialVector
    SSBOResolvedComponent components[4];          // PackedVector4
};

struct SSBOMaterialPlan {
    std::string layoutName;
    uint64_t paramNameRevision = 0;
    std::vector<SSBOResolvedField> fields;
};

}  // namespace morrow
