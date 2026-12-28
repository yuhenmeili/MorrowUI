#ifndef MESH_FILTER_H
#define MESH_FILTER_H

#include "morrow/base/Component.h"
#include "morrow/base/Mesh.h"
#include "Vector3.h"

namespace morrow {

class MeshFilter : public Component {
public:
    MeshFilter();

    ~MeshFilter() override = default;

    void awake() override;

    void setUVData(const Vector2& uv0, const Vector2& uv1);

    void setUVData(float x0, float y0, float x1, float y1);

    void setColor(const Vector4& color);

    void setColor(float r, float g, float b, float a);
    
    // 设置网格
    void setMesh(const MeshSharedPtr& mesh);
    
    // 获取网格
    MeshSharedPtr getMesh() const;

    uint64_t getGeometryRevision() const;

    /// 当前 mesh 是否为与 Transform 尺寸匹配的居中矩形四边形（4 顶点 / 6 索引 /
    /// 三角面 / 矩形 UV）。命中时可走共享单位四边形 + 硬件实例化路径。
    bool isStandardCenteredQuad();
    
private:
    MeshSharedPtr m_mesh;
    Vector3 m_lastSize;
    Vector2 m_uv0 = {0.0f, 0.0f};
    Vector2 m_uv1 = {1.0f, 1.0f};
    Vector4 m_color = {1.0f, 1.0f, 1.0f, 1.0f};
    // isStandardCenteredQuad 结果缓存（网格修订号 / 尺寸不变时不重复检查顶点）
    uint64_t m_quadCacheMeshId = 0;
    uint64_t m_quadCacheMeshRevision = 0;
    Vector3 m_quadCacheSize;
    bool m_quadCacheValid = false;
    bool m_quadCacheValue = false;
};

using MeshFilterSharedPtr = std::shared_ptr<MeshFilter>;

} // morrow

#endif // MESH_FILTER_H
