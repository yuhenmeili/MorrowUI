//
// Created by 0060328 on 25-9-25.
//

#include "morrow/base/MeshFilter.h"
#include "Component.inl"
#include "morrow/base/Transform.h"
#include <algorithm>
#include <cmath>

namespace morrow {
MeshFilter::MeshFilter() {
    m_mesh = Mesh::createQuad(1.0f, 1.0f);
};

void MeshFilter::awake() {
    auto transform = getComponent<Transform>();
    transform->addSizeChangeListener([this, transform]() {
        const auto size = transform->getSize();
        const float halfW = size.x * 0.5f;
        const float halfH = size.y * 0.5f;

        std::vector<Vector3> vertices = {
            Vector3(-halfW, halfH, 0.0f),
            Vector3(halfW, halfH, 0.0f),
            Vector3(halfW, -halfH, 0.0f),
            Vector3(-halfW, -halfH, 0.0f),
        };
        m_mesh->setVertices(vertices);
    });
}

void MeshFilter::setUVData(const Vector2& uv0, const Vector2& uv1) {
    setUVData(uv0.x, uv0.y, uv1.x, uv1.y);
}

void MeshFilter::setUVData(float x0, float y0, float x1, float y1) {
    if (m_uv0.x != x0 || m_uv0.y != y0 || m_uv1.x != x1 || m_uv1.y != y1) {
        m_uv0.set(x0, y0);
        m_uv1.set(x1, y1);
        std::vector<Vector2> uvs = {
            m_uv0,
            Vector2(m_uv1.x, m_uv0.y),
            m_uv1,
            Vector2(m_uv0.x, m_uv1.y)
        };
        m_mesh->setUVs(uvs);
    }
}

void MeshFilter::setColor(const Vector4& color) {
    setColor(color.x, color.y, color.z, color.w);
}

void MeshFilter::setColor(float r, float g, float b, float a) {
    m_color.set(r, g, b, a);
    std::vector<Vector4> colors = {
        m_color,
        m_color,
        m_color,
        m_color
    };
    m_mesh->setColors(colors);
}

void MeshFilter::setMesh(const MeshSharedPtr& mesh) {
    m_mesh = mesh;
}

MeshSharedPtr MeshFilter::getMesh() const {
    return m_mesh;
}

uint64_t MeshFilter::getGeometryRevision() const {
    return m_mesh ? m_mesh->getRevision() : 0;
}

bool MeshFilter::isStandardCenteredQuad() {
    if (!m_mesh) {
        return false;
    }
    auto transform = getComponent<Transform>();
    if (!transform) {
        return false;
    }
    const Vector3 size = transform->getSize();
    const uint64_t meshId = m_mesh->getId();
    const uint64_t revision = m_mesh->getRevision();
    if (m_quadCacheValid && m_quadCacheMeshId == meshId && m_quadCacheMeshRevision == revision &&
        m_quadCacheSize.x == size.x && m_quadCacheSize.y == size.y && m_quadCacheSize.z == size.z) {
        return m_quadCacheValue;
    }

    bool ok = size.x > 0.0f && size.y > 0.0f;
    const auto& vertices = m_mesh->getVertices();
    const auto& indices = m_mesh->getIndices();
    const auto& uvs = m_mesh->getUVs();
    if (ok && m_mesh->getDrawMode() == PrimitiveType::TRIANGLES && vertices.size() == 4 && indices.size() == 6 &&
        uvs.size() == 4) {
        const float halfW = size.x * 0.5f;
        const float halfH = size.y * 0.5f;
        const float eps = 1e-4f;
        auto nearValue = [eps](float a, float b) { return std::fabs(a - b) <= eps * std::max(1.0f, std::fabs(b)); };
        // 顶点顺序约定：TL, TR, BR, BL（与 Mesh::createQuad / 共享单位四边形一致）
        const bool posOk =
            nearValue(vertices[0].x, -halfW) && nearValue(vertices[0].y, halfH) && nearValue(vertices[0].z, 0.0f) &&
            nearValue(vertices[1].x, halfW) && nearValue(vertices[1].y, halfH) && nearValue(vertices[1].z, 0.0f) &&
            nearValue(vertices[2].x, halfW) && nearValue(vertices[2].y, -halfH) && nearValue(vertices[2].z, 0.0f) &&
            nearValue(vertices[3].x, -halfW) && nearValue(vertices[3].y, -halfH) && nearValue(vertices[3].z, 0.0f);
        bool indicesOk = true;
        bool used[4] = {false, false, false, false};
        for (int16_t index : indices) {
            if (index < 0 || index >= 4) {
                indicesOk = false;
                break;
            }
            used[index] = true;
        }
        for (bool value : used) {
            indicesOk = indicesOk && value;
        }
        const Vector2 uv0 = uvs[0];
        const Vector2 uv2 = uvs[2];
        const bool uvOk =
            nearValue(uvs[1].x, uv2.x) && nearValue(uvs[1].y, uv0.y) &&
            nearValue(uvs[3].x, uv0.x) && nearValue(uvs[3].y, uv2.y);
        ok = posOk && indicesOk && uvOk;
    } else {
        ok = false;
    }

    m_quadCacheMeshId = meshId;
    m_quadCacheMeshRevision = revision;
    m_quadCacheSize = size;
    m_quadCacheValid = true;
    m_quadCacheValue = ok;
    return ok;
}
} // morrow
