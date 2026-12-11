//
// Created by 0060328 on 25-10-9.
//

#include "FontPage.h"
#include "GpuTypes.h"
#include "TextureInternal.h"

#include <algorithm>
#include <cstring>

#include "GlobalObject.h"

namespace morrow {
namespace {
// 与原 DynamicFont::ATLAS_PADDING 一致：字符间填充像素
constexpr int32_t kAtlasPadding = 1;
} // namespace

FontPage::FontPage(int32_t size): Texture(ImageType::TEXT) {
    // 图集存 SDF（有向距离场），重建依赖双线性插值，必须使用 LINEAR 过滤。
    // 单通道 R8：两个字体 shader 只取 .r，设备层 PixelDataFormat::R 已支持。
    m_textureInfo->imageWidth = size;
    m_textureInfo->imageHeight = size;
    m_textureInfo->format = PixelDataFormat::R;
    m_textureInfo->minFilterType = SamplerMinFilter::LINEAR;
    m_textureInfo->magFilterType = SamplerMagFilter::LINEAR;
    // 内容走 WriteCell → 镜像 → render() 的子区域上传，不走基类的整图部署。
    m_textureInfo->textureNeedUpLoad = false;
    // updateSubTexture2D 读取 imageType（TEXT → 解包对齐 1）与 format（GL_RED）。
    auto& data = *m_textureData;
    data.imageType = ImageType::TEXT;
    data.width = size;
    data.height = size;
    data.format = PixelDataFormat::R;
    data.minFilterType = SamplerMinFilter::LINEAR;
    data.magFilterType = SamplerMagFilter::LINEAR;
    // 镜像清零：背景纹素 = 距离 -8px（全外），与单元边缘取值连续，
    // 双线性采样不会串到相邻字形。
    m_mirror.assign(static_cast<size_t>(size) * size, 0);
}

bool FontPage::TryPlace(int32_t width, int32_t height, int32_t& outX, int32_t& outY) {
    const int32_t size = m_textureInfo->imageWidth;
    if (width + kAtlasPadding > size || height + kAtlasPadding > size) {
        return false; // 单元本身超过页尺寸
    }
    // 先在局部变量里试，成功才提交游标：调用方可能按页扫描试放，
    // 失败路径不得污染该页的装箱状态
    int32_t nextX = m_cursorX;
    int32_t nextY = m_cursorY;
    int32_t nextRowHeight = m_rowHeight;
    if (nextX + width + kAtlasPadding > size) {
        nextX = kAtlasPadding;
        nextY += nextRowHeight + kAtlasPadding;
        nextRowHeight = 0;
    }
    if (nextY + height + kAtlasPadding > size) {
        return false; // 页放不下：调用方新建下一页或触发回收
    }
    nextRowHeight = std::max(nextRowHeight, height);
    outX = nextX;
    outY = nextY;
    m_cursorX = nextX + width + kAtlasPadding;
    m_cursorY = nextY;
    m_rowHeight = nextRowHeight;
    return true;
}

void FontPage::ResetPacking() {
    m_cursorX = kAtlasPadding;
    m_cursorY = kAtlasPadding;
    m_rowHeight = 0;
}

void FontPage::WriteCell(int32_t x, int32_t y, int32_t width, int32_t height, const unsigned char* sourceData) {
    const int32_t imageWidth = m_textureInfo->imageWidth;
    for (int32_t row = 0; row < height; ++row) {
        std::memcpy(m_mirror.data() + static_cast<size_t>(y + row) * imageWidth + x,
                    sourceData + static_cast<size_t>(row) * width, static_cast<size_t>(width));
    }
    if (m_dirty) {
        m_dirtyX0 = std::min(m_dirtyX0, x);
        m_dirtyY0 = std::min(m_dirtyY0, y);
        m_dirtyX1 = std::max(m_dirtyX1, x + width);
        m_dirtyY1 = std::max(m_dirtyY1, y + height);
    } else {
        m_dirty = true;
        m_dirtyX0 = x;
        m_dirtyY0 = y;
        m_dirtyX1 = x + width;
        m_dirtyY1 = y + height;
    }
}

void FontPage::render(FrameStateSharedPtr /*frameState*/) {
    if (!TextureInternal::handleRef(*this).isValid()) {
        // 惰性初始化：首个字形写入镜像后才创建 GPU 纹理，且只分配显存
        //（空数据 glTexImage2D，bytes = 0 时代理侧不拷贝像素）。
        // 从未使用的字体不在启动期上传一张全零图集。
        TextureInternal::handleRef(*this) = RENDERINGTHREAD->createTexture2D(m_textureInfo->imageType);
        auto& data = *m_textureData;
        data.bytes = 0;
        data.compressedTexture = false;
        data.pixels = nullptr;
        data.cpuPixelOwner.reset();
        data.gpuUseCompleteCallback = nullptr;
        RENDERINGTHREAD->updateTexture2D(TextureInternal::handleRef(*this), data);
    }
    if (m_dirty) {
        UploadDirtyRegion();
    }
}

void FontPage::UploadDirtyRegion() {
    const int32_t x = m_dirtyX0;
    const int32_t y = m_dirtyY0;
    const int32_t width = m_dirtyX1 - m_dirtyX0;
    const int32_t height = m_dirtyY1 - m_dirtyY0;
    const int32_t imageWidth = m_textureInfo->imageWidth;
    // 暂存缓冲必须从镜像按脏矩形整块拷出：脏矩形是"自上次上传以来写入单元
    // 的并集"，其中夹着先前帧已上传的字形——清零后只填新单元会把它们抹掉。
    m_staging.resize(static_cast<size_t>(width) * height);
    for (int32_t row = 0; row < height; ++row) {
        std::memcpy(m_staging.data() + static_cast<size_t>(row) * width,
                    m_mirror.data() + static_cast<size_t>(y + row) * imageWidth + x, static_cast<size_t>(width));
    }
    auto& data = *m_textureData;
    data.pixels = nullptr;
    data.cpuPixelOwner.reset();
    RENDERINGTHREAD->updateSubTexture2D(TextureInternal::handleRef(*this), data, x, y, width, height, m_staging.data());
    // 同一纹理对象内容变化：递增修订号，供背景模糊等内容缓存签名识别。
    markContentDirty();
    m_dirty = false;
    ++m_uploadCount;
    m_uploadBytes += static_cast<uint64_t>(width) * height;
}
} // morrow
