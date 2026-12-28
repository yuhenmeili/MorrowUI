//
// Filament-style: ring-buffer command queue + flat CommandBuffer payload encoding.
//
// Architecture improvements vs. the old double-buffer design:
//
//  1. RING BUFFER (N=3, async)
//     endFrame() signals the render thread and immediately advances to the
//     next write slot.  It blocks only when ALL slots are occupied (render
//     thread is >2 frames behind).  The old design blocked on EVERY frame.
//
//  2. ZERO-ALLOCATION COMMAND ENCODING
//     Trivial payloads are embedded inline in a pre-allocated flat buffer
//     via CommandBuffer::push<T>().  Non-trivial payloads (shared_ptr /
//     vector / string) use CommandBuffer::pushNT<T>() which calls
//     placement-new and registers a destructor for CommandBuffer::clear().
//     Either way there is no per-command heap allocation for trivial types.
//
//  3. static_cast INSTEAD OF dynamic_cast
//     All hot-path casts are static_cast because we own and control the
//     entire type hierarchy.  This eliminates RTTI lookup overhead.
//

#include "RenderDeviceProxy.h"
#include "GpuTypes.h"

#include <cassert>
#include <cstring>
#include <future>

#include "morrow/utils/Log.h"
#include "GLRenderDevice.h"
#include "PixelFormat.h"
#include "RenderDevice.h"
#include "RenderDeviceProxyBase.h"
#include "ThreadName.h"

namespace morrow {
// ---------------------------------------------------------------------------
// Command-type enum
// ---------------------------------------------------------------------------
enum CommandType {
    Cmd_Unused = 10000,
    Cmd_MakeCurrent,
    Cmd_Present,
    Cmd_Clear,
    Cmd_BindPipelineState,
    Cmd_UseGPUProgram,
    Cmd_CreateGPUProgram,
    Cmd_DeleteGPUProgram,
    Cmd_CreateTexture2D,
    Cmd_DeleteTexture2D,
    Cmd_UseTexture2D,
    Cmd_UpdateTexture2D,
    Cmd_SetClearColor,
    Cmd_SetViewPort,
    Cmd_SetScissorRect,
    Cmd_DumpFrameBuffer,
    Cmd_CreateVBO,
    Cmd_UpdateVBO,
    Cmd_DeleteVBO,
    Cmd_DrawVBO,
    Cmd_DrawInstancedUnitQuad,
    Cmd_SetGPUProgramAsInt,
    Cmd_SetGPUProgramAsFloat,
    Cmd_SetGPUProgramAsVec2,
    Cmd_SetGPUProgramAsVec3,
    Cmd_SetGPUProgramAsVec4,
    Cmd_SetGPUProgramAsMat4,
    Cmd_SetGPUProgramAsIntArray,
    Cmd_SetGPUProgramAsFloatArray,
    Cmd_SetGPUProgramAsMat4Array,
    Cmd_CreateUBO,
    Cmd_UpdateUBO,
    Cmd_BindUBO,
    Cmd_DeleteUBO,
    Cmd_UpdateSSBOArena,
    Cmd_BindSSBOArenaRange,
    Cmd_EndSSBOArenaSubmission,
    Cmd_ReleaseSSBOArena,
    Cmd_CheckSSBOSupport,
    Cmd_QueryTextureFormatSupport,
    Cmd_QueryAllTextureFormats,
    Cmd_SyncRenderThread,
    Cmd_DebugDriver,
    Cmd_UpdateSubTexture2D,
    Cmd_EndFrame,
    Cmd_CreateRenderTarget,
    Cmd_DeleteRenderTarget,
    Cmd_BindRenderTarget,
    Cmd_UnbindRenderTarget,
    Cmd_ClearDepth,
    Cmd_Count
};

// ---------------------------------------------------------------------------
// Payload structs
//
// TRIVIAL  – contain only scalars / raw pointers / plain structs.
//            Embedded inline via CommandBuffer::push<T>().
// NON-TRIVIAL – contain std::string / std::vector / std::shared_ptr.
//               Embedded via CommandBuffer::pushNT<T>() (placement-new +
//               registered destructor).
// ---------------------------------------------------------------------------

// --- Trivial ---
struct InitContextPayload {
    void* window = nullptr;
};

struct BindPipelineStatePayload {
    GraphicsPipelineState state;
};

struct UseGPUProgramPayload {
    HwGPUProgram program{0};
};

struct DeleteGPUProgramPayload {
    HwGPUProgram program{0};
};

struct CreateTexture2DPayload {
    HwTexture2D texture{0};
    ImageType imageType = ImageType::IMAGE;
};

struct DeleteTexture2DPayload {
    HwTexture2D texture{0};
};

struct UseTexture2DPayload {
    HwTexture2D texture{0};
    uint32_t index = 0;
};

struct SetClearColorPayload {
    Vector4 color;
};

struct SetViewPortPayload {
    Vector4 v;
};

struct SetScissorRectPayload {
    int32_t enabled = 0;
    int32_t x = 0;
    int32_t y = 0;
    int32_t width = 0;
    int32_t height = 0;
};

struct DumpFrameBufferPayload {
    int32_t x, y, displayWidth, displayHeight, rectX, rectY, rectWidth, rectHeight, comp;
};

struct CreateVBOPayload {
    HwVBO vbo{0};
};

struct DeleteVBOPayload {
    HwVBO vbo{0};
};

struct DeleteUBOPayload {
    HwUBO ubo{0};
};

struct DrawVBOPayload {
    HwVBO vbo{0};
    int32_t instanceCount = 0;
};

struct DrawInstancedUnitQuadPayload {
    int32_t instanceCount = 0;
};

// GPUProgramParam removed — all uniform setting now uses HwGPUProgram + name string
struct SetGPUProgramParamIntPayload {
    HwGPUProgram program{0};
    std::string uniformName;
    int32_t value = 0;
};

struct SetGPUProgramParamFloatPayload {
    HwGPUProgram program{0};
    std::string uniformName;
    float value = 0;
};

struct SetGPUProgramParamVec2Payload {
    HwGPUProgram program{0};
    std::string uniformName;
    float x = 0, y = 0;
};

struct SetGPUProgramParamVec3Payload {
    HwGPUProgram program{0};
    std::string uniformName;
    float x = 0, y = 0, z = 0;
};

struct SetGPUProgramParamVec4Payload {
    HwGPUProgram program{0};
    std::string uniformName;
    float x = 0, y = 0, z = 0, w = 0;
};

struct SetGPUProgramParamMat4Payload {
    HwGPUProgram program{0};
    std::string uniformName;
    Matrix4 mat;
};

struct CreateUBOPayload {
    HwUBO ubo{0};
};

struct CheckSSBOSupportPayload {
    std::promise<bool> result;
};

/// 多线程下纹理格式支持查询（4.4-3）：主线程无上下文，经命令到渲染线程
/// 查询一次并缓存
struct QueryTextureFormatSupportPayload {
    std::promise<bool> result;
    int32_t format = 0;
};

/// 启动期一次性预热所有解码器会查询的纹理格式（评估 10-4）：一次命令、
/// 一次往返，避免运行期 `isTextureFormatSupported()` 在帧中截断当前帧。
struct QueryAllTextureFormatsPayload {
    std::promise<std::vector<uint8_t>> result;
};

/// 主线程要求渲染线程执行到此为止：promise 兑现即说明此前提交的命令全部执行完
struct SyncRenderThreadPayload {
    std::promise<void> result;
};

// --- Non-trivial (have std::string / std::vector / std::shared_ptr members) ---
struct CreateGPUProgramPayload {
    HwGPUProgram program{0};
    std::string programFileName, vertexShader, fragmentShader;
};

struct UpdateTexture2DPayload {
    HwTexture2D texture{0};
    TextureData data;
    std::shared_ptr<std::vector<uint8_t>> pixelStorage;
};

struct UpdateSubTexture2DPayload {
    HwTexture2D texture{0};
    TextureData data;
    int32_t x = 0, y = 0, width = 0, height = 0;
    std::shared_ptr<std::vector<uint8_t>> pixelStorage;
};

struct UpdateVBOPayload {
    HwGPUProgram program{0};
    HwVBO vbo{0};
    std::shared_ptr<VBOData> vboData;
};

struct BindUBOPayload {
    HwGPUProgram program{0};
    HwUBO ubo{0};
    std::string blockName;
    uint32_t bindingPoint = 0;
};

struct UpdateUBOPayload {
    HwUBO ubo{0};
    std::shared_ptr<UBOData> uboData;
};

struct UpdateSSBOArenaPayload {
    std::shared_ptr<SSBOData> ssboData;
};

struct BindSSBOArenaRangePayload {
    uint32_t bindingPoint = 0;
    uint32_t offset = 0;
    uint32_t size = 0;
};

// --- FBO / depth state payloads ---
struct CreateRenderTargetPayload {
    HwRenderTarget rt{0};
    HwTexture2D colorTexture{0};
    int32_t w = 0, h = 0;
};

struct BindRenderTargetPayload {
    HwRenderTarget rt{0};
};

struct DeleteRenderTargetPayload {
    HwRenderTarget rt{0};
};

struct SetGPUProgramParamIntArrayPayload {
    HwGPUProgram program{0};
    std::string uniformName;
    std::vector<int32_t> values;
    int32_t size = 0, step = 0;
};

struct SetGPUProgramParamFloatArrayPayload {
    HwGPUProgram program{0};
    std::string uniformName;
    std::vector<float> values;
    int32_t size = 0, step = 0;
};

struct SetGPUProgramParamMat4ArrayPayload {
    HwGPUProgram program{0};
    std::string uniformName;
    std::vector<Matrix4> values;
};

// ---------------------------------------------------------------------------
// Helpers – shorthand so encoding sites are one-liners
// ---------------------------------------------------------------------------
#define CMD_BUF commandBufferForEncoding()

// ---------------------------------------------------------------------------
// Constructor / Destructor
// ---------------------------------------------------------------------------

namespace {
// 单槽容量：0 = 引擎默认。
size_t resolveCommandBufferCapacity(const RenderDeviceOptions& options) {
    return options.commandBufferCapacity ? options.commandBufferCapacity : CommandBuffer::kDefaultCapacity;
}

// 解码器实际会查询的格式。与 OpenglUtils::getFormat 支持的格式集合一致；
// 不在该集合内的格式直接走兼容的懒查询路径（并告警），不扩大启动期日志。
constexpr PixelDataFormat kPrewarmFormats[] = {
    PixelDataFormat::ALPHA,
    PixelDataFormat::R,
    PixelDataFormat::RG,
    PixelDataFormat::RGB,
    PixelDataFormat::RGBA,
    PixelDataFormat::COMPRESSED_RGB8_ETC2,
    PixelDataFormat::COMPRESSED_RGBA8_ETC2_EAC,
};
constexpr int32_t kPrewarmFormatCount = static_cast<int32_t>(sizeof(kPrewarmFormats) / sizeof(kPrewarmFormats[0]));
} // namespace

RenderDeviceProxy::RenderDeviceProxy(PlatformSharedPtr platform, const RenderDeviceOptions& options)
    : RenderDeviceProxyBase(std::move(platform), options),
      m_commandBuffers{CommandBuffer(resolveCommandBufferCapacity(options)),
                       CommandBuffer(resolveCommandBufferCapacity(options)),
                       CommandBuffer(resolveCommandBufferCapacity(options))} {
#ifndef NDEBUG
    m_encodeThreadId = std::this_thread::get_id();
#endif
    m_vboRecyclePool = std::make_unique<VBODataRecyclePool>(256);
    m_uboRecyclePool = std::make_unique<UBODataRecyclePool>(256);
    m_ssboRecyclePool = std::make_unique<SSBODataRecyclePool>(64);
    // 像素缓冲为大对象（全分辨率 RGBA 可达数 MB），只保留少量复用
    m_pixelDataRecyclePool = std::make_unique<PixelDataRecyclePool>(16);

    // Prime the free-slots semaphore so the main thread can run ahead of the
    // render thread without blocking. 默认 1 帧（maxFramesAhead）：环深对吞吐
    // 没有贡献（渲染线程受垂直同步限制），只影响输入延迟与抖动平滑（4.5）。
    // 预置 1 时写槽始终是渲染线程正在执行的槽的后一槽，时序安全不变。
    uint32_t primedAhead = options.maxFramesAhead > 0 ? static_cast<uint32_t>(options.maxFramesAhead) : 1u;
    primedAhead = std::min(primedAhead, kRingSize - 1);
    LOG_I("frame depth: maxFramesAhead={} (ring slots={})", primedAhead, kRingSize);
    for (uint32_t i = 0; i < primedAhead; ++i)
        m_freeSlotsSem.signal();
}

RenderDeviceProxy::~RenderDeviceProxy() {
    stopRenderThread();
    // 固定容量缓冲的峰值诊断（不变量 13）：汇总各环形槽的高水位，
    // 为容量配置（RenderDeviceOptions::commandBufferCapacity）提供实测依据
    {
        size_t peak = 0;
        for (uint32_t i = 0; i < kRingSize; ++i)
            peak = std::max(peak, m_commandBuffers[i].highWaterMark());
        const size_t capacity = m_commandBuffers[0].capacity();
        LOG_I("CommandBuffer high-water summary: capacity={}x{} slots, peak={} ({}%)",
              capacity, kRingSize, peak, capacity ? (peak * 100 / capacity) : 0);
    }
    tryRecycleAll();
    releaseUnsubmittedOESCallbacks();
    // 单线程：主线程持有上下文，排空完成后在此解绑——EGLWindow::terminate
    // 在设备拆除之后运行、已取不到设备，eglDestroySurface 必须在此之前
    // 完成 surface 解绑（4.1 R2）。多线程由渲染线程退出路径解除（R1/R2）
    if (!isThreaded()) {
        m_realDevice->makeCurrent(nullptr);
    }
}

// ---------------------------------------------------------------------------
// Context / window management
// ---------------------------------------------------------------------------

void RenderDeviceProxy::makeCurrent(void* window) {
    if (!m_threaded) {
        m_realDevice->makeCurrent(window);
        return;
    }
    auto* pl = CMD_BUF.push<InitContextPayload>(Cmd_MakeCurrent);
    pl->window = window;
}

void RenderDeviceProxy::present(void* window) {
    if (!m_threaded) {
        m_realDevice->present(window);
        return;
    }
    auto* pl = CMD_BUF.push<InitContextPayload>(Cmd_Present);
    pl->window = window;
}

void RenderDeviceProxy::debugDriver() {
    if (!m_threaded) {
        m_realDevice->debugDriver();
        return;
    }
    CMD_BUF.push(Cmd_DebugDriver);
}

void RenderDeviceProxy::clear() {
    if (!m_threaded) {
        m_realDevice->clear();
        return;
    }
    CMD_BUF.push(Cmd_Clear);
}

void RenderDeviceProxy::bindPipelineState(const GraphicsPipelineState& state) {
    if (!m_threaded) {
        m_realDevice->bindPipelineState(state);
        return;
    }
    auto* pl = CMD_BUF.push<BindPipelineStatePayload>(Cmd_BindPipelineState);
    pl->state = state;
}

// ---------------------------------------------------------------------------
// GPU program
// ---------------------------------------------------------------------------

void RenderDeviceProxy::useGPUProgram(HwGPUProgram program) {
    if (!m_threaded) {
        m_realDevice->useGPUProgram(program);
        return;
    }
    auto* pl = CMD_BUF.push<UseGPUProgramPayload>(Cmd_UseGPUProgram);
    pl->program = program;
}

HwGPUProgram RenderDeviceProxy::createGPUProgram(const std::string& programFileName, const std::string& vertexShader, const std::string& fragmentShader) {
    HwGPUProgram handle = m_realDevice->createGPUProgramSync();
    if (!m_threaded) {
        m_realDevice->createGPUProgramRender(handle, programFileName, vertexShader, fragmentShader);
    } else {
        auto* pl = CMD_BUF.pushNT<CreateGPUProgramPayload>(Cmd_CreateGPUProgram);
        pl->program = handle;
        pl->programFileName = programFileName;
        pl->vertexShader = vertexShader;
        pl->fragmentShader = fragmentShader;
    }
    return handle;
}

void RenderDeviceProxy::deletGPUProgram(HwGPUProgram program) {
    if (!m_threaded) {
        m_realDevice->deletGPUProgram(program);
        return;
    }
    auto* pl = CMD_BUF.push<DeleteGPUProgramPayload>(Cmd_DeleteGPUProgram);
    pl->program = program;
}

// ---------------------------------------------------------------------------
// Texture2D
// ---------------------------------------------------------------------------

HwTexture2D RenderDeviceProxy::createTexture2D(ImageType imageType) {
    HwTexture2D handle = m_realDevice->createTexture2DSync();
    if (!m_threaded) {
        m_realDevice->createTexture2DRender(handle, imageType);
        return handle;
    }
    auto* pl = CMD_BUF.push<CreateTexture2DPayload>(Cmd_CreateTexture2D);
    pl->texture = handle;
    pl->imageType = imageType;
    return handle;
}

void RenderDeviceProxy::deleteTexture2D(HwTexture2D texture) {
    if (!m_threaded) {
        m_realDevice->deleteTexture2D(texture);
        return;
    }
    auto* pl = CMD_BUF.push<DeleteTexture2DPayload>(Cmd_DeleteTexture2D);
    pl->texture = texture;
}

void RenderDeviceProxy::useTexture2D(HwTexture2D texture, uint32_t index) {
    if (!m_threaded) {
        m_realDevice->useTexture2D(texture, index);
        return;
    }
    auto* pl = CMD_BUF.push<UseTexture2DPayload>(Cmd_UseTexture2D);
    pl->texture = texture;
    pl->index = index;
}

bool RenderDeviceProxy::isTextureFormatSupported(PixelDataFormat textureFormat) {
    // 缓存仅在主线程读写（loader 解码在主线程），与命令编码线程一致。
    // 启动期 warmupTextureFormatCache() 已把解码器会用到的格式全部填好，
    // 运行期此处只读缓存，不再为查询提交命令（避免帧中截断当前帧）。
    const auto key = static_cast<int32_t>(textureFormat);
    if (const auto it = m_formatSupportCache.find(key); it != m_formatSupportCache.end()) {
        return it->second;
    }
    if (!m_threaded) {
        const bool supported = m_realDevice->isTextureFormatSupported(textureFormat);
        m_formatSupportCache.emplace(key, supported);
        return supported;
    }
    // 多线程下主线程无上下文、不能直接 glGetIntegerv：缓存未命中时保留
    // 旧懒查询路径兼容非常规格式，但会截断当前帧，因此启动期必须预热。
    // 此前恒返回 true，与单线程真实查询结果可能不同（不变量 14）。
    LOG_W("RenderDeviceProxy::isTextureFormatSupported: cache miss for format {}, "
          "falling back to synchronous query; call warmupTextureFormatCache() at startup",
          key);
    const size_t droppedBefore = CMD_BUF.droppedCommands();
    auto* pl = CMD_BUF.pushNT<QueryTextureFormatSupportPayload>(Cmd_QueryTextureFormatSupport);
    pl->format = key;
    if (CMD_BUF.droppedCommands() != droppedBefore) {
        LOG_E("RenderDeviceProxy::isTextureFormatSupported dropped: command buffer overflow");
        return false;
    }
    auto result = pl->result.get_future();
    submitCurrentBufferAndAdvance();
    const bool supported = result.get();
    m_formatSupportCache.emplace(key, supported);
    LOG_I("texture format {} supported={} (queried on render thread)", key, supported ? 1 : 0);
    return supported;
}

void RenderDeviceProxy::warmupTextureFormatCache() {
    if (m_formatSupportCacheWarmed) {
        return;
    }
    if (!m_threaded) {
        for (const PixelDataFormat format : kPrewarmFormats) {
            m_formatSupportCache[static_cast<int32_t>(format)] =
                m_realDevice->isTextureFormatSupported(format);
        }
        m_ssboOffsetAlignment = m_realDevice->querySSBOOffsetAlignment();
        m_formatSupportCacheWarmed = true;
        return;
    }
    const size_t droppedBefore = CMD_BUF.droppedCommands();
    auto* pl = CMD_BUF.pushNT<QueryAllTextureFormatsPayload>(Cmd_QueryAllTextureFormats);
    if (CMD_BUF.droppedCommands() != droppedBefore) {
        LOG_E("RenderDeviceProxy::warmupTextureFormatCache dropped: command buffer overflow");
        return;
    }
    auto result = pl->result.get_future();
    submitCurrentBufferAndAdvance();
    const std::vector<uint8_t> support = result.get();
    if (support.size() != static_cast<size_t>(kPrewarmFormatCount)) {
        LOG_E("RenderDeviceProxy::warmupTextureFormatCache: unexpected result size {} (expected {})",
              support.size(), kPrewarmFormatCount);
        return;
    }
    m_ssboOffsetAlignment = m_realDevice->ssboOffsetAlignment();
    for (int32_t i = 0; i < kPrewarmFormatCount; ++i) {
        m_formatSupportCache[static_cast<int32_t>(kPrewarmFormats[i])] = support[static_cast<size_t>(i)] != 0;
    }
    m_formatSupportCacheWarmed = true;
    LOG_I("texture format support cache warmed: {} formats", kPrewarmFormatCount);
}

void RenderDeviceProxy::updateTexture2D(HwTexture2D texture, const TextureData& data) {
    if (!m_threaded) {
        m_realDevice->updateTexture2D(texture, data);
        if (data.imageType == ImageType::OES && data.gpuUseCompleteCallback)
            m_currentFrameOESRecycle.callbacks.push_back(data.gpuUseCompleteCallback);
        return;
    }
    auto* pl = CMD_BUF.pushNT<UpdateTexture2DPayload>(Cmd_UpdateTexture2D);
    pl->texture = texture;
    pl->data = data;
    if (data.imageType != ImageType::OES && data.pixels && data.bytes > 0 && !data.cpuPixelOwner) {
        auto buf = m_pixelDataRecyclePool->acquire();
        buf->assign(static_cast<const uint8_t*>(data.pixels), static_cast<const uint8_t*>(data.pixels) + data.bytes);
        pl->data.pixels = buf->data();
        pl->pixelStorage = std::move(buf);
    }
}

void RenderDeviceProxy::updateSubTexture2D(HwTexture2D texture, const TextureData& data, int32_t x, int32_t y, int32_t width, int32_t height, const unsigned char* sourceData) {
    if (!m_threaded) {
        m_realDevice->updateSubTexture2D(texture, data, x, y, width, height, sourceData);
        return;
    }
    auto* pl = CMD_BUF.pushNT<UpdateSubTexture2DPayload>(Cmd_UpdateSubTexture2D);
    pl->texture = texture;
    pl->data = data;
    pl->x = x;
    pl->y = y;
    pl->width = width;
    pl->height = height;
    const size_t byteSize = static_cast<size_t>(PixelFormat::textureSizeInBytes(data.format, PixelDataType::UBYTE, width, height));
    if (sourceData && byteSize > 0) {
        auto buf = m_pixelDataRecyclePool->acquire();
        buf->assign(sourceData, sourceData + byteSize);
        pl->pixelStorage = std::move(buf);
    }
}

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------

void RenderDeviceProxy::setClearColor(float r, float g, float b, float alpha) {
    if (!m_threaded) {
        m_realDevice->setClearColor(r, g, b, alpha);
        return;
    }
    auto* pl = CMD_BUF.push<SetClearColorPayload>(Cmd_SetClearColor);
    pl->color = Vector4(r, g, b, alpha);
}

void RenderDeviceProxy::setViewPort(int32_t x, int32_t y, int32_t width, int32_t height) {
    if (!m_threaded) {
        m_realDevice->setViewPort(x, y, width, height);
        return;
    }
    auto* pl = CMD_BUF.push<SetViewPortPayload>(Cmd_SetViewPort);
    pl->v = Vector4(float(x), float(y), float(width), float(height));
}

void RenderDeviceProxy::setScissorRect(bool enabled, int32_t x, int32_t y, int32_t width, int32_t height) {
    if (!m_threaded) {
        m_realDevice->setScissorRect(enabled, x, y, width, height);
        return;
    }
    auto* pl = CMD_BUF.push<SetScissorRectPayload>(Cmd_SetScissorRect);
    pl->enabled = enabled ? 1 : 0;
    pl->x = x;
    pl->y = y;
    pl->width = width;
    pl->height = height;
}

void RenderDeviceProxy::dumpFrameBuffer(int32_t x, int32_t y, int32_t displayWidth, int32_t displayHeight, int32_t rectX, int32_t rectY, int32_t rectWidth, int32_t rectHeight,
                                        int32_t comp) {
    if (!m_threaded) {
        m_realDevice->dumpFrameBuffer(x, y, displayWidth, displayHeight, rectX, rectY, rectWidth, rectHeight, comp);
        return;
    }
    auto* pl = CMD_BUF.push<DumpFrameBufferPayload>(Cmd_DumpFrameBuffer);
    pl->x = x;
    pl->y = y;
    pl->displayWidth = displayWidth;
    pl->displayHeight = displayHeight;
    pl->rectX = rectX;
    pl->rectY = rectY;
    pl->rectWidth = rectWidth;
    pl->rectHeight = rectHeight;
    pl->comp = comp;
}

bool RenderDeviceProxy::checkSSBOSupport() {
    if (!m_threaded)
        return m_realDevice->checkSSBOSupport();

    // 命令因容量不足被丢弃时无人兑现 promise：不能等（会挂死），按不支持
    // 返回（调用方回退标准绘制路径，安全侧）
    const size_t droppedBefore = CMD_BUF.droppedCommands();
    auto* pl = CMD_BUF.pushNT<CheckSSBOSupportPayload>(Cmd_CheckSSBOSupport);
    if (CMD_BUF.droppedCommands() != droppedBefore) {
        LOG_E("RenderDeviceProxy::checkSSBOSupport dropped: command buffer overflow");
        return false;
    }
    auto result = pl->result.get_future();
    submitCurrentBufferAndAdvance();
    return result.get();
}

bool RenderDeviceProxy::syncRenderThread() {
    if (!m_threaded)
        return true;

    // 命令因容量不足被丢弃时无人兑现 promise：不能等（会挂死），按未同步返回
    const size_t droppedBefore = CMD_BUF.droppedCommands();
    auto* pl = CMD_BUF.pushNT<SyncRenderThreadPayload>(Cmd_SyncRenderThread);
    if (CMD_BUF.droppedCommands() != droppedBefore) {
        LOG_E("RenderDeviceProxy::syncRenderThread dropped: command buffer overflow");
        return false;
    }
    auto result = pl->result.get_future();
    submitCurrentBufferAndAdvance();
    result.get();
    return true;
}

uint32_t RenderDeviceProxy::auditLiveGpuResources(const char* context) const {
    // 单线程：设备即本线程对象；多线程：调用方保证已 syncRenderThread()、
    // 渲染线程空闲（关停协议阶段 4 的前置条件），直读注册表安全。
    return m_realDevice->auditLiveGpuResources(context);
}

// ---------------------------------------------------------------------------
// VBO
// ---------------------------------------------------------------------------

HwVBO RenderDeviceProxy::createVBO() {
    HwVBO handle = m_realDevice->createVBOSync();
    if (!m_threaded) {
        m_realDevice->createVBORender(handle);
        return handle;
    }
    auto* pl = CMD_BUF.push<CreateVBOPayload>(Cmd_CreateVBO);
    pl->vbo = handle;
    return handle;
}

void RenderDeviceProxy::updateVBO(HwGPUProgram program, HwVBO vbo, VBODataSharedPtr vboData) {
    if (!m_threaded) {
        if (!program.isValid() || !vbo.isValid() || !vboData) {
            LOG_E("RenderDeviceProxy::updateVBO received an invalid argument");
            return;
        }
        m_realDevice->updateVBO(program, vbo, vboData);
        m_currentFrameRecyclables.push_back(std::move(vboData));
        return;
    }
    auto* pl = CMD_BUF.pushNT<UpdateVBOPayload>(Cmd_UpdateVBO);
    pl->program = program;
    pl->vbo = vbo;
    pl->vboData = std::move(vboData);
}

void RenderDeviceProxy::deleteVBO(HwVBO vbo) {
    if (!m_threaded) {
        if (!vbo.isValid()) {
            LOG_E("RenderDeviceProxy::deleteVBO received an invalid VBO");
            return;
        }
        m_realDevice->deleteVBO(vbo);
        return;
    }
    auto* pl = CMD_BUF.push<DeleteVBOPayload>(Cmd_DeleteVBO);
    pl->vbo = vbo;
}

void RenderDeviceProxy::drawVBO(HwVBO vbo, int32_t instanceCount) {
    if (!m_threaded) {
        if (!vbo.isValid()) {
            LOG_E("RenderDeviceProxy::drawVBO received an invalid VBO");
            return;
        }
        m_realDevice->drawVBO(vbo, instanceCount);
        return;
    }
    auto* pl = CMD_BUF.push<DrawVBOPayload>(Cmd_DrawVBO);
    pl->vbo = vbo;
    pl->instanceCount = instanceCount;
}

void RenderDeviceProxy::drawInstancedUnitQuad(int32_t instanceCount) {
    if (!m_threaded) {
        m_realDevice->drawInstancedUnitQuad(instanceCount);
        return;
    }
    auto* pl = CMD_BUF.push<DrawInstancedUnitQuadPayload>(Cmd_DrawInstancedUnitQuad);
    pl->instanceCount = instanceCount;
}

// ---------------------------------------------------------------------------
// GPU program uniform params (name-based only; GPUProgramParam removed)
// ---------------------------------------------------------------------------

void RenderDeviceProxy::setGPUProgramParamAsInt(HwGPUProgram program, const std::string& uniformName, int32_t value) {
    if (!m_threaded) {
        m_realDevice->setGPUProgramParamAsInt(program, uniformName, value);
        return;
    }
    auto* pl = CMD_BUF.pushNT<SetGPUProgramParamIntPayload>(Cmd_SetGPUProgramAsInt);
    pl->program = program;
    pl->uniformName = uniformName;
    pl->value = value;
}

void RenderDeviceProxy::setGPUProgramParamAsFloat(HwGPUProgram program, const std::string& uniformName, float value) {
    if (!m_threaded) {
        m_realDevice->setGPUProgramParamAsFloat(program, uniformName, value);
        return;
    }
    auto* pl = CMD_BUF.pushNT<SetGPUProgramParamFloatPayload>(Cmd_SetGPUProgramAsFloat);
    pl->program = program;
    pl->uniformName = uniformName;
    pl->value = value;
}

void RenderDeviceProxy::setGPUProgramParamAsVec2(HwGPUProgram program, const std::string& uniformName, float x, float y) {
    if (!m_threaded) {
        m_realDevice->setGPUProgramParamAsVec2(program, uniformName, x, y);
        return;
    }
    auto* pl = CMD_BUF.pushNT<SetGPUProgramParamVec2Payload>(Cmd_SetGPUProgramAsVec2);
    pl->program = program;
    pl->uniformName = uniformName;
    pl->x = x;
    pl->y = y;
}

void RenderDeviceProxy::setGPUProgramParamAsVec3(HwGPUProgram program, const std::string& uniformName, float x, float y, float z) {
    if (!m_threaded) {
        m_realDevice->setGPUProgramParamAsVec3(program, uniformName, x, y, z);
        return;
    }
    auto* pl = CMD_BUF.pushNT<SetGPUProgramParamVec3Payload>(Cmd_SetGPUProgramAsVec3);
    pl->program = program;
    pl->uniformName = uniformName;
    pl->x = x;
    pl->y = y;
    pl->z = z;
}

void RenderDeviceProxy::setGPUProgramParamAsVec4(HwGPUProgram program, const std::string& uniformName, float x, float y, float z, float w) {
    if (!m_threaded) {
        m_realDevice->setGPUProgramParamAsVec4(program, uniformName, x, y, z, w);
        return;
    }
    auto* pl = CMD_BUF.pushNT<SetGPUProgramParamVec4Payload>(Cmd_SetGPUProgramAsVec4);
    pl->program = program;
    pl->uniformName = uniformName;
    pl->x = x;
    pl->y = y;
    pl->z = z;
    pl->w = w;
}

void RenderDeviceProxy::setGPUProgramParamAsMat4(HwGPUProgram program, const std::string& uniformName, const Matrix4& mat) {
    if (!m_threaded) {
        m_realDevice->setGPUProgramParamAsMat4(program, uniformName, mat);
        return;
    }
    auto* pl = CMD_BUF.pushNT<SetGPUProgramParamMat4Payload>(Cmd_SetGPUProgramAsMat4);
    pl->program = program;
    pl->uniformName = uniformName;
    pl->mat = mat;
}

void RenderDeviceProxy::setGPUProgramParamAsIntArray(HwGPUProgram program, const std::string& uniformName, const int32_t* values, int32_t size, int32_t step) {
    if (!m_threaded) {
        m_realDevice->setGPUProgramParamAsIntArray(program, uniformName, values, size, step);
        return;
    }
    auto* pl = CMD_BUF.pushNT<SetGPUProgramParamIntArrayPayload>(Cmd_SetGPUProgramAsIntArray);
    pl->program = program;
    pl->uniformName = uniformName;
    pl->size = size;
    pl->step = step;
    const int32_t n = (size > 0 && step > 0) ? size * step : 0;
    if (values && n > 0)
        pl->values.assign(values, values + n);
}

void RenderDeviceProxy::setGPUProgramParamAsFloatArray(HwGPUProgram program, const std::string& uniformName, const float* values, int32_t size, int32_t step) {
    if (!m_threaded) {
        m_realDevice->setGPUProgramParamAsFloatArray(program, uniformName, values, size, step);
        return;
    }
    auto* pl = CMD_BUF.pushNT<SetGPUProgramParamFloatArrayPayload>(Cmd_SetGPUProgramAsFloatArray);
    pl->program = program;
    pl->uniformName = uniformName;
    pl->size = size;
    pl->step = step;
    const int32_t n = (size > 0 && step > 0) ? size * step : 0;
    if (values && n > 0)
        pl->values.assign(values, values + n);
}

void RenderDeviceProxy::setGPUProgramParamAsMat4Array(HwGPUProgram program, const std::string& uniformName, const std::vector<Matrix4>& values) {
    if (!m_threaded) {
        m_realDevice->setGPUProgramParamAsMat4Array(program, uniformName, values);
        return;
    }
    auto* pl = CMD_BUF.pushNT<SetGPUProgramParamMat4ArrayPayload>(Cmd_SetGPUProgramAsMat4Array);
    pl->program = program;
    pl->uniformName = uniformName;
    pl->values = values;
}

// ---------------------------------------------------------------------------
// UBO
// ---------------------------------------------------------------------------

HwUBO RenderDeviceProxy::createUBO() {
    HwUBO handle = m_realDevice->createUBOSync();
    if (!m_threaded) {
        m_realDevice->createUBORender(handle);
        return handle;
    }
    auto* pl = CMD_BUF.push<CreateUBOPayload>(Cmd_CreateUBO);
    pl->ubo = handle;
    return handle;
}

void RenderDeviceProxy::updateUBO(HwUBO ubo, std::shared_ptr<UBOData> uboData) {
    if (!m_threaded) {
        m_realDevice->updateUBO(ubo, uboData);
        m_currentFrameUBORecyclables.push_back(std::move(uboData));
        return;
    }
    auto* pl = CMD_BUF.pushNT<UpdateUBOPayload>(Cmd_UpdateUBO);
    pl->ubo = ubo;
    pl->uboData = std::move(uboData);
}

void RenderDeviceProxy::bindUBO(HwGPUProgram program, HwUBO ubo, const std::string& blockName, uint32_t bindingPoint) {
    if (!m_threaded) {
        m_realDevice->bindUBO(program, ubo, blockName, bindingPoint);
        return;
    }
    auto* pl = CMD_BUF.pushNT<BindUBOPayload>(Cmd_BindUBO);
    pl->program = program;
    pl->ubo = ubo;
    pl->blockName = blockName;
    pl->bindingPoint = bindingPoint;
}

void RenderDeviceProxy::deleteUBO(HwUBO ubo) {
    if (!m_threaded) {
        m_realDevice->deleteUBO(ubo);
        return;
    }
    auto* pl = CMD_BUF.push<DeleteUBOPayload>(Cmd_DeleteUBO);
    pl->ubo = ubo;
}

// ---------------------------------------------------------------------------
// 实例 arena（SSBO）
// ---------------------------------------------------------------------------

void RenderDeviceProxy::updateSSBOArena(std::shared_ptr<SSBOData> ssboData) {
    if (!m_threaded) {
        m_realDevice->updateSSBOArena(ssboData);
        m_currentFrameSSBORecyclables.push_back(std::move(ssboData));
        return;
    }
    auto* pl = CMD_BUF.pushNT<UpdateSSBOArenaPayload>(Cmd_UpdateSSBOArena);
    pl->ssboData = std::move(ssboData);
}

void RenderDeviceProxy::bindSSBOArenaRange(uint32_t bindingPoint, uint32_t offset, uint32_t size) {
    if (!m_threaded) {
        m_realDevice->bindSSBOArenaRange(bindingPoint, offset, size);
        return;
    }
    auto* pl = CMD_BUF.push<BindSSBOArenaRangePayload>(Cmd_BindSSBOArenaRange);
    pl->bindingPoint = bindingPoint;
    pl->offset = offset;
    pl->size = size;
}

void RenderDeviceProxy::endSSBOArenaSubmission() {
    if (!m_threaded) {
        m_realDevice->endSSBOArenaSubmission();
        return;
    }
    CMD_BUF.push(Cmd_EndSSBOArenaSubmission);
}

void RenderDeviceProxy::releaseSSBOArena() {
    if (!m_threaded) {
        m_realDevice->releaseSSBOArena();
        return;
    }
    CMD_BUF.push(Cmd_ReleaseSSBOArena);
}

uint32_t RenderDeviceProxy::getSSBOOffsetAlignment() const {
    return m_ssboOffsetAlignment != 0 ? m_ssboOffsetAlignment : 256u;
}

// ---------------------------------------------------------------------------
// Fence (passthrough – always executed on render thread for multithreaded)
// ---------------------------------------------------------------------------

void* RenderDeviceProxy::insertFence() {
    // Fences are only meaningful on the GL thread; proxy always delegates.
    return m_realDevice->insertFence();
}

bool RenderDeviceProxy::waitFence(void* fence, uint64_t timeoutNs) {
    return m_realDevice->waitFence(fence, timeoutNs);
}

void RenderDeviceProxy::deleteFence(void* fence) {
    m_realDevice->deleteFence(fence);
}

// ---------------------------------------------------------------------------
// FBO (RenderTarget)
// ---------------------------------------------------------------------------

HwRenderTarget RenderDeviceProxy::createRenderTarget(int32_t w, int32_t h, HwTexture2D colorTexture) {
    const HwRenderTarget rtHandle = m_realDevice->createRenderTargetSync();

    if (!m_threaded) {
        m_realDevice->createRenderTargetRender(rtHandle, w, h, colorTexture);
        return rtHandle;
    }

    auto* pl = CMD_BUF.push<CreateRenderTargetPayload>(Cmd_CreateRenderTarget);
    pl->rt = rtHandle;
    pl->colorTexture = colorTexture;
    pl->w = w;
    pl->h = h;
    return rtHandle;
}

void RenderDeviceProxy::deleteRenderTarget(HwRenderTarget rt) {
    if (!m_threaded) {
        m_realDevice->deleteRenderTarget(rt);
        return;
    }
    auto* pl = CMD_BUF.push<DeleteRenderTargetPayload>(Cmd_DeleteRenderTarget);
    pl->rt = rt;
}

void RenderDeviceProxy::bindRenderTarget(HwRenderTarget rt) {
    if (!m_threaded) {
        m_realDevice->bindRenderTarget(rt);
        return;
    }
    auto* pl = CMD_BUF.push<BindRenderTargetPayload>(Cmd_BindRenderTarget);
    pl->rt = rt;
}

void RenderDeviceProxy::unbindRenderTarget() {
    if (!m_threaded) {
        m_realDevice->unbindRenderTarget();
        return;
    }
    CMD_BUF.push(Cmd_UnbindRenderTarget);
}

// ---------------------------------------------------------------------------
// Depth / rasteriser state
// ---------------------------------------------------------------------------

void RenderDeviceProxy::clearDepth() {
    if (!m_threaded) {
        m_realDevice->clearDepth();
        return;
    }
    CMD_BUF.push(Cmd_ClearDepth);
}

// ---------------------------------------------------------------------------
// Frame control
// ---------------------------------------------------------------------------

void RenderDeviceProxy::submitCurrentBufferAndAdvance() {
    assertEncodingThread();
    m_frameReadySem.signal();
    m_freeSlotsSem.waitForSignal();

    const uint32_t nextIdx = (m_writeIdx + 1) % kRingSize;
    m_commandBuffers[nextIdx].clear();
    m_writeIdx = nextIdx;
}

void RenderDeviceProxy::assertEncodingThread() const {
#ifndef NDEBUG
    assert(m_encodeThreadId == std::this_thread::get_id() &&
           "RenderDeviceProxy command encoding must stay on the creating main thread");
#endif
}

CommandBuffer& RenderDeviceProxy::commandBufferForEncoding() {
    assertEncodingThread();
    return m_commandBuffers[m_writeIdx];
}

void RenderDeviceProxy::checkCommandBufferWatermark() {
    const size_t capacity = CMD_BUF.capacity();
    if (capacity == 0) {
        return;
    }
    const size_t peak = CMD_BUF.highWaterMark();
    const size_t percent = peak * 100 / capacity;
    if (percent >= 90 && (m_highWaterWarnMask & 0x2) == 0) {
        m_highWaterWarnMask |= 0x3;  // 90% 已覆盖 75% 阈值
        LOG_W("CommandBuffer high-water reached {}% ({}/{} bytes, capacity x{} slots); "
              "consider increasing RenderDeviceOptions::commandBufferCapacity or trimming commands",
              percent, peak, capacity, kRingSize);
    } else if (percent >= 75 && (m_highWaterWarnMask & 0x1) == 0) {
        m_highWaterWarnMask |= 0x1;
        LOG_W("CommandBuffer high-water reached {}% ({}/{} bytes, capacity x{} slots)",
              percent, peak, capacity, kRingSize);
    }
}

void RenderDeviceProxy::enqueuePendingFrame(void* fence,
                                            std::vector<VBODataSharedPtr>& vbo,
                                            std::vector<std::shared_ptr<UBOData>>& ubo,
                                            std::vector<std::shared_ptr<SSBOData>>& ssbo,
                                            PendingFrame::OESFrameRecycle& oes) {
    PendingFrame frame;
    if (!m_freePendingFrames.empty()) {
        frame = std::move(m_freePendingFrames.back());
        m_freePendingFrames.pop_back();
    }
    frame.fence = fence;
    // swap 而不是 move：成员 vector 拿到复用帧的容量并保持为空，下一帧
    // 继续 push 时不再重新分配；PendingFrame 拿到本帧元素及其容量。
    frame.vboRecyclables.swap(vbo);
    frame.uboRecyclables.swap(ubo);
    frame.ssboRecyclables.swap(ssbo);
    frame.oesFrameRecycle.callbacks.swap(oes.callbacks);
    m_pendingFrames.push_back(std::move(frame));
}

void RenderDeviceProxy::recyclePendingFrame(PendingFrame&& frame) {
    frame.fence = nullptr;
    frame.vboRecyclables.clear();
    frame.uboRecyclables.clear();
    frame.ssboRecyclables.clear();
    frame.oesFrameRecycle.callbacks.clear();
    m_freePendingFrames.push_back(std::move(frame));
}

void RenderDeviceProxy::endFrame() {
    if (!m_threaded) {
        // 帧末自检：RT 绑定栈应为空（bind/unbind 成对），未配对则回卷默认帧缓冲
        m_realDevice->rollbackUnbalancedRenderTarget();
        enqueuePendingFrame(m_realDevice->insertFence(), m_currentFrameRecyclables,
                            m_currentFrameUBORecyclables, m_currentFrameSSBORecyclables,
                            m_currentFrameOESRecycle);
        tryRecycle();
        return;
    }

    // 容量不足时 Release 降级路径已丢弃超量命令（Debug 下 assert 已拦截）。
    // 帧以部分命令提交：缺失的多为尾部 draw/上传，不产生越界或悬垂访问。
    checkCommandBufferWatermark();
    if (CMD_BUF.overflowed()) {
        ++m_overflowFrames;
        // 首帧立即报，之后每 120 个连续溢出帧汇总一次，避免现场逐帧刷屏。
        if (m_overflowFrames == 1 || (m_overflowFrames % 120u) == 0) {
            LOG_E("CommandBuffer overflow: {} command(s) dropped this frame "
                  "(slot capacity {} bytes, consecutive overflow frames {}); "
                  "frame submitted partially - increase EngineOptions.deviceOptions.commandBufferCapacity",
                  CMD_BUF.droppedCommands(), CMD_BUF.capacity(), m_overflowFrames);
        }
    } else {
        m_overflowFrames = 0;
    }

    // Write the end-of-frame sentinel.
    CMD_BUF.push(Cmd_EndFrame);
    submitCurrentBufferAndAdvance();
}

void RenderDeviceProxy::tryRecycle() {
    while (!m_pendingFrames.empty()) {
        PendingFrame& frame = m_pendingFrames.front();
        if (m_realDevice->waitFence(frame.fence, 0)) {
            PendingFrame finished = std::move(frame);
            m_pendingFrames.pop_front();
            if (m_vboRecyclePool && !finished.vboRecyclables.empty())
                m_vboRecyclePool->release(std::move(finished.vboRecyclables));
            if (m_uboRecyclePool && !finished.uboRecyclables.empty())
                m_uboRecyclePool->release(std::move(finished.uboRecyclables));
            if (m_ssboRecyclePool && !finished.ssboRecyclables.empty())
                m_ssboRecyclePool->release(std::move(finished.ssboRecyclables));
            for (auto& callback : finished.oesFrameRecycle.callbacks) {
                if (callback)
                    callback();
            }
            m_realDevice->deleteFence(finished.fence);
            recyclePendingFrame(std::move(finished));
        } else {
            break;
        }
    }
}

void RenderDeviceProxy::tryRecycleAll() {
    while (!m_pendingFrames.empty()) {
        PendingFrame finished = std::move(m_pendingFrames.front());
        m_pendingFrames.pop_front();
        if (finished.fence)
            m_realDevice->waitFence(finished.fence, UINT64_MAX);

        if (m_vboRecyclePool && !finished.vboRecyclables.empty())
            m_vboRecyclePool->release(std::move(finished.vboRecyclables));
        if (m_uboRecyclePool && !finished.uboRecyclables.empty())
            m_uboRecyclePool->release(std::move(finished.uboRecyclables));
        if (m_ssboRecyclePool && !finished.ssboRecyclables.empty())
            m_ssboRecyclePool->release(std::move(finished.ssboRecyclables));
        for (auto& callback : finished.oesFrameRecycle.callbacks) {
            if (callback)
                callback();
        }
        if (finished.fence)
            m_realDevice->deleteFence(finished.fence);
        recyclePendingFrame(std::move(finished));
    }
}

void RenderDeviceProxy::releaseUnsubmittedOESCallbacks() {
    for (auto& callback : m_currentFrameOESRecycle.callbacks) {
        if (callback)
            callback();
    }
    m_currentFrameOESRecycle.callbacks.clear();

    CommandBuffer& buf = CMD_BUF;
    uint8_t* ptr = buf.mutable_data();
    const uint8_t* end = ptr + buf.size();

    while (ptr < end) {
        auto* header = reinterpret_cast<CommandBuffer::CmdHeader*>(ptr);
        void* payload = ptr + CommandBuffer::payloadOffset();
        if (header->type == Cmd_EndFrame)
            break;

        if (header->type == Cmd_UpdateTexture2D) {
            auto* update = static_cast<UpdateTexture2DPayload*>(payload);
            if (update->data.imageType == ImageType::OES && update->data.gpuUseCompleteCallback) {
                auto callback = std::move(update->data.gpuUseCompleteCallback);
                callback();
            }
        }

        ptr += CommandBuffer::strideOf(header->payloadSize);
    }
}

// ---------------------------------------------------------------------------
// Render thread entry point
// ---------------------------------------------------------------------------

void RenderDeviceProxy::runCommand() {
    SetCurrentThreadName("morrow-render");
    LOG_I("start multithreaded render (ring-buffer, kRingSize={})", kRingSize);

    uint32_t readIdx = 0;
    while (!isQuit()) {
        // Wait until the main thread has submitted a frame.
        m_frameReadySem.waitForSignal();
        if (isQuit())
            break;

        executeFrame(m_commandBuffers[readIdx]);

        // 帧末自检：RT 绑定栈应为空（bind/unbind 成对），未配对则回卷默认帧缓冲
        m_realDevice->rollbackUnbalancedRenderTarget();

        // 像素缓冲立即归还：glTexImage2D/glTexSubImage2D 均为同步调用，
        // 驱动已完成数据拷贝，无需等待 GPU Fence，比 VBO 回收更快。
        if (m_pixelDataRecyclePool && !m_framePixelRecyclables.empty())
            m_pixelDataRecyclePool->release(std::move(m_framePixelRecyclables));
        m_framePixelRecyclables.clear();

        // Insert fence and book-keep recyclables collected during executeFrame.
        enqueuePendingFrame(m_realDevice->insertFence(), m_frameRecyclables,
                            m_frameUBORecyclables, m_frameSSBORecyclables,
                            m_frameOESRecycle);
        tryRecycle();

        // Advance read cursor and release a ring slot to the main thread.
        readIdx = (readIdx + 1) % kRingSize;
        m_freeSlotsSem.signal();
    }

    // 退出前（上下文仍 current 于本线程）：先排空待回收帧（fence 等待与
    // 删除都是 GL 调用，无上下文时依赖驱动容忍——R1），再解除当前上下文
    //（此后 EGLWindow::terminate 的 eglDestroySurface 在无 current surface
    // 的状态下执行——R2）。~RenderDeviceProxy 的 tryRecycleAll 此后在空
    // 队列上运行，不再有无上下文的 GL 调用
    tryRecycleAll();
    m_realDevice->makeCurrent(nullptr);
}

void RenderDeviceProxy::signalThreadToExit() {
    // Wake render thread so it can observe isQuit().
    m_frameReadySem.signal();
    // Unblock main thread if it is waiting for a free ring slot.
    m_freeSlotsSem.signal();
}

// ---------------------------------------------------------------------------
// Command execution (render-thread only)
// ---------------------------------------------------------------------------

void RenderDeviceProxy::executeFrame(CommandBuffer& buf) {
    m_frameRecyclables.clear();
    m_frameUBORecyclables.clear();
    m_frameSSBORecyclables.clear();
    m_framePixelRecyclables.clear();
    m_frameOESRecycle.callbacks.clear();

    uint8_t* ptr = buf.mutable_data();
    const uint8_t* end = ptr + buf.size();

    while (ptr < end) {
        auto* h = reinterpret_cast<CommandBuffer::CmdHeader*>(ptr);
        void* p = ptr + CommandBuffer::payloadOffset();

        if (h->type == Cmd_EndFrame)
            break;

        switch (h->type) {
            case Cmd_MakeCurrent: {
                auto* pl = static_cast<InitContextPayload*>(p);
                m_realDevice->makeCurrent(pl->window);
                break;
            }
            case Cmd_Present: {
                auto* pl = static_cast<InitContextPayload*>(p);
                m_realDevice->present(pl->window);
                break;
            }
            case Cmd_Clear:
                m_realDevice->clear();
                break;
            case Cmd_BindPipelineState: {
                auto* pl = static_cast<BindPipelineStatePayload*>(p);
                m_realDevice->bindPipelineState(pl->state);
                break;
            }
            case Cmd_UseGPUProgram: {
                auto* pl = static_cast<UseGPUProgramPayload*>(p);
                if (pl->program.isValid())
                    m_realDevice->useGPUProgram(pl->program);
                break;
            }
            case Cmd_CreateGPUProgram: {
                auto* pl = static_cast<CreateGPUProgramPayload*>(p);
                if (pl->program.isValid())
                    m_realDevice->createGPUProgramRender(pl->program, pl->programFileName, pl->vertexShader, pl->fragmentShader);
                break;
            }
            case Cmd_DeleteGPUProgram: {
                auto* pl = static_cast<DeleteGPUProgramPayload*>(p);
                if (pl->program.isValid())
                    m_realDevice->deletGPUProgram(pl->program);
                break;
            }
            case Cmd_CreateTexture2D: {
                auto* pl = static_cast<CreateTexture2DPayload*>(p);
                if (pl->texture.isValid())
                    m_realDevice->createTexture2DRender(pl->texture, pl->imageType);
                break;
            }
            case Cmd_DeleteTexture2D: {
                auto* pl = static_cast<DeleteTexture2DPayload*>(p);
                if (pl->texture.isValid())
                    m_realDevice->deleteTexture2D(pl->texture);
                break;
            }
            case Cmd_UseTexture2D: {
                auto* pl = static_cast<UseTexture2DPayload*>(p);
                if (pl->texture.isValid())
                    m_realDevice->useTexture2D(pl->texture, pl->index);
                break;
            }
            case Cmd_UpdateTexture2D: {
                auto* pl = static_cast<UpdateTexture2DPayload*>(p);
                if (pl->texture.isValid()) {
                    m_realDevice->updateTexture2D(pl->texture, pl->data);
                    if (pl->data.imageType == ImageType::OES && pl->data.gpuUseCompleteCallback)
                        m_frameOESRecycle.callbacks.push_back(std::move(pl->data.gpuUseCompleteCallback));
                    if (pl->pixelStorage)
                        m_framePixelRecyclables.push_back(std::move(pl->pixelStorage));
                }
                break;
            }
            case Cmd_UpdateSubTexture2D: {
                auto* pl = static_cast<UpdateSubTexture2DPayload*>(p);
                if (pl->texture.isValid() && pl->pixelStorage) {
                    m_realDevice->updateSubTexture2D(pl->texture, pl->data, pl->x, pl->y, pl->width, pl->height, pl->pixelStorage->data());
                    m_framePixelRecyclables.push_back(std::move(pl->pixelStorage));
                }
                break;
            }
            case Cmd_SetClearColor: {
                auto* pl = static_cast<SetClearColorPayload*>(p);
                m_realDevice->setClearColor(pl->color.x, pl->color.y, pl->color.z, pl->color.w);
                break;
            }
            case Cmd_SetViewPort: {
                auto* pl = static_cast<SetViewPortPayload*>(p);
                m_realDevice->setViewPort(static_cast<int32_t>(pl->v.x), static_cast<int32_t>(pl->v.y), static_cast<int32_t>(pl->v.z), static_cast<int32_t>(pl->v.w));
                break;
            }
            case Cmd_DumpFrameBuffer: {
                auto* pl = static_cast<DumpFrameBufferPayload*>(p);
                m_realDevice->dumpFrameBuffer(pl->x, pl->y, pl->displayWidth, pl->displayHeight, pl->rectX, pl->rectY, pl->rectWidth, pl->rectHeight, pl->comp);
                break;
            }
            case Cmd_CreateVBO: {
                auto* pl = static_cast<CreateVBOPayload*>(p);
                if (pl->vbo.isValid())
                    m_realDevice->createVBORender(pl->vbo);
                break;
            }
            case Cmd_UpdateVBO: {
                auto* pl = static_cast<UpdateVBOPayload*>(p);
                if (pl->program.isValid() && pl->vbo.isValid() && pl->vboData) {
                    m_realDevice->updateVBO(pl->program, pl->vbo, pl->vboData);
                    m_frameRecyclables.push_back(pl->vboData);
                }
                break;
            }
            case Cmd_DeleteVBO: {
                auto* pl = static_cast<DeleteVBOPayload*>(p);
                if (pl->vbo.isValid())
                    m_realDevice->deleteVBO(pl->vbo);
                break;
            }
            case Cmd_DeleteUBO: {
                auto* pl = static_cast<DeleteUBOPayload*>(p);
                if (pl->ubo.isValid())
                    m_realDevice->deleteUBO(pl->ubo);
                break;
            }
            case Cmd_DrawVBO: {
                auto* pl = static_cast<DrawVBOPayload*>(p);
                if (pl->vbo.isValid())
                    m_realDevice->drawVBO(pl->vbo, pl->instanceCount);
                break;
            }
            case Cmd_DrawInstancedUnitQuad: {
                auto* pl = static_cast<DrawInstancedUnitQuadPayload*>(p);
                m_realDevice->drawInstancedUnitQuad(pl->instanceCount);
                break;
            }
            case Cmd_SetGPUProgramAsInt: {
                auto* pl = static_cast<SetGPUProgramParamIntPayload*>(p);
                if (pl->program.isValid())
                    m_realDevice->setGPUProgramParamAsInt(pl->program, pl->uniformName, pl->value);
                break;
            }
            case Cmd_SetGPUProgramAsFloat: {
                auto* pl = static_cast<SetGPUProgramParamFloatPayload*>(p);
                if (pl->program.isValid())
                    m_realDevice->setGPUProgramParamAsFloat(pl->program, pl->uniformName, pl->value);
                break;
            }
            case Cmd_SetGPUProgramAsVec2: {
                auto* pl = static_cast<SetGPUProgramParamVec2Payload*>(p);
                if (pl->program.isValid())
                    m_realDevice->setGPUProgramParamAsVec2(pl->program, pl->uniformName, pl->x, pl->y);
                break;
            }
            case Cmd_SetGPUProgramAsVec3: {
                auto* pl = static_cast<SetGPUProgramParamVec3Payload*>(p);
                if (pl->program.isValid())
                    m_realDevice->setGPUProgramParamAsVec3(pl->program, pl->uniformName, pl->x, pl->y, pl->z);
                break;
            }
            case Cmd_SetGPUProgramAsVec4: {
                auto* pl = static_cast<SetGPUProgramParamVec4Payload*>(p);
                if (pl->program.isValid())
                    m_realDevice->setGPUProgramParamAsVec4(pl->program, pl->uniformName, pl->x, pl->y, pl->z, pl->w);
                break;
            }
            case Cmd_SetGPUProgramAsMat4: {
                auto* pl = static_cast<SetGPUProgramParamMat4Payload*>(p);
                if (pl->program.isValid())
                    m_realDevice->setGPUProgramParamAsMat4(pl->program, pl->uniformName, pl->mat);
                break;
            }
            case Cmd_SetGPUProgramAsIntArray: {
                auto* pl = static_cast<SetGPUProgramParamIntArrayPayload*>(p);
                if (pl->program.isValid() && pl->size > 0 && !pl->values.empty())
                    m_realDevice->setGPUProgramParamAsIntArray(pl->program, pl->uniformName, pl->values.data(), pl->size, pl->step);
                break;
            }
            case Cmd_SetGPUProgramAsFloatArray: {
                auto* pl = static_cast<SetGPUProgramParamFloatArrayPayload*>(p);
                if (pl->program.isValid() && pl->size > 0 && !pl->values.empty())
                    m_realDevice->setGPUProgramParamAsFloatArray(pl->program, pl->uniformName, pl->values.data(), pl->size, pl->step);
                break;
            }
            case Cmd_SetGPUProgramAsMat4Array: {
                auto* pl = static_cast<SetGPUProgramParamMat4ArrayPayload*>(p);
                if (pl->program.isValid() && !pl->values.empty())
                    m_realDevice->setGPUProgramParamAsMat4Array(pl->program, pl->uniformName, pl->values);
                break;
            }
            case Cmd_CreateUBO: {
                auto* pl = static_cast<CreateUBOPayload*>(p);
                if (pl->ubo.isValid())
                    m_realDevice->createUBORender(pl->ubo);
                break;
            }
            case Cmd_UpdateUBO: {
                auto* pl = static_cast<UpdateUBOPayload*>(p);
                if (pl->ubo.isValid() && pl->uboData) {
                    m_realDevice->updateUBO(pl->ubo, pl->uboData);
                    m_frameUBORecyclables.push_back(pl->uboData);
                }
                break;
            }
            case Cmd_BindUBO: {
                auto* pl = static_cast<BindUBOPayload*>(p);
                if (pl->program.isValid() && pl->ubo.isValid())
                    m_realDevice->bindUBO(pl->program, pl->ubo, pl->blockName, pl->bindingPoint);
                break;
            }
            case Cmd_UpdateSSBOArena: {
                auto* pl = static_cast<UpdateSSBOArenaPayload*>(p);
                if (pl->ssboData) {
                    m_realDevice->updateSSBOArena(pl->ssboData);
                    m_frameSSBORecyclables.push_back(pl->ssboData);
                }
                break;
            }
            case Cmd_BindSSBOArenaRange: {
                auto* pl = static_cast<BindSSBOArenaRangePayload*>(p);
                m_realDevice->bindSSBOArenaRange(pl->bindingPoint, pl->offset, pl->size);
                break;
            }
            case Cmd_EndSSBOArenaSubmission: {
                m_realDevice->endSSBOArenaSubmission();
                break;
            }
            case Cmd_ReleaseSSBOArena: {
                m_realDevice->releaseSSBOArena();
                break;
            }
            case Cmd_CheckSSBOSupport: {
                auto* pl = static_cast<CheckSSBOSupportPayload*>(p);
                pl->result.set_value(m_realDevice->checkSSBOSupport());
                break;
            }
            case Cmd_QueryTextureFormatSupport: {
                auto* pl = static_cast<QueryTextureFormatSupportPayload*>(p);
                pl->result.set_value(m_realDevice->isTextureFormatSupported(static_cast<PixelDataFormat>(pl->format)));
                break;
            }
            case Cmd_QueryAllTextureFormats: {
                auto* pl = static_cast<QueryAllTextureFormatsPayload*>(p);
                std::vector<uint8_t> support(static_cast<size_t>(kPrewarmFormatCount), 0);
                for (int32_t i = 0; i < kPrewarmFormatCount; ++i) {
                    support[static_cast<size_t>(i)] =
                        m_realDevice->isTextureFormatSupported(kPrewarmFormats[i]) ? 1u : 0u;
                }
                m_realDevice->querySSBOOffsetAlignment();
                pl->result.set_value(std::move(support));
                break;
            }
            case Cmd_SyncRenderThread: {
                auto* pl = static_cast<SyncRenderThreadPayload*>(p);
                pl->result.set_value();
                break;
            }
            case Cmd_SetScissorRect: {
                auto* pl = static_cast<SetScissorRectPayload*>(p);
                m_realDevice->setScissorRect(
                    pl->enabled != 0, pl->x, pl->y, pl->width, pl->height);
                break;
            }
            case Cmd_DebugDriver:
                m_realDevice->debugDriver();
                break;
            case Cmd_CreateRenderTarget: {
                auto* pl = static_cast<CreateRenderTargetPayload*>(p);
                if (pl->rt.isValid() && pl->colorTexture.isValid()) {
                    m_realDevice->createRenderTargetRender(pl->rt, pl->w, pl->h, pl->colorTexture);
                }
                break;
            }
            case Cmd_DeleteRenderTarget: {
                auto* pl = static_cast<DeleteRenderTargetPayload*>(p);
                if (pl->rt.isValid())
                    m_realDevice->deleteRenderTarget(pl->rt);
                break;
            }
            case Cmd_BindRenderTarget: {
                auto* pl = static_cast<BindRenderTargetPayload*>(p);
                if (pl->rt.isValid())
                    m_realDevice->bindRenderTarget(pl->rt);
                break;
            }
            case Cmd_UnbindRenderTarget:
                m_realDevice->unbindRenderTarget();
                break;
            case Cmd_ClearDepth:
                m_realDevice->clearDepth();
                break;
            default:
                break;
        }

        ptr += CommandBuffer::strideOf(h->payloadSize);
    }
}

#undef CMD_BUF
}  // namespace morrow
