//
// Created by lance on 2023/3/20.
//

#include "morrow/Material.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <utility>

#include "EmbeddedShaders.h"
#include "GlobalObject.h"
#include "GPUResourceDomain.h"
#include "GpuTypes.h"
#include "MaterialInternal.h"
#include "morrow/utils/Log.h"
#include "Scene3DUBO.h"
#include "MaterialUtil.h"
#include "ssbo/SSBOLayoutComponent.h"
#include "ssbo/SSBOMaterialPlan.h"

namespace morrow {

// 内部 GPU 状态（公共头不可见）：program 句柄 + 管线状态 + Scene3D 材质 UBO。
struct Material::GpuState {
    HwGPUProgram shader{0};
    HwGPUProgram batchShader{0};
    HwGPUProgram quadBatchShader{0};
    GraphicsPipelineState pipelineState;
    HwUBO scene3DMaterialUbo{0};
    Scene3DMaterialUBO scene3DMaterialData{};
    bool scene3DMaterialDirty = true;
    std::shared_ptr<const SSBOMaterialPlan> ssboPlan;
};

Material::~Material() {
    // 补齐删除出口：program 与 Scene3D 材质 UBO 均归本材质实例独占（句柄无
    // 共享），删除统一经资源域出口（方案 A）。
    GPUResourceDomain::current().deleteGPUProgram(m_gpuState->shader);
    GPUResourceDomain::current().deleteGPUProgram(m_gpuState->batchShader);
    GPUResourceDomain::current().deleteGPUProgram(m_gpuState->quadBatchShader);
    GPUResourceDomain::current().deleteUBO(m_gpuState->scene3DMaterialUbo);
}

MaterialSharedPtr Material::create() {
    return MaterialSharedPtr(new Material());
}

MaterialSharedPtr Material::create(const std::string& shaderName) {
    return MaterialSharedPtr(new Material(shaderName));
}

Material::Material() : m_gpuState(std::make_unique<GpuState>()) {}

Material::Material(const std::string& shaderName) : m_gpuState(std::make_unique<GpuState>()), m_shaderName(shaderName) {
    loadShader();
}

void Material::setTexture(const std::string& name, const TextureSharedPtr& texture) {
    const std::string key = m_attributePrefix + name;
    auto current = m_textureMap.find(key);
    if (!texture) {
        if (current == m_textureMap.end())
            return;
        m_textureMap.erase(current);
        ++m_batchCompatibilityRevision;
        return;
    }
    if (current != m_textureMap.end() && current->second == texture) {
        return;
    }
    m_textureMap[key] = texture;
    ++m_batchCompatibilityRevision;
}

TextureSharedPtr Material::getTexture(const std::string& name) const {
    auto it = m_textureMap.find(m_attributePrefix + name);
    if (it != m_textureMap.end()) {
        return it->second;
    }
    return nullptr;
}

bool Material::hasTexture(const std::string& name) const {
    return m_textureMap.find(m_attributePrefix + name) != m_textureMap.end();
}

void Material::setVector(const std::string& name, const Vector2& value) {
    const std::string key = m_attributePrefix + name;
    auto it = m_vectorMap.find(key);
    if (it != m_vectorMap.end() && std::holds_alternative<Vector2>(it->second) && std::get<Vector2>(it->second) == value) {
        return; // 值未变：修订号不递增（脏标记 / 渲染签名依赖"真变化"语义）
    }
    const bool isNewParam = (it == m_vectorMap.end());
    m_vectorMap[key] = value;
    if (isNewParam) ++m_paramNameRevision;
    ++m_uniformRevision;
}

void Material::setVector(const std::string& name, const Vector3& value) {
    const std::string key = m_attributePrefix + name;
    auto it = m_vectorMap.find(key);
    if (it != m_vectorMap.end() && std::holds_alternative<Vector3>(it->second) && std::get<Vector3>(it->second) == value) {
        return;
    }
    const bool isNewParam = (it == m_vectorMap.end());
    m_vectorMap[key] = value;
    if (isNewParam) ++m_paramNameRevision;
    ++m_uniformRevision;
}

void Material::setVector(const std::string& name, const Vector4& value) {
    const std::string key = m_attributePrefix + name;
    auto it = m_vectorMap.find(key);
    if (it != m_vectorMap.end() && std::holds_alternative<Vector4>(it->second) && std::get<Vector4>(it->second) == value) {
        return;
    }
    const bool isNewParam = (it == m_vectorMap.end());
    m_vectorMap[key] = value;
    if (isNewParam) ++m_paramNameRevision;
    ++m_uniformRevision;
}

VectorVariant Material::getVector(const std::string& name) const {
    auto it = m_vectorMap.find(m_attributePrefix + name);
    if (it != m_vectorMap.end()) {
        return it->second;
    }
    return Vector4::ZERO;
}

void Material::removeVector(const std::string& name) {
    if (m_vectorMap.erase(m_attributePrefix + name) > 0) {
        ++m_paramNameRevision;
        ++m_uniformRevision;
    }
}

void Material::setMatrix4(const std::string& name, const Matrix4& matrix) {
    const std::string key = m_attributePrefix + name;
    auto it = m_matrix4Map.find(key);
    if (it != m_matrix4Map.end() && it->second == matrix) {
        return; // 值未变：修订号不递增（脏标记 / 渲染签名依赖"真变化"语义）
    }
    const bool isNewParam = (it == m_matrix4Map.end());
    m_matrix4Map[key] = matrix;
    if (isNewParam) ++m_paramNameRevision;
    ++m_uniformRevision;
}

Matrix4 Material::getMatrix4(const std::string& name) const {
    auto it = m_matrix4Map.find(m_attributePrefix + name);
    if (it != m_matrix4Map.end()) {
        return it->second;
    }
    return Matrix4();  // 返回单位矩阵
}

void Material::setFloat(const std::string& name, float value) {
    const std::string key = m_attributePrefix + name;
    auto it = m_floatMap.find(key);
    if (it != m_floatMap.end() && it->second == value) {
        return; // 值未变：修订号不递增（脏标记 / 渲染签名依赖"真变化"语义）
    }
    const bool isNewParam = (it == m_floatMap.end());
    m_floatMap[key] = value;
    if (isNewParam) ++m_paramNameRevision;
    ++m_uniformRevision;
}

float Material::getFloat(const std::string& name) const {
    auto it = m_floatMap.find(m_attributePrefix + name);
    if (it != m_floatMap.end()) {
        return it->second;
    }
    return 0.0f;
}

void Material::removeFloat(const std::string& name) {
    if (m_floatMap.erase(m_attributePrefix + name) > 0) {
        ++m_paramNameRevision;
        ++m_uniformRevision;
    }
}

// ── 类型安全读取（P2：SSBO 字段绑定 / 声明式打包用）──

bool Material::tryGetFloat(std::string_view name, float& value) const {
    auto it = m_floatMap.find(m_attributePrefix + std::string(name));
    if (it == m_floatMap.end()) {
        return false;
    }
    value = it->second;
    return true;
}

float Material::getFloatOr(std::string_view name, float defaultValue) const {
    float value = defaultValue;
    tryGetFloat(name, value);
    return value;
}

bool Material::tryGetVector4(std::string_view name, Vector4& value) const {
    auto it = m_vectorMap.find(m_attributePrefix + std::string(name));
    if (it == m_vectorMap.end()) {
        return false;
    }
    return std::visit(
        [&value](const auto& vec) {
            const size_t count = sizeof(vec.elements) / sizeof(float);
            value = Vector4(
                vec.elements[0],
                count > 1 ? vec.elements[1] : 0.0f,
                count > 2 ? vec.elements[2] : 0.0f,
                count > 3 ? vec.elements[3] : 0.0f);
            return true;
        },
        it->second);
}

Vector4 Material::getVector4Or(std::string_view name, const Vector4& defaultValue) const {
    Vector4 value = defaultValue;
    tryGetVector4(name, value);
    return value;
}

bool Material::tryGetVectorComponent(std::string_view name, int component, float& value) const {
    auto it = m_vectorMap.find(m_attributePrefix + std::string(name));
    if (it == m_vectorMap.end()) {
        return false;
    }
    return std::visit(
        [&value, component](const auto& vec) -> bool {
            const size_t count = sizeof(vec.elements) / sizeof(float);
            if (component < 0 || static_cast<size_t>(component) >= count) {
                return false;
            }
            value = vec.elements[component];
            return true;
        },
        it->second);
}

void Material::setInt(const std::string& name, int32_t value) {
    const std::string key = m_attributePrefix + name;
    auto it = m_intMap.find(key);
    if (it != m_intMap.end() && it->second == value) {
        return; // 值未变：修订号不递增（脏标记 / 渲染签名依赖"真变化"语义）
    }
    const bool isNewParam = (it == m_intMap.end());
    m_intMap[key] = value;
    if (isNewParam) ++m_paramNameRevision;
    ++m_uniformRevision;
}

int32_t Material::getInt(const std::string& name) const {
    auto it = m_intMap.find(m_attributePrefix + name);
    if (it != m_intMap.end()) {
        return it->second;
    }
    return 0;
}

void Material::setBool(const std::string& name, bool value) {
    setInt(name, value ? 1 : 0);
}

bool Material::getBool(const std::string& name) const {
    auto it = m_intMap.find(m_attributePrefix + name);
    if (it != m_intMap.end()) {
        return it->second != 0;
    }
    return false;
}

void Material::setIntArray(const std::string& name, const int32_t* values, int32_t size, int32_t step) {
    IntArrayData int_array_data;
    int_array_data.name = m_attributePrefix + name;
    int_array_data.data = const_cast<int32_t*>(values);
    int_array_data.size = size;
    int_array_data.step = step;
    if (m_intArrayMap.find(int_array_data.name) == m_intArrayMap.end()) {
        ++m_paramNameRevision;
    }
    m_intArrayMap[int_array_data.name] = int_array_data;
    ++m_uniformRevision;
}

void Material::setShader(const std::string& shaderName) {
    if (m_shaderName != shaderName) {
        m_shaderName = shaderName;
        loadShader();
        // 换名后源码已变：作废已编译程序，下次 apply / applyBatch 按新源码
        // 重建。此前只重载源码不重建，绘制过的材质会一直用旧 program（运行期
        // 换 shader 的现有路径：MRImage::setTexture 的纹理类型切换）。
        // 删除经 GPUResourceDomain 出口（不变量 23）；命令 FIFO 保证删除晚于
        // 旧 program 的全部使用命令，重建后新句柄不与在飞命令冲突。
        GPUResourceDomain::current().deleteGPUProgram(m_gpuState->shader);
        GPUResourceDomain::current().deleteGPUProgram(m_gpuState->batchShader);
        GPUResourceDomain::current().deleteGPUProgram(m_gpuState->quadBatchShader);
        m_gpuState->shader = HwGPUProgram{};
        m_gpuState->batchShader = HwGPUProgram{};
        m_gpuState->quadBatchShader = HwGPUProgram{};
        ++m_batchCompatibilityRevision;
        ++m_uniformRevision;
    }
}

std::string Material::getShaderName() const {
    return m_shaderName;
}

HwGPUProgram MaterialInternal::shader(const Material& material) {
    return material.m_gpuState->shader;
}

HwGPUProgram MaterialInternal::batchShader(const Material& material) {
    return material.m_gpuState->batchShader;
}

HwGPUProgram MaterialInternal::instancedQuadBatchShader(const Material& material) {
    return material.m_gpuState->quadBatchShader;
}

bool MaterialInternal::supportsInstancedQuad(const Material& material) {
    return material.m_supportsInstancedQuad;
}

uint64_t MaterialInternal::paramNameRevision(const Material& material) {
    return material.m_paramNameRevision;
}

const SSBOMaterialPlan* MaterialInternal::ssboPlan(const Material& material) {
    return material.m_gpuState->ssboPlan.get();
}

void MaterialInternal::setSSBOPlan(Material& material, std::shared_ptr<const SSBOMaterialPlan> plan) {
    material.m_gpuState->ssboPlan = std::move(plan);
}

const float* MaterialInternal::findFloat(const Material& material, std::string_view name) {
    const std::string key = material.m_attributePrefix + std::string(name);
    auto it = material.m_floatMap.find(key);
    return it == material.m_floatMap.end() ? nullptr : &it->second;
}

const VectorVariant* MaterialInternal::findVector(const Material& material, std::string_view name) {
    const std::string key = material.m_attributePrefix + std::string(name);
    auto it = material.m_vectorMap.find(key);
    return it == material.m_vectorMap.end() ? nullptr : &it->second;
}

void Material::setBlendEnabled(bool enabled) {
    if (m_gpuState->pipelineState.blendEnabled != enabled) {
        m_gpuState->pipelineState.blendEnabled = enabled;
        ++m_batchCompatibilityRevision;
    }
}

void Material::setBlendFunc(BlendFactor srcRgbFactor, BlendFactor dstRgbFactor, BlendFactor srcAlphaFactor, BlendFactor dstAlphaFactor) {
    if (m_gpuState->pipelineState.srcRgbBlendFactor != srcRgbFactor || m_gpuState->pipelineState.dstRgbBlendFactor != dstRgbFactor ||
        m_gpuState->pipelineState.srcAlphaBlendFactor != srcAlphaFactor || m_gpuState->pipelineState.dstAlphaBlendFactor != dstAlphaFactor) {
        m_gpuState->pipelineState.srcRgbBlendFactor = srcRgbFactor;
        m_gpuState->pipelineState.dstRgbBlendFactor = dstRgbFactor;
        m_gpuState->pipelineState.srcAlphaBlendFactor = srcAlphaFactor;
        m_gpuState->pipelineState.dstAlphaBlendFactor = dstAlphaFactor;
        ++m_batchCompatibilityRevision;
    }
}

bool Material::isBlendEnabled() const {
    return m_gpuState->pipelineState.blendEnabled;
}

void Material::getBlendFunc(BlendFactor& srcRgbFactor, BlendFactor& dstRgbFactor, BlendFactor& srcAlphaFactor, BlendFactor& dstAlphaFactor) const {
    srcRgbFactor = m_gpuState->pipelineState.srcRgbBlendFactor;
    dstRgbFactor = m_gpuState->pipelineState.dstRgbBlendFactor;
    srcAlphaFactor = m_gpuState->pipelineState.srcAlphaBlendFactor;
    dstAlphaFactor = m_gpuState->pipelineState.dstAlphaBlendFactor;
}

void Material::setDoubleSided(bool doubleSided) {
    const CullFaceMode cullFaceMode = doubleSided ? CullFaceMode::NONE : CullFaceMode::BACK;
    if (m_gpuState->pipelineState.cullFaceMode != cullFaceMode) {
        m_gpuState->pipelineState.cullFaceMode = cullFaceMode;
        ++m_batchCompatibilityRevision;
    }
}

bool Material::isDoubleSided() const {
    return m_gpuState->pipelineState.cullFaceMode == CullFaceMode::NONE;
}

void Material::setDepthTestEnabled(bool enabled) {
    if (m_gpuState->pipelineState.depthTestEnabled != enabled) {
        m_gpuState->pipelineState.depthTestEnabled = enabled;
        ++m_batchCompatibilityRevision;
    }
}

void Material::setDepthWriteEnabled(bool enabled) {
    if (m_gpuState->pipelineState.depthWriteEnabled != enabled) {
        m_gpuState->pipelineState.depthWriteEnabled = enabled;
        ++m_batchCompatibilityRevision;
    }
}

void Material::setScene3DMaterialUBO(const Scene3DMaterialUBO& materialData) {
    m_gpuState->scene3DMaterialData = materialData;
    m_gpuState->scene3DMaterialDirty = true;
    ++m_uniformRevision;
}

const Scene3DMaterialUBO& Material::getScene3DMaterialUBO() const {
    return m_gpuState->scene3DMaterialData;
}

void Material::bindScene3DMaterialUBO() {
    const HwGPUProgram targetShader = m_gpuState->shader;
    if (!targetShader.isValid()) {
        return;
    }

    if (!m_gpuState->scene3DMaterialUbo.isValid()) {
        m_gpuState->scene3DMaterialUbo = RENDERINGTHREAD->createUBO();
        m_gpuState->scene3DMaterialDirty = true;
    }

    if (m_gpuState->scene3DMaterialDirty) {
        RENDERINGTHREAD->updateUBO(m_gpuState->scene3DMaterialUbo, MaterialUtil::makeUBOData(m_gpuState->scene3DMaterialData));
        m_gpuState->scene3DMaterialDirty = false;
    }

    RENDERINGTHREAD->bindUBO(targetShader, m_gpuState->scene3DMaterialUbo, "Scene3DMaterial", kScene3DMaterialBindingPoint);
}

void Material::apply() {
    if (!m_gpuState->shader.isValid()) {
        m_gpuState->shader = MaterialInternal::buildShader(*this);
    }
    const HwGPUProgram targetShader = m_gpuState->shader;
    if (!targetShader.isValid()) {
        LOG_E("shader is missing");
        return;
    }

    m_gpuState->pipelineState.program = targetShader;
    RENDERINGTHREAD->bindPipelineState(m_gpuState->pipelineState);

    // 应用纹理
    int textureIndex = 0;
    for (const auto& pair : m_textureMap) {
        auto texture = pair.second;
        if (!texture)
            continue;
        texture->render(nullptr);
        texture->bindTexture(textureIndex);
        RENDERINGTHREAD->setGPUProgramParamAsInt(targetShader, pair.first, textureIndex);
        textureIndex++;
    }

    // 应用向量
    for (const auto& pair : m_vectorMap) {
        std::visit(
            [targetShader, &pair](const auto& vec) {
                using T = std::decay_t<decltype(vec)>;
                if constexpr (std::is_same_v<T, Vector2>) {
                    RENDERINGTHREAD->setGPUProgramParamAsFloatArray(targetShader, pair.first, vec.elements, 1, 2);
                } else if constexpr (std::is_same_v<T, Vector3>) {
                    RENDERINGTHREAD->setGPUProgramParamAsFloatArray(targetShader, pair.first, vec.elements, 1, 3);
                } else if constexpr (std::is_same_v<T, Vector4>) {
                    RENDERINGTHREAD->setGPUProgramParamAsFloatArray(targetShader, pair.first, vec.elements, 1, 4);
                }
            },
            pair.second);
    }

    // 应用浮点数
    for (const auto& pair : m_floatMap) {
        RENDERINGTHREAD->setGPUProgramParamAsFloat(targetShader, pair.first, pair.second);
    }

    // 应用整数
    for (const auto& pair : m_intMap) {
        RENDERINGTHREAD->setGPUProgramParamAsInt(targetShader, pair.first, pair.second);
    }

    // 应用矩阵
    for (const auto& pair : m_matrix4Map) {
        RENDERINGTHREAD->setGPUProgramParamAsMat4(targetShader, pair.first, pair.second);
    }

    // intArrayData
    for (const auto& pair : m_intArrayMap) {
        RENDERINGTHREAD->setGPUProgramParamAsIntArray(targetShader, pair.first, pair.second.data, pair.second.size, pair.second.step);
    }
}

void Material::applyBatch() {
    MaterialInternal::applyBatch(*this, false);
}

void MaterialInternal::applyBatch(Material& material, bool instancedQuad) {
    auto& gpu = *material.m_gpuState;
    HwGPUProgram& shaderSlot = instancedQuad ? gpu.quadBatchShader : gpu.batchShader;
    if (!shaderSlot.isValid()) {
        shaderSlot = MaterialInternal::buildShader(material, true, instancedQuad);
    }
    const HwGPUProgram targetShader = shaderSlot;
    if (!targetShader.isValid()) {
        LOG_E("shader is missing");
        return;
    }

    gpu.pipelineState.program = targetShader;
    RENDERINGTHREAD->bindPipelineState(gpu.pipelineState);

    // 应用纹理
    int textureIndex = 0;
    for (const auto& pair : material.m_textureMap) {
        auto texture = pair.second;
        texture->render(nullptr);
        texture->bindTexture(textureIndex);
        RENDERINGTHREAD->setGPUProgramParamAsInt(targetShader, pair.first, textureIndex);
        textureIndex++;
    }
}

bool Material::isEqual(std::shared_ptr<Material> other) {
    if (!other) {
        return false;
    }
    const char* layoutName = m_ssboLayout ? m_ssboLayout->getName() : nullptr;
    const char* otherLayoutName = other->m_ssboLayout ? other->m_ssboLayout->getName() : nullptr;
    if (m_shaderName != other->m_shaderName ||
        (layoutName == nullptr) != (otherLayoutName == nullptr) ||
        (layoutName && std::string(layoutName) != otherLayoutName) ||
        !m_gpuState->pipelineState.isEqual(other->m_gpuState->pipelineState) ||
        m_textureMap.size() != other->m_textureMap.size()) {
        return false;
    }

    for (const auto& [name, texture] : m_textureMap) {
        auto it = other->m_textureMap.find(name);
        if (it == other->m_textureMap.end() || it->second != texture) {
            return false;
        }
    }

    return true;
}

bool Material::operator==(const Material& other) const {
    const char* layoutName = m_ssboLayout ? m_ssboLayout->getName() : nullptr;
    const char* otherLayoutName = other.m_ssboLayout ? other.m_ssboLayout->getName() : nullptr;
    if (m_shaderName != other.m_shaderName ||
        (layoutName == nullptr) != (otherLayoutName == nullptr) ||
        (layoutName && std::string(layoutName) != otherLayoutName) ||
        !m_gpuState->pipelineState.isEqual(other.m_gpuState->pipelineState) ||
        m_textureMap.size() != other.m_textureMap.size()) {
        return false;
    }

    for (const auto& [name, texture] : m_textureMap) {
        auto it = other.m_textureMap.find(name);
        if (it == other.m_textureMap.end() || it->second != texture) {
            return false;
        }
    }

    return true;
}

uint64_t Material::getBatchCompatibilityHash() const {
    if (m_cachedBatchCompatibilityRevision == m_batchCompatibilityRevision) {
        return m_cachedBatchCompatibilityHash;
    }

    auto hashCombine = [](uint64_t seed, uint64_t value) { return seed ^ (value + 0x9e3779b97f4a7c15ull + (seed << 6) + (seed >> 2)); };

    uint64_t hash = std::hash<std::string>{}(m_shaderName);
    hash = hashCombine(hash, static_cast<uint64_t>(m_gpuState->pipelineState.blendEnabled));
    hash = hashCombine(hash, static_cast<uint64_t>(m_gpuState->pipelineState.srcRgbBlendFactor));
    hash = hashCombine(hash, static_cast<uint64_t>(m_gpuState->pipelineState.dstRgbBlendFactor));
    hash = hashCombine(hash, static_cast<uint64_t>(m_gpuState->pipelineState.srcAlphaBlendFactor));
    hash = hashCombine(hash, static_cast<uint64_t>(m_gpuState->pipelineState.dstAlphaBlendFactor));
    hash = hashCombine(hash, static_cast<uint64_t>(m_gpuState->pipelineState.cullFaceMode));
    hash = hashCombine(hash, static_cast<uint64_t>(m_gpuState->pipelineState.depthTestEnabled));
    hash = hashCombine(hash, static_cast<uint64_t>(m_gpuState->pipelineState.depthWriteEnabled));
    hash = hashCombine(hash, static_cast<uint64_t>(m_textureMap.size()));
    hash = hashCombine(hash, static_cast<uint64_t>(isSSBOShader()));
    if (m_ssboLayout) {
        hash = hashCombine(hash, std::hash<std::string>{}(m_ssboLayout->getName()));
    }

    // unordered_map iteration order is not stable, so fold each entry independently.
    uint64_t textureHash = 0;
    for (const auto& [name, texture] : m_textureMap) {
        uint64_t entryHash = std::hash<std::string>{}(name);
        entryHash = hashCombine(entryHash, static_cast<uint64_t>(reinterpret_cast<uintptr_t>(texture.get())));
        textureHash ^= entryHash;
    }
    m_cachedBatchCompatibilityHash = hashCombine(hash, textureHash);
    m_cachedBatchCompatibilityRevision = m_batchCompatibilityRevision;
    return m_cachedBatchCompatibilityHash;
}

uint64_t Material::getBatchCompatibilityRevision() const {
    return m_batchCompatibilityRevision;
}

uint64_t Material::getUniformRevision() const {
    return m_uniformRevision;
}

void Material::collectParamNames(std::vector<std::string>& out) const {
    out.reserve(out.size() + m_vectorMap.size() + m_floatMap.size() + m_intMap.size() +
                m_matrix4Map.size() + m_intArrayMap.size());
    // setter 存储键带 attributePrefix（"u_"），这里返回逻辑名（与 layout
    // 绑定表的 materialProperty 同名空间），供合批护栏直接比对。
    auto appendLogical = [this, &out](const std::string& key) {
        if (key.rfind(m_attributePrefix, 0) == 0) {
            out.emplace_back(key, m_attributePrefix.size(), key.size() - m_attributePrefix.size());
        } else {
            out.push_back(key);
        }
    };
    for (const auto& entry : m_vectorMap) {
        appendLogical(entry.first);
    }
    for (const auto& entry : m_floatMap) {
        appendLogical(entry.first);
    }
    for (const auto& entry : m_intMap) {
        appendLogical(entry.first);
    }
    for (const auto& entry : m_matrix4Map) {
        appendLogical(entry.first);
    }
    for (const auto& entry : m_intArrayMap) {
        appendLogical(entry.first);
    }
}

namespace {
// 单个纹理绑定的身份 + 内容修订哈希。unordered_map 遍历序不稳定，逐项独立哈希
// 后由调用方异或折叠（与 getBatchCompatibilityHash 的纹理部分同法）。
uint64_t textureEntryHash(const std::string& name, const TextureSharedPtr& texture) {
    uint64_t textureHash = static_cast<uint64_t>(std::hash<std::string>{}(name));
    textureHash ^= static_cast<uint64_t>(reinterpret_cast<uintptr_t>(texture.get())) + 0x9e3779b97f4a7c15ULL + (textureHash << 6U) + (textureHash >> 2U);
    if (texture) {
        textureHash ^= texture->getRevision() + 0x9e3779b97f4a7c15ULL + (textureHash << 6U) + (textureHash >> 2U);
    }
    return textureHash;
}
}  // namespace

uint64_t Material::getRenderRevisionHash() const {
    uint64_t hash = m_batchCompatibilityRevision;
    hash ^= m_uniformRevision + 0x9e3779b97f4a7c15ULL + (hash << 6U) + (hash >> 2U);
    for (const auto& [name, texture] : m_textureMap) {
        hash ^= textureEntryHash(name, texture);
    }
    return hash;
}

uint64_t Material::getTextureContentSignature() const {
    uint64_t hash = 0xcbf29ce484222325ULL;
    for (const auto& [name, texture] : m_textureMap) {
        hash ^= textureEntryHash(name, texture);
    }
    return hash;
}

void Material::setBoundsMargin(float pixels) {
    m_boundsMargin = std::max(pixels, 0.0f);
}

uint64_t Material::getRevision() const {
    return getBatchCompatibilityRevision();
}

bool Material::isSSBOShader() const {
    // 依据加载后的顶点源码文本判断；内置 SSBO shader 以
    // "#pragma morrow ssbo" 标记（ENABLE_SSBO 为历史写法，兼容保留）。
    if (m_vertexShaderResource.find("#pragma morrow ssbo") != std::string::npos) {
        return true;
    }
    return m_vertexShaderResource.find("ENABLE_SSBO") != std::string::npos;
}

void Material::setSSBOLayout(SSBOLayoutComponentSharedPtr layout) {
    const char* currentName = m_ssboLayout ? m_ssboLayout->getName() : nullptr;
    const char* nextName = layout ? layout->getName() : nullptr;
    if ((currentName == nullptr) != (nextName == nullptr) ||
        (currentName && std::string(currentName) != nextName)) {
        m_ssboLayout = std::move(layout);
        ++m_batchCompatibilityRevision;
    }
}

SSBOLayoutComponentSharedPtr Material::getSSBOLayout() const {
    return m_ssboLayout;
}

namespace {
// chunk 加载：embedded 优先，assets/shaders 文件回退（与主 shader 相同的查找顺序）。
bool loadShaderChunk(const std::string& fileName, std::string& source) {
    if (embedded_shaders::get(fileName, source)) {
        return true;
    }
    std::ifstream chunkFile("assets/shaders/" + fileName);
    if (!chunkFile) {
        return false;
    }
    source.assign(std::istreambuf_iterator<char>(chunkFile), std::istreambuf_iterator<char>());
    return true;
}
}  // namespace

void Material::loadShader() {
    m_supportsInstancedQuad = false;
    const std::string vertexShaderName = m_shaderName + ".vert";
    const std::string fragmentShaderName = m_shaderName + ".frag";

    std::string vertexShaderResource;
    std::string fragmentShaderResource;

    // Packaged builds load shaders directly from the shared library.
    if (embedded_shaders::get(vertexShaderName, vertexShaderResource) && embedded_shaders::get(fragmentShaderName, fragmentShaderResource)) {
        // loaded
    } else {
        // 外部文件回退仅服务于开发调试（内置 shader 均为构建期内嵌）。
        const std::string vertexShaderPath = "assets/shaders/" + vertexShaderName;
        const std::string fragmentShaderPath = "assets/shaders/" + fragmentShaderName;

        std::ifstream vertexShaderFile(vertexShaderPath);
        std::ifstream fragmentShaderFile(fragmentShaderPath);
        if (!vertexShaderFile || !fragmentShaderFile) {
            LOG_E("Failed to load shader '{}' from embedded resources or assets/shaders", m_shaderName);
            m_vertexShaderResource.clear();
            m_fragmentShaderResource.clear();
            return;
        }

        vertexShaderResource.assign(std::istreambuf_iterator<char>(vertexShaderFile), std::istreambuf_iterator<char>());
        fragmentShaderResource.assign(std::istreambuf_iterator<char>(fragmentShaderFile), std::istreambuf_iterator<char>());
    }

    // include 解析（common/ 公共块）：任一阶段失败则 fail-fast，清空源码。
    const MaterialUtil::ShaderChunkLoader chunkLoader = loadShaderChunk;
    std::string includeError;
    if (!MaterialUtil::resolveIncludes(vertexShaderResource, chunkLoader, m_vertexShaderResource, includeError) ||
        !MaterialUtil::resolveIncludes(fragmentShaderResource, chunkLoader, m_fragmentShaderResource, includeError)) {
        LOG_E("Failed to resolve includes for shader '{}': {}", m_shaderName, includeError);
        m_vertexShaderResource.clear();
        m_fragmentShaderResource.clear();
        m_supportsInstancedQuad = false;
        return;
    }
    m_supportsInstancedQuad = m_vertexShaderResource.find("#pragma morrow instanced_quad") != std::string::npos;
}

HwGPUProgram MaterialInternal::buildShader(Material& material, bool enableSSBO, bool instancedQuad) {
    const std::string vertexSource = MaterialUtil::normalizeShaderVersion(material.m_vertexShaderResource);
    const std::string fragmentSource = MaterialUtil::normalizeShaderVersion(material.m_fragmentShaderResource);
    std::string vertexHead;
    std::string fragmentHead;
    MaterialUtil::appendDefaultPrecisionIfNeeded(vertexSource, vertexHead);
    MaterialUtil::appendDefaultPrecisionIfNeeded(fragmentSource, fragmentHead);
    if (enableSSBO) {
        vertexHead += "#define ENABLE_SSBO\n";
        fragmentHead += "#define ENABLE_SSBO\n";
    }
    if (instancedQuad) {
        vertexHead += "#define MORROW_INSTANCED_QUAD\n";
    }
    // 业务宏对两个变体一致注入，避免 SSBO/非 SSBO 路径行为分叉
    for (const auto& define : material.m_defines) {
        vertexHead += "#define " + define + "\n";
        fragmentHead += "#define " + define + "\n";
    }
    return RENDERINGTHREAD->createGPUProgram(material.m_shaderName, MaterialUtil::buildShaderSource(vertexSource, vertexHead), MaterialUtil::buildShaderSource(fragmentSource, fragmentHead));
}
}  // namespace morrow
