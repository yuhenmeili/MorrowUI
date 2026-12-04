//
// ScreenBounds — 渲染项的屏幕包围盒换算。
// 命中测试（UIWidget::getWorldSpaceAABB / getScreenSpaceAABB）与背景模糊的
// 区域 / 相交判定共用同一套算法，避免两处各算一套产生偏差。
//

#ifndef MORROW_UI_BASE_SCREENBOUNDS_H
#define MORROW_UI_BASE_SCREENBOUNDS_H

#include <algorithm>
#include <array>
#include <limits>

#include "Rect.h"
#include "Vector3.h"
#include "morrow/base/Transform.h"

namespace morrow {

/// Transform 尺寸的四个角点经世界矩阵变换后的世界系外接矩形（中心原点、Y 向上）。
inline Math::Rect transformWorldBounds(const std::shared_ptr<Transform>& transform) {
    if (!transform) {
        return Math::Rect(0.0f, 0.0f, 0.0f, 0.0f);
    }
    const Matrix4& worldMatrix = transform->getWorldMatrix();
    const Vector3 size = transform->getSize();
    const float halfW = size.x * 0.5f;
    const float halfH = size.y * 0.5f;
    std::array<Vector3, 4> corners = {
        Vector3(-halfW, -halfH, 0.0f),
        Vector3(-halfW, halfH, 0.0f),
        Vector3(halfW, -halfH, 0.0f),
        Vector3(halfW, halfH, 0.0f),
    };

    float minX = std::numeric_limits<float>::max();
    float minY = std::numeric_limits<float>::max();
    float maxX = std::numeric_limits<float>::lowest();
    float maxY = std::numeric_limits<float>::lowest();
    for (auto& corner : corners) {
        corner.apply(worldMatrix);
        minX = std::min(minX, corner.x);
        minY = std::min(minY, corner.y);
        maxX = std::max(maxX, corner.x);
        maxY = std::max(maxY, corner.y);
    }
    return Math::Rect(minX, minY, maxX, maxY);
}

/// 世界系外接矩形 → framebuffer 像素系（左上原点、Y 向下）外接矩形。
inline Math::Rect worldBoundsToScreen(const Math::Rect& worldBounds, const Vector3& screenSize) {
    // 世界角点 → 像素系：X 平移半宽，Y 翻转向下。Y 映射单调递减，
    // min/max 交换角色后仍是外接矩形。
    const float halfScreenW = screenSize.x * 0.5f;
    const float halfScreenH = screenSize.y * 0.5f;
    return Math::Rect(worldBounds.Min.x + halfScreenW,
                      halfScreenH - worldBounds.Max.y,
                      worldBounds.Max.x + halfScreenW,
                      halfScreenH - worldBounds.Min.y);
}

} // namespace morrow

#endif // MORROW_UI_BASE_SCREENBOUNDS_H
