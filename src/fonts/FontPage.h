//
// Created by 0060328 on 25-10-9.
//
// SDF 字形图集页（单通道 R8，固定边长）：
//   - CPU 侧保留整页镜像（每像素 1 字节），字形写入镜像并扩大脏矩形；
//   - GPU 上传不在写入路径发生，而是惰性的：纹理首次被材质绑定时
//     （Material::apply / applyBatch → Texture::render）建句柄、只分配显存，
//     有脏区则一次 updateSubTexture2D 子区域上传；
//   - 没有新字形的帧没有任何字体相关 GL 命令。
//   - 逐行 shelf 装箱（ATLAS_PADDING=1，与生成语义一致），放不下返回 false，
//     由 DynamicFont 新建下一页——已有字形的 UV 不变，不重建任何 Mesh。
//

#ifndef FONTPAGE_H
#define FONTPAGE_H
#include <vector>

#include "morrow/Texture.h"

namespace morrow {
class FontPage : public Texture {
public:
    explicit FontPage(int32_t size);

    /// 逐行 shelf 装箱：成功返回单元左上角并推进游标；放不下返回 false
    ///（可能已发生行尾换行，游标停在下一行行首——调用方此时应新建页）。
    bool TryPlace(int32_t width, int32_t height, int32_t& outX, int32_t& outY);

    /// 重置装箱游标（页回收后复用）。
    void ResetPacking();

    /// 写入一个字形单元（单通道、紧凑行，sourceData 为 width*height 字节），
    /// 并把该单元并入脏矩形。仅操作 CPU 镜像，不触发 GL 调用。
    void WriteCell(int32_t x, int32_t y, int32_t width, int32_t height, const unsigned char* sourceData);

    bool IsDirty() const { return m_dirty; }

    int32_t GetSize() const { return m_textureInfo->imageWidth; }

    // 上传统计（累计）
    uint64_t GetUploadCount() const { return m_uploadCount; }

    uint64_t GetUploadBytes() const { return m_uploadBytes; }

    /// Texture 虚函数：句柄无效则建句柄并只分配显存（空数据 glTexImage2D），
    /// 页脏则一次子区域上传。由材质绑定时调用，见类注释。
    void render(FrameStateSharedPtr frameState) override;

private:
    void UploadDirtyRegion();

    std::vector<unsigned char> m_mirror;  // R8 整页镜像，背景纹素为 0（= 距离 -8px）
    std::vector<unsigned char> m_staging; // 复用的脏矩形暂存缓冲
    // shelf 装箱游标（与 DynamicFont 原图集游标同语义）
    int32_t m_cursorX = 1;
    int32_t m_cursorY = 1;
    int32_t m_rowHeight = 0;
    bool m_dirty = false;
    int32_t m_dirtyX0 = 0;
    int32_t m_dirtyY0 = 0;
    int32_t m_dirtyX1 = 0;
    int32_t m_dirtyY1 = 0;
    uint64_t m_uploadCount = 0;
    uint64_t m_uploadBytes = 0;
};
} // morrow

#endif //FONTPAGE_H
