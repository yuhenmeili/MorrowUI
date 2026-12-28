//
// Created by 0060328 on 25-10-23.
//

#include "ssbo/SSBOFieldBinding.h"

#include <cstring>

#include "morrow/Material.h"
#include "SSBOLayoutComponent.h"
#include "ssbo/ShaderStorageBuffer.h"
#include "ssbo/SSBOMaterialPlan.h"
#include "MaterialInternal.h"
#include "morrow/base/Transform.h"
#include "morrow/base/Mesh.h"
#include "morrow/base/MeshFilter.h"

namespace morrow {
namespace {
float evalComponentFromMaterial(const SSBOComponentSource& component, const Material& material) {
    switch (component.source) {
        case SSBOValueSource::MaterialFloat:
            return material.getFloatOr(component.materialProperty, 0.0f);
        case SSBOValueSource::MaterialVectorComponent: {
            float value = 0.0f;
            material.tryGetVectorComponent(component.materialProperty, component.sourceComponent, value);
            return value;
        }
        case SSBOValueSource::ConstantFloat:
        default:
            return component.constant;
    }
}

float evalComponent(const SSBOComponentSource& component, const RenderBatch& batch, size_t index) {
    return evalComponentFromMaterial(component, *batch.materials[index]);
}

void writeMeshUVRect(const RenderBatch& batch, size_t index, void* destination) {
    float rect[4] = {0.0f, 0.0f, 1.0f, 1.0f};
    if (index < batch.meshFilters.size() && batch.meshFilters[index]) {
        const auto& mesh = batch.meshFilters[index]->getMesh();
        if (mesh) {
            const auto& uvs = mesh->getUVs();
            if (uvs.size() == 4) {
                rect[0] = uvs[0].x;
                rect[1] = uvs[0].y;
                rect[2] = uvs[2].x - uvs[0].x;
                rect[3] = uvs[2].y - uvs[0].y;
            }
        }
    }
    std::memcpy(destination, rect, sizeof(rect));
}

Vector4 resolvedVector4(const VectorVariant* variant) {
    if (!variant) {
        return Vector4::ZERO;
    }
    return std::visit(
        [](const auto& vec) {
            const size_t count = sizeof(vec.elements) / sizeof(float);
            return Vector4(
                vec.elements[0],
                count > 1 ? vec.elements[1] : 0.0f,
                count > 2 ? vec.elements[2] : 0.0f,
                count > 3 ? vec.elements[3] : 0.0f);
        },
        *variant);
}

float resolvedComponentValue(const SSBOResolvedComponent& component) {
    switch (component.kind) {
        case SSBOResolvedComponent::Kind::MaterialFloat:
            return component.floatSource ? *component.floatSource : 0.0f;
        case SSBOResolvedComponent::Kind::MaterialVectorComponent:
            if (!component.vectorSource) {
                return 0.0f;
            }
            return std::visit(
                [&component](const auto& vec) -> float {
                    const size_t count = sizeof(vec.elements) / sizeof(float);
                    if (component.component < 0 || static_cast<size_t>(component.component) >= count) {
                        return 0.0f;
                    }
                    return vec.elements[component.component];
                },
                *component.vectorSource);
        case SSBOResolvedComponent::Kind::Constant:
        default:
            return component.constant;
    }
}
}  // namespace

size_t shaderDataTypeSize(ShaderDataType type) {
    switch (type) {
        case ShaderDataType::Int:
        case ShaderDataType::Float:
            return 4;
        case ShaderDataType::Vector2:
            return 8;
        case ShaderDataType::Vector3:
            return 12;
        case ShaderDataType::Vector4:
            return 16;
        case ShaderDataType::Matrix3:
            return 36;
        case ShaderDataType::Matrix4:
            return 64;
    }
    return 0;
}

bool writeSSBOField(const SSBOFieldBinding& field, void* destination, const RenderBatch& batch, size_t index) {
    auto* dest = static_cast<uint8_t*>(destination) + field.offset;
    switch (field.kind) {
        case SSBOFieldKind::WorldMatrix: {
            const Matrix4& world = batch.transforms[index]->getWorldMatrix();
            std::memcpy(dest, world.elements, sizeof(Matrix4));
            return true;
        }
        case SSBOFieldKind::MaterialVector: {
            const Vector4 value = batch.materials[index]->getVector4Or(field.materialProperty, Vector4::ZERO);
            std::memcpy(dest, value.elements, shaderDataTypeSize(field.type));
            return true;
        }
        case SSBOFieldKind::PackedVector4: {
            float components[4];
            for (int i = 0; i < 4; ++i) {
                components[i] = evalComponent(field.components[i], batch, index);
            }
            std::memcpy(dest, components, sizeof(components));
            return true;
        }
        case SSBOFieldKind::MeshUVRect: {
            writeMeshUVRect(batch, index, dest);
            return true;
        }
        case SSBOFieldKind::Custom:
        default:
            return false;
    }
}

bool fillSSBOInstance(const SSBOLayout& layout, void* destination, const RenderBatch& batch, size_t index) {
    bool ok = true;
    for (const auto& field : layout.fields) {
        ok = writeSSBOField(field, destination, batch, index) && ok;
    }
    if (layout.filler) {
        layout.filler(destination, batch, static_cast<int>(index));
    }
    return ok;
}

std::shared_ptr<const SSBOMaterialPlan> resolveSSBOMaterialPlan(const Material& material, const SSBOLayout& layout) {
    auto plan = std::make_shared<SSBOMaterialPlan>();
    plan->layoutName = layout.name;
    plan->paramNameRevision = MaterialInternal::paramNameRevision(material);
    plan->fields.reserve(layout.fields.size());

    for (const auto& field : layout.fields) {
        SSBOResolvedField resolved;
        resolved.kind = field.kind;
        resolved.offset = field.offset;
        resolved.type = field.type;
        if (field.kind == SSBOFieldKind::MaterialVector) {
            resolved.vectorSource = MaterialInternal::findVector(material, field.materialProperty);
        } else if (field.kind == SSBOFieldKind::PackedVector4) {
            for (size_t i = 0; i < 4; ++i) {
                const auto& source = field.components[i];
                auto& component = resolved.components[i];
                switch (source.source) {
                    case SSBOValueSource::MaterialFloat:
                        component.kind = SSBOResolvedComponent::Kind::MaterialFloat;
                        component.floatSource = MaterialInternal::findFloat(material, source.materialProperty);
                        break;
                    case SSBOValueSource::MaterialVectorComponent:
                        component.kind = SSBOResolvedComponent::Kind::MaterialVectorComponent;
                        component.vectorSource = MaterialInternal::findVector(material, source.materialProperty);
                        component.component = source.sourceComponent;
                        break;
                    case SSBOValueSource::ConstantFloat:
                    default:
                        component.kind = SSBOResolvedComponent::Kind::Constant;
                        component.constant = source.constant;
                        break;
                }
            }
        }
        plan->fields.push_back(resolved);
    }
    return plan;
}

void fillSSBOInstanceResolved(const SSBOLayout& layout, const SSBOMaterialPlan& plan, void* destination,
                              const RenderBatch& batch, size_t index) {
    auto* base = static_cast<uint8_t*>(destination);
    for (const auto& field : plan.fields) {
        auto* dest = base + field.offset;
        switch (field.kind) {
            case SSBOFieldKind::WorldMatrix: {
                const Matrix4& world = batch.transforms[index]->getWorldMatrix();
                std::memcpy(dest, world.elements, sizeof(Matrix4));
                break;
            }
            case SSBOFieldKind::MaterialVector: {
                const Vector4 value = resolvedVector4(field.vectorSource);
                std::memcpy(dest, value.elements, shaderDataTypeSize(field.type));
                break;
            }
            case SSBOFieldKind::PackedVector4: {
                float components[4];
                for (size_t i = 0; i < 4; ++i) {
                    components[i] = resolvedComponentValue(field.components[i]);
                }
                std::memcpy(dest, components, sizeof(components));
                break;
            }
            case SSBOFieldKind::MeshUVRect:
                writeMeshUVRect(batch, index, dest);
                break;
            case SSBOFieldKind::Custom:
            default:
                break;
        }
    }
    if (layout.filler) {
        layout.filler(destination, batch, static_cast<int>(index));
    }
}

void packSSBOLayoutUniforms(Material& material) {
    const auto layoutComponent = material.getSSBOLayout();
    if (!layoutComponent) {
        return;
    }
    const auto& layout = layoutComponent->getLayout();
    for (const auto& field : layout.fields) {
        switch (field.kind) {
            case SSBOFieldKind::WorldMatrix:
                continue;  // u_model 由 BatchManager 按实例世界矩阵设置
            case SSBOFieldKind::MaterialVector:
                material.setVector(field.shaderField, material.getVector4Or(field.materialProperty, Vector4::ZERO));
                break;
            case SSBOFieldKind::PackedVector4: {
                Vector4 value;
                value.x = evalComponentFromMaterial(field.components[0], material);
                value.y = evalComponentFromMaterial(field.components[1], material);
                value.z = evalComponentFromMaterial(field.components[2], material);
                value.w = evalComponentFromMaterial(field.components[3], material);
                material.setVector(field.shaderField, value);
                break;
            }
            case SSBOFieldKind::MeshUVRect:
                // 网格 UV 矩形由 mesh 决定，标准路径不写统一槽位 uniform
                continue;
            case SSBOFieldKind::Custom:
            default:
                break;
        }
    }
}

void collectLayoutConsumedProperties(const SSBOLayout& layout, std::unordered_set<std::string>& consumed) {
    for (const auto& field : layout.fields) {
        // shaderField（color0/geomAttr 等槽位名）是标准路径 packSSBOLayoutUniforms
        // 写入材质参数表的中间表示，与业务参数同住参数表但非业务参数，视为已消费。
        consumed.insert(field.shaderField);
        if (field.kind == SSBOFieldKind::MaterialVector) {
            consumed.insert(field.materialProperty);
            continue;
        }
        if (field.kind == SSBOFieldKind::PackedVector4) {
            for (const auto& component : field.components) {
                if (component.source == SSBOValueSource::MaterialFloat ||
                    component.source == SSBOValueSource::MaterialVectorComponent) {
                    consumed.insert(component.materialProperty);
                }
            }
        }
    }
}
}  // namespace morrow
