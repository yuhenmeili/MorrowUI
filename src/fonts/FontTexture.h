//
// Created by 0060328 on 25-10-9.
//
// SDF 字形图集纹理（单通道 R8）：
//   - CPU 侧保留整图镜像（每像素 1 字节），字形写入镜像并扩大脏矩形；
//   - GPU 上传不在写入路径发生，而是惰性的：纹理首次被材质绑定时
//     （Material::apply / applyBatch → Texture::render）建句柄、只分配显存，
//     有脏区则一次 updateSubTexture2D 子区域上传；
//   - 没有新字形的帧没有任何字体相关 GL 命令。
//

#ifndef FONTTEXTURE_H
#define FONTTEXTURE_H
#include <vector>

#include "morrow/Texture.h"

namespace morrow {
class FontTexture : public Texture {
public:
    FontTexture(int32_t width, int32_t height);

    /// 写入一个字形单元（单通道、紧凑行，sourceData 为 width*height 字节），
    /// 并把该单元并入脏矩形。仅操作 CPU 镜像，不触发 GL 调用。
    void WriteCell(int32_t x, int32_t y, int32_t width, int32_t height, const unsigned char* sourceData);

    bool IsDirty() const { return m_dirty; }

    /// Texture 虚函数：句柄无效则建句柄并只分配显存（空数据 glTexImage2D），
    /// 页脏则一次子区域上传。由材质绑定时调用，见类注释。
    void render(FrameStateSharedPtr frameState) override;

private:
    void UploadDirtyRegion();

    std::vector<unsigned char> m_mirror;  // R8 整图镜像，背景纹素为 0（= 距离 -8px）
    std::vector<unsigned char> m_staging; // 复用的脏矩形暂存缓冲
    bool m_dirty = false;
    int32_t m_dirtyX0 = 0;
    int32_t m_dirtyY0 = 0;
    int32_t m_dirtyX1 = 0;
    int32_t m_dirtyY1 = 0;
};
} // morrow

#endif //FONTTEXTURE_H
