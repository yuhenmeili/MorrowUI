//
// TextureInternal — 引擎内部入口：实现层取用 Texture 的 GPU 纹理句柄
//（FontPage 字形页等子系统的惰性创建与子区域上传）。
//
// 句柄值不进公共 API（INTEGRATION.md §3 / ARCHITECTURE.md §8.1）；
// 公共头经 friend struct TextureInternal 授权（MaterialInternal 同型）。
//

#ifndef MORROW_RENDERER_TEXTUREINTERNAL_H_
#define MORROW_RENDERER_TEXTUREINTERNAL_H_

#include "morrow/ResourceHandle.h"
#include "morrow/Texture.h"

namespace morrow {

struct TextureInternal {
    /// 当前纹理句柄（惰性创建前为无效句柄）
    static HwTexture2D handle(const Texture& texture);

    /// 可写句柄引用：FontPage 等路径在渲染线程上惰性创建后回写
    static HwTexture2D& handleRef(Texture& texture);
};

} // namespace morrow

#endif // MORROW_RENDERER_TEXTUREINTERNAL_H_
