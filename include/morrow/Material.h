//
// Created by lance on 2023/3/20.
//

#ifndef MORROW_SHADERMATERIAL_H
#define MORROW_SHADERMATERIAL_H

#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

#include "morrow/Texture.h"
#include "Vector2.h"
#include "Vector3.h"
#include "Vector4.h"

namespace morrow {
class SSBOLayoutComponent;
using SSBOLayoutComponentSharedPtr = std::shared_ptr<const SSBOLayoutComponent>;

struct Scene3DMaterialUBO;

// 引擎内部入口（实现头 MaterialInternal.h 定义）：program 句柄的转交点，
// 句柄值不进公共 API。见 ARCHITECTURE.md §8.1 与 INTEGRATION.md §3。
struct MaterialInternal;

struct IntArrayData {
    std::string name;
    int32_t* data;
    int32_t size;
    int32_t step;
};
using VectorVariant = std::variant<Vector2, Vector3, Vector4>;

class Material : public std::enable_shared_from_this<Material> {
public:
    static std::shared_ptr<Material> create();

    static std::shared_ptr<Material> create(const std::string& shaderName);

    ~Material();

    // Texture相关方法
    void setTexture(const std::string& name, const TextureSharedPtr& texture);

    TextureSharedPtr getTexture(const std::string& name) const;

    bool hasTexture(const std::string& name) const;

    /// 是否绑定了任何纹理。背景模糊只需为带纹理的渲染项计算内容签名与包围盒。
    [[nodiscard]] bool hasTextures() const { return !m_textureMap.empty(); }

    // Vector相关方法
    void setVector(const std::string& name, const Vector2& value);

    void setVector(const std::string& name, const Vector3& value);

    void setVector(const std::string& name, const Vector4& value);

    /// 移除已设置的向量参数（不存在时无操作）。真正移除时递增 uniform 修订号。
    /// 用于控件切换绘制路径后清理不再适用的参数（如九宫格关闭时的 patch* 参数），
    /// 避免 SSBO 合批参数绑定护栏对未消费参数告警（不变量 22）。
    void removeVector(const std::string& name);

    VectorVariant getVector(const std::string& name) const;

    void setMatrix4(const std::string& name, const Matrix4& matrix);

    Matrix4 getMatrix4(const std::string& name) const;

    // Float相关方法
    void setFloat(const std::string& name, float value);

    float getFloat(const std::string& name) const;

    /// 移除已设置的浮点参数（不存在时无操作）。语义同 removeVector。
    void removeFloat(const std::string& name);

    // ── 类型安全读取（SSBO 字段绑定 / 声明式打包用，P2）──
    // 缺失或类型不匹配时返回 false / 回退默认值，不抛 std::bad_variant_access。
    bool tryGetFloat(std::string_view name, float& value) const;

    float getFloatOr(std::string_view name, float defaultValue) const;

    bool tryGetVector4(std::string_view name, Vector4& value) const;

    Vector4 getVector4Or(std::string_view name, const Vector4& defaultValue) const;

    /// 读取 Vector2/3/4 的第 component 个分量（越界返回 false）
    bool tryGetVectorComponent(std::string_view name, int component, float& value) const;

    // Int相关方法
    void setInt(const std::string& name, int32_t value);

    int32_t getInt(const std::string& name) const;

    void setBool(const std::string& name, bool value);

    bool getBool(const std::string& name) const;

    void setIntArray(const std::string& name, const int32_t* values, int32_t size, int32_t step);

    // Shader相关方法：对外仅具名内置 shader（构建期内嵌 + assets/shaders 回退）
    void setShader(const std::string& shaderName);

    std::string getShaderName() const;

    void setBlendEnabled(bool enabled);

    void setBlendFunc(BlendFactor srcRgbFactor, BlendFactor dstRgbFactor, BlendFactor srcAlphaFactor, BlendFactor dstAlphaFactor);

    bool isBlendEnabled() const;

    void getBlendFunc(BlendFactor& srcRgbFactor, BlendFactor& dstRgbFactor, BlendFactor& srcAlphaFactor, BlendFactor& dstAlphaFactor) const;

    void setDoubleSided(bool doubleSided);

    bool isDoubleSided() const;

    void setDepthTestEnabled(bool enabled);

    void setDepthWriteEnabled(bool enabled);

    void setScene3DMaterialUBO(const Scene3DMaterialUBO& materialData);

    const Scene3DMaterialUBO& getScene3DMaterialUBO() const;

    void bindScene3DMaterialUBO();

    // 应用材质参数到Shader
    void apply();

    void applyBatch();

    bool isEqual(std::shared_ptr<Material> other);

    bool operator==(const Material& other) const;

    /// CPU-only batch compatibility fingerprint. Does not create or access GPU resources.
    uint64_t getBatchCompatibilityHash() const;

    uint64_t getBatchCompatibilityRevision() const;

    uint64_t getUniformRevision() const;

    /// Rendering fingerprint including material state and referenced textures.
    uint64_t getRenderRevisionHash() const;

    /// 纹理内容签名：各绑定 Texture 的身份与内容修订号（同一 Texture 换帧内容 →
    /// 签名变化）。只含纹理这一项，不折叠 uniform / 管线状态，便于调用方对
    /// "内容换帧"单独处理（如按区域豁免）。
    uint64_t getTextureContentSignature() const;

    /// 包围盒余量（屏幕像素）：shader 内的顶点位移会超出 Transform 尺寸时，由组件
    /// 声明超出量，供背景模糊的区域 / 相交判定外扩渲染项包围盒。默认 0。
    void setBoundsMargin(float pixels);

    [[nodiscard]] float getBoundsMargin() const { return m_boundsMargin; }

    /// Compatibility alias for existing callers.
    uint64_t getRevision() const;

    /// 诊断：收集已设置的标量/向量/矩阵/数组参数名（无序，setter 逻辑名，
    /// 不含 attributePrefix）。SSBO 合批路径只消费 layout 绑定表字段与纹理
    /// （ARCHITECTURE.md 不变量 22），未登记参数会被静默丢弃；合批护栏据此判定违规。
    void collectParamNames(std::vector<std::string>& out) const;

    bool isSSBOShader() const;

    void setSSBOLayout(SSBOLayoutComponentSharedPtr layout);

    SSBOLayoutComponentSharedPtr getSSBOLayout() const;

private:
    friend struct MaterialInternal;

    /// 内部 GPU 状态（program 句柄 + 管线状态 + Scene3D 材质 UBO），对公共头不可见。
    struct GpuState;
    std::unique_ptr<GpuState> m_gpuState;

    Material();

    explicit Material(const std::string& shaderName);

    void loadShader();

    std::unordered_map<std::string, TextureSharedPtr> m_textureMap;
    std::unordered_map<std::string, VectorVariant> m_vectorMap;
    std::unordered_map<std::string, float> m_floatMap;
    std::unordered_map<std::string, int32_t> m_intMap;
    std::unordered_map<std::string, Matrix4> m_matrix4Map;
    std::unordered_map<std::string, IntArrayData> m_intArrayMap;
    std::string m_shaderName;
    std::string m_attributePrefix = "u_";
    // 业务宏（两个变体一致注入）；ENABLE_SSBO 由 buildShader(enableSSBO) 参数管理
    std::vector<std::string> m_defines;
    std::string m_vertexShaderResource;
    std::string m_fragmentShaderResource;
    uint64_t m_batchCompatibilityRevision = 1;
    uint64_t m_uniformRevision = 1;
    // 参数“名字集合”修订号：仅在参数名新增/删除时递增（参数值变化不递增）。
    // 供 SSBO 参数绑定护栏按修订跳过重复扫描（MaterialInternal::paramNameRevision）。
    uint64_t m_paramNameRevision = 1;
    // 顶点 shader 声明 `#pragma morrow instanced_quad`：支持共享单位四边形实例化路径
    bool m_supportsInstancedQuad = false;
    float m_boundsMargin = 0.0f;
    mutable uint64_t m_cachedBatchCompatibilityRevision = 0;
    mutable uint64_t m_cachedBatchCompatibilityHash = 0;
    SSBOLayoutComponentSharedPtr m_ssboLayout;
};

using MaterialSharedPtr = std::shared_ptr<Material>;
}  // namespace morrow

#endif  // MORROW_SHADERMATERIAL_H
