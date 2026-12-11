//
// Created by lance on 2022/10/11.
//

#include "morrow/Texture.h"
#include "GpuTypes.h"
#include "TextureInternal.h"

#include <cstring>
#include <fstream>
#include <iostream>

#include "GlobalObject.h"
#include "GPUResourceDomain.h"
#include "MathUtils.h"
#include "PixelFormat.h"
#include "TextureLoader.h"
#include "TextureManager.h"
#include "ToolUtils.h"
#include "morrow/utils/Log.h"
#if MORROW_ENABLE_BASISU
#include "BasisTextureLoader.h"
#include "Ktx2TextureLoader.h"
#endif

namespace {
/// 压缩像素格式决定上传走 glCompressedTexImage2D 还是 glTexImage2D。
bool isCompressedPixelFormat(PixelDataFormat format) {
    return format == PixelDataFormat::COMPRESSED_RGB8_ETC2 || format == PixelDataFormat::COMPRESSED_RGBA8_ETC2_EAC;
}

/// 内存编码图像的格式识别结果。
enum class EncodedImageKind {
    StbImage, ///< png/jpg/bmp 等 stb 支持的常规格式
    Basis,    ///< .basis（文件头 2 字节小端序 "sB"）
    Ktx2,     ///< .ktx2（标识符 «KTX 20»）
};

/// 按魔数识别编码格式；无法识别的交给 stb 尝试。
EncodedImageKind sniffEncodedImageKind(const unsigned char* data, size_t size) {
    static constexpr unsigned char kKtx2Magic[] = {0xAB, 'K', 'T', 'X', ' ', '2', '0', 0xBB};
    if (size >= sizeof(kKtx2Magic) && std::memcmp(data, kKtx2Magic, sizeof(kKtx2Magic)) == 0) {
        return EncodedImageKind::Ktx2;
    }
    if (size >= 2 && data[0] == 's' && data[1] == 'B') {
        return EncodedImageKind::Basis;
    }
    return EncodedImageKind::StbImage;
}
} // namespace

namespace morrow {
TextureSharedPtr Texture::create(ImageType imageType) {
    TextureSharedPtr texturePtr(new Texture(imageType));
    GlobalObject::getInstance().getTextureManager()->addTexture(texturePtr->m_uniqueID, texturePtr);
    return texturePtr;
}

// 内部 GPU 状态（公共头不可见）：纹理句柄。
struct Texture::TextureGpuState {
    HwTexture2D handle{0};
};

Texture::Texture(ImageType imageType) : m_gpuState(std::make_unique<TextureGpuState>()) {
    m_textureData = std::make_unique<TextureData>();
    m_textureInfo->imageType = imageType;
}

Texture::~Texture() {
    LOG_I("cleanupGPU texture {}", getImageInfo().c_str());
    // GPU 纹理删除统一经资源域出口（方案 A，替代 3190a71 的手写销毁顺序防护）：
    // 设备存活则转发删除，引擎已关停则计数丢弃。管理器注销仍在此处判空
    //（CPU 侧注册表，与 GPU 设备关停独立）。
    GPUResourceDomain::current().deleteTexture2D(m_gpuState->handle);
    m_textureInfo->textureDataRawPtr = nullptr;
    if (const auto textureManager = GlobalObject::getInstance().getTextureManager()) {
        textureManager->removeTexture(m_uniqueID);
    }
}

Texture& Texture::setImageUrl(const std::string& imageUrl) {
    if (m_textureInfo->imageUrl != imageUrl) {
        LOG_I("setImageUrl {}", imageUrl);
        m_textureInfo->imageUrl = imageUrl;
        m_textureInfo->encodedImageData.reset();
        m_textureInfo->textureDataSharedPtr.reset();
        m_textureInfo->textureDataRawPtr = nullptr;
        m_textureInfo->textureNeedUpLoad = true;
        ++m_revision;
        REQUESTRENDER;
    }
    return *this;
}

Texture& Texture::setImageBuffer(std::shared_ptr<std::vector<unsigned char>> imageData) {
    LOG_I("setImageBuffer {} bytes", imageData ? imageData->size() : 0);
    m_textureInfo->imageUrl.clear();
    // 先释放对旧 basisData 的别名引用，再清理转码像素，避免别名悬空。
    m_textureInfo->textureDataSharedPtr.reset();
    m_textureInfo->textureDataBuffer.reset();
    m_textureInfo->textureDataRawPtr = nullptr;
#if MORROW_ENABLE_BASISU
    m_textureInfo->basisData.clear();
#endif
    m_textureInfo->encodedImageData = std::move(imageData);
    m_textureInfo->gpuUseCompleteCallback = {};
    m_textureInfo->textureNeedUpLoad = true;
    ++m_revision;
    REQUESTRENDER;
    return *this;
}

Texture& Texture::setImageBuffer(const unsigned char* data, size_t size) {
    if (!data || size == 0) {
        return setImageBuffer(std::shared_ptr<std::vector<unsigned char>>());
    }
    auto imageData = std::make_shared<std::vector<unsigned char>>(data, data + size);
    return setImageBuffer(std::move(imageData));
}

Texture& Texture::setTextureData(std::shared_ptr<unsigned char> textureData, int32_t imageWidth, int32_t imageHeight, PixelDataFormat format, int32_t bytes,
                                 bool compressedTexture) {
    m_textureInfo->textureDataSharedPtr = textureData;
    m_textureInfo->textureDataBuffer.reset();
    m_textureInfo->textureDataRawPtr = nullptr;
    m_textureInfo->gpuUseCompleteCallback = {};
    m_textureInfo->imageWidth = imageWidth;
    m_textureInfo->imageHeight = imageHeight;
    m_textureInfo->format = format;
    m_textureInfo->bytes = bytes;
    m_textureInfo->compressedTexture = compressedTexture;
    m_textureInfo->textureNeedUpLoad = true;
    ++m_revision;
    REQUESTRENDER;
    return *this;
}

Texture& Texture::setTextureData(std::shared_ptr<std::vector<unsigned char>> textureData, int32_t imageWidth, int32_t imageHeight, PixelDataFormat format, bool compressedTexture) {
    m_textureInfo->textureDataSharedPtr.reset();
    m_textureInfo->textureDataBuffer = std::move(textureData);
    m_textureInfo->textureDataRawPtr = m_textureInfo->textureDataBuffer ? m_textureInfo->textureDataBuffer->data() : nullptr;
    m_textureInfo->imageWidth = imageWidth;
    m_textureInfo->imageHeight = imageHeight;
    m_textureInfo->format = format;
    m_textureInfo->bytes = m_textureInfo->textureDataBuffer ? static_cast<int32_t>(m_textureInfo->textureDataBuffer->size()) : 0;
    m_textureInfo->compressedTexture = compressedTexture;
    m_textureInfo->imageType = ImageType::IMAGE;
    m_textureInfo->gpuUseCompleteCallback = {};
    m_textureInfo->textureNeedUpLoad = true;
    ++m_revision;
    REQUESTRENDER;
    return *this;
}

Texture& Texture::setTextureData(void* textureData, int32_t imageWidth, int32_t imageHeight, PixelDataFormat format, int32_t bytes, bool compressedTexture) {
    m_textureInfo->textureDataSharedPtr.reset();
    m_textureInfo->textureDataBuffer.reset();
    m_textureInfo->textureDataRawPtr = textureData;
    m_textureInfo->gpuUseCompleteCallback = {};
    m_textureInfo->imageWidth = imageWidth;
    m_textureInfo->imageHeight = imageHeight;
    m_textureInfo->format = format;
    m_textureInfo->bytes = bytes;
    m_textureInfo->compressedTexture = compressedTexture;
    m_textureInfo->textureNeedUpLoad = true;
    ++m_revision;
    REQUESTRENDER;
    return *this;
}

Texture& Texture::setOESTextureData(void* textureData, int32_t imageWidth, int32_t imageHeight, PixelDataFormat format, int32_t bytes,
                                    std::function<void()> gpuUseCompleteCallback) {
    m_textureInfo->textureDataSharedPtr.reset();
    m_textureInfo->textureDataRawPtr = textureData;
    m_textureInfo->imageWidth = imageWidth;
    m_textureInfo->imageHeight = imageHeight;
    m_textureInfo->format = format;
    m_textureInfo->bytes = bytes;
    m_textureInfo->compressedTexture = false;
    m_textureInfo->imageType = ImageType::OES;
    m_textureInfo->gpuUseCompleteCallback = std::move(gpuUseCompleteCallback);
    m_textureInfo->textureNeedUpLoad = true;
    ++m_revision;
    REQUESTRENDER;
    return *this;
}

Texture& Texture::setTextureName(std::string textureName) {
    m_textureInfo->textureName = textureName;
    return *this;
}

Texture& Texture::setFormat(PixelDataFormat format) {
    m_textureInfo->format = format;
    ++m_revision;
    REQUESTRENDER;
    return *this;
}

Texture& Texture::setMinFilterType(SamplerMinFilter minFilterType) {
    m_textureInfo->minFilterType = minFilterType;
    ++m_revision;
    REQUESTRENDER;
    return *this;
}

Texture& Texture::setMagFilterType(SamplerMagFilter magFilterType) {
    m_textureInfo->magFilterType = magFilterType;
    ++m_revision;
    REQUESTRENDER;
    return *this;
}

Texture& Texture::setWidth(int32_t width) {
    m_textureInfo->imageWidth = width;
    ++m_revision;
    REQUESTRENDER;
    return *this;
}

Texture& Texture::setHeight(int32_t height) {
    m_textureInfo->imageHeight = height;
    ++m_revision;
    REQUESTRENDER;
    return *this;
}

ImageType Texture::getImageType() const {
    return m_textureInfo->imageType;
}

int32_t Texture::getWidth() {
    return m_textureInfo->imageWidth;
}

int32_t Texture::getHeight() {
    return m_textureInfo->imageHeight;
}

uint64_t Texture::getRevision() const {
    return m_revision;
}

std::string Texture::getImageInfo() {
    auto url = m_textureInfo->imageUrl;
    if (!m_textureInfo->textureName.empty()) {
        url += "_" + m_textureInfo->textureName;
    }
    return url;
}

void Texture::prepare() {
    render(nullptr);
}

void Texture::render(FrameStateSharedPtr frameState) {
    if (!m_gpuState->handle.isValid()) {
        m_gpuState->handle = RENDERINGTHREAD->createTexture2D(m_textureInfo->imageType);
    }
        if (m_textureInfo->textureNeedUpLoad) {
            if (m_textureInfo->imageType == ImageType::IMAGE) {
                if (!m_textureInfo->textureDataSharedPtr && !m_textureInfo->textureDataRawPtr) {
                    if (m_textureInfo->encodedImageData) {
                        startLoadImageBuffer();
                    }
#if MORROW_ENABLE_BASISU
                    else if (ToolUtils::endsWith(m_textureInfo->imageUrl, ".basis")) {
                        startLoadBasis();
                    } else if (ToolUtils::endsWith(m_textureInfo->imageUrl, ".ktx2")) {
                        startLoadKtx2();
                    } else {
                        startLoadImage();
                    }
#else
                    else if (ToolUtils::endsWith(m_textureInfo->imageUrl, ".basis") ||
                             ToolUtils::endsWith(m_textureInfo->imageUrl, ".ktx2")) {
                        LOG_E("texture {} requires MORROW_ENABLE_BASISU=ON", m_textureInfo->imageUrl);
                        m_textureInfo->textureNeedUpLoad = false;
                        return;
                    } else {
                        startLoadImage();
                    }
#endif
                }
            }
            deployTexture();
            m_textureInfo->textureNeedUpLoad = false;
        }
}

void Texture::bindTexture(int32_t index) {
    RENDERINGTHREAD->useTexture2D(m_gpuState->handle, index);
}

void Texture::debugTexture(const std::string& widgetIdentityInfo) {
    if (m_textureInfo->textureDataSharedPtr || m_textureInfo->textureDataRawPtr) {
        void* dataPtr = m_textureInfo->textureDataSharedPtr ? m_textureInfo->textureDataSharedPtr.get() : m_textureInfo->textureDataRawPtr;
        std::string imageInfo = widgetIdentityInfo + "_" + getImageInfo();
        std::replace(imageInfo.begin(), imageInfo.end(), '/', '_');
        std::string path = "image_" + imageInfo + "_" + Math::generate_uuid();
        ToolUtils::debugTexture(dataPtr, m_textureInfo->imageWidth, m_textureInfo->imageHeight, path, m_textureInfo->imageType, m_textureInfo->format);
    } else {
        LOG_I("{}", (widgetIdentityInfo + "_" + getImageInfo() + "no textureData to save"));
    }
}

bool Texture::deployTexture() {
    if (!m_textureInfo->textureDataSharedPtr && !m_textureInfo->textureDataRawPtr) {
        return false;
    }
    auto dataPtr = m_textureInfo->textureDataSharedPtr ? m_textureInfo->textureDataSharedPtr.get() : m_textureInfo->textureDataRawPtr;
    m_textureData->pixels = dataPtr;
    m_textureData->width = m_textureInfo->imageWidth;
    m_textureData->height = m_textureInfo->imageHeight;
    m_textureData->format = m_textureInfo->format;
    m_textureData->bytes = m_textureInfo->bytes;
    m_textureData->compressedTexture = m_textureInfo->compressedTexture;
    m_textureData->minFilterType = m_textureInfo->minFilterType;
    m_textureData->magFilterType = m_textureInfo->magFilterType;
    m_textureData->imageType = m_textureInfo->imageType;
    m_textureData->cpuPixelOwner =
        m_textureInfo->textureDataBuffer ? std::static_pointer_cast<void>(m_textureInfo->textureDataBuffer) : std::static_pointer_cast<void>(m_textureInfo->textureDataSharedPtr);
    m_textureData->gpuUseCompleteCallback = std::move(m_textureInfo->gpuUseCompleteCallback);
    RENDERINGTHREAD->updateTexture2D(m_gpuState->handle, *m_textureData);

    // updateTexture2D copies the TextureData into the command payload (or
    // consumes it immediately in single-threaded mode). The Texture object
    // therefore need not retain the CPU upload buffer after submission.
    m_textureInfo->textureDataSharedPtr.reset();
    m_textureInfo->textureDataBuffer.reset();
    m_textureInfo->textureDataRawPtr = nullptr;
    m_textureData->pixels = nullptr;
    m_textureData->cpuPixelOwner.reset();
    return true;
}

void Texture::startLoadImage() {
    LOG_I("start loadImage {}", getImageInfo());
    int32_t comp;
    int32_t re_comp = PixelFormat::componentsLength(m_textureInfo->format);
    unsigned char* textureData = TextureFromFile::load(m_textureInfo->imageUrl.c_str(), &m_textureInfo->imageWidth, &m_textureInfo->imageHeight, &comp, re_comp);
    if (!textureData) {
        LOG_I("loadImageFile {} failed", m_textureInfo->imageUrl);
        m_textureInfo->textureDataSharedPtr.reset();
        return;
    }

    /// shared_ptr will take the ownership of the raw pointer
    /// free is not needed
    /// stbi_image_free(textureData);
    m_textureInfo->textureDataSharedPtr = std::shared_ptr<unsigned char>(textureData, [](unsigned char* ptr) { TextureFromFile::free(ptr); });

    m_textureInfo->bytes = m_textureInfo->imageWidth * m_textureInfo->imageHeight * re_comp;
    m_textureInfo->compressedTexture = false;
    m_onLoaded.notify();
}

void Texture::startLoadBasis() {
#if MORROW_ENABLE_BASISU
    auto loader = std::make_shared<BasisTextureLoader>();
    loader->load(m_textureInfo->imageUrl, m_textureInfo->basisData, m_textureInfo->format);
    auto imageInfo = loader->getImageDesc(0);
    finishBasisuLoad(imageInfo.m_width, imageInfo.m_height, isCompressedPixelFormat(m_textureInfo->format));
#endif
}

void Texture::startLoadKtx2() {
#if MORROW_ENABLE_BASISU
    auto loader = std::make_shared<Ktx2TextureLoader>();
    if (!loader->load(m_textureInfo->imageUrl, m_textureInfo->basisData, m_textureInfo->format)) {
        LOG_I("loadKtx2File {} failed", m_textureInfo->imageUrl);
        m_textureInfo->basisData.clear();
        return;
    }
    finishBasisuLoad(loader->getWidth(), loader->getHeight(), loader->isCompressed());
#endif
}

void Texture::startLoadImageBuffer() {
    auto& encodedImageData = m_textureInfo->encodedImageData;
    if (!encodedImageData || encodedImageData->empty()) {
        encodedImageData.reset();
        return;
    }
    const auto* data = encodedImageData->data();
    const auto size = encodedImageData->size();
    const auto kind = sniffEncodedImageKind(data, size);
#if MORROW_ENABLE_BASISU
    if (kind == EncodedImageKind::Basis) {
        auto loader = std::make_shared<BasisTextureLoader>();
        loader->loadFromMemory(data, size, m_textureInfo->basisData, m_textureInfo->format);
        auto imageInfo = loader->getImageDesc(0);
        finishBasisuLoad(imageInfo.m_width, imageInfo.m_height, isCompressedPixelFormat(m_textureInfo->format));
    } else if (kind == EncodedImageKind::Ktx2) {
        auto loader = std::make_shared<Ktx2TextureLoader>();
        if (!loader->loadFromMemory(data, size, m_textureInfo->basisData, m_textureInfo->format)) {
            LOG_I("loadKtx2FromMemory failed ({})", m_textureInfo->textureName);
            m_textureInfo->basisData.clear();
        } else {
            finishBasisuLoad(loader->getWidth(), loader->getHeight(), loader->isCompressed());
        }
    } else {
        decodeStbImageFromMemory(data, size);
    }
#else
    if (kind != EncodedImageKind::StbImage) {
        LOG_E("texture buffer {} requires MORROW_ENABLE_BASISU=ON", m_textureInfo->textureName);
    } else {
        decodeStbImageFromMemory(data, size);
    }
#endif
    // 解码只尝试一次：无论成败都释放编码字节，避免每次渲染重复解码。
    encodedImageData.reset();
}

void Texture::decodeStbImageFromMemory(const unsigned char* data, size_t size) {
    LOG_I("start loadImageFromMemory {}", getImageInfo());
    int32_t comp;
    int32_t re_comp = PixelFormat::componentsLength(m_textureInfo->format);
    unsigned char* textureData = TextureFromFile::loadFromMemory(data, size, &m_textureInfo->imageWidth, &m_textureInfo->imageHeight, &comp, re_comp);
    if (!textureData) {
        LOG_I("loadImageFromMemory failed, {} bytes", size);
        m_textureInfo->textureDataSharedPtr.reset();
        return;
    }

    /// shared_ptr will take the ownership of the raw pointer
    /// free is not needed
    /// stbi_image_free(textureData);
    m_textureInfo->textureDataSharedPtr = std::shared_ptr<unsigned char>(textureData, [](unsigned char* ptr) { TextureFromFile::free(ptr); });

    m_textureInfo->bytes = m_textureInfo->imageWidth * m_textureInfo->imageHeight * re_comp;
    m_textureInfo->compressedTexture = false;
    m_onLoaded.notify();
}

#if MORROW_ENABLE_BASISU
void Texture::finishBasisuLoad(uint32_t width, uint32_t height, bool compressed) {
    if (m_textureInfo->basisData.empty()) {
        // 转码失败：保持无像素状态，由 render() 的 needUpLoad=false 终止重试。
        return;
    }
    // basisData（basisu::vector）保持像素所有权；textureDataSharedPtr 仅作
    // 别名视图：deleter 持有 TextureInfo 引用保证像素存活到 GPU 上传命令
    // 执行完毕，最后一个引用释放时归还 basisData。此前用 delete[] 包装
    // vector 内部指针，会在 deployTexture 的 reset() 与 vector 析构时双重释放。
    m_textureInfo->textureDataSharedPtr = std::shared_ptr<unsigned char>(
        m_textureInfo->basisData.data(),
        [owner = m_textureInfo](unsigned char*) { owner->basisData.clear(); });
    m_textureInfo->imageWidth = static_cast<int32_t>(width);
    m_textureInfo->imageHeight = static_cast<int32_t>(height);
    m_textureInfo->compressedTexture = compressed;
    m_textureInfo->bytes = static_cast<int32_t>(m_textureInfo->basisData.size());
    m_onLoaded.notify();
}
#endif

void Texture::reUploadTexture(const char* result) {
    m_textureInfo->textureNeedUpLoad = true;
}

HwTexture2D TextureInternal::handle(const Texture& texture) {
    return texture.m_gpuState->handle;
}

HwTexture2D& TextureInternal::handleRef(Texture& texture) {
    return texture.m_gpuState->handle;
}

}  // namespace morrow
