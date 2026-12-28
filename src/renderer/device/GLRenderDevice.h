//
// Created by lance on 2023/12/8.
//

#ifndef MORROW_RENDERER_ESDEVICEIMP_H_
#define MORROW_RENDERER_ESDEVICEIMP_H_

#ifdef OPENGL_GLFW
#include "platform/wgl/OpenglHeader.h"
#else
#include "platform/egl/EGLHeader.h"
#include "platform/egl/GLESHeader.h"
#endif

#include "Platform.h"
#include "RenderDevice.h"
#include "morrow/RenderDeviceOptions.h"
#include "ResourceRegistry.h"
#include "ShaderBinaryCache.h"

#include <utility>
#include <vector>

namespace morrow {
class GLRenderDevice;
class GlSSBO;
// ---------------------------------------------------------------------------
// GLRenderDevice – OpenGL/GLES 渲染后端的唯一公共类。
// 持有 ResourceRegistry，负责 Handle ↔ GL 对象的映射。
// ---------------------------------------------------------------------------

using GLRenderDevicePtr = std::shared_ptr<GLRenderDevice>;

class GLRenderDevice {
public:
    explicit GLRenderDevice(PlatformSharedPtr platform, const RenderDeviceOptions& options = {});

    ~GLRenderDevice();

    void makeCurrent(void* window);

    void present(void* window);

    void debugDriver();

    void clear();

    void setClearColor(float r, float g, float b, float alpha);

    void setViewPort(int32_t x, int32_t y, int32_t width, int32_t height);

    void setScissorRect(bool enabled, int32_t x, int32_t y, int32_t width, int32_t height);

    void dumpFrameBuffer(int32_t x, int32_t y, int32_t displayWidth, int32_t displayHeight, int32_t rectX, int32_t rectY, int32_t rectWidth, int32_t rectHeight, int32_t comp);

    bool checkSSBOSupport();

    void bindPipelineState(const GraphicsPipelineState& state);

    //------------------------------------------------------VBO------------------------------------------------------
    HwVBO createVBOSync();

    void createVBORender(HwVBO handle);

    void updateVBO(HwGPUProgram program, HwVBO vbo, VBODataSharedPtr vboData);

    void deleteVBO(HwVBO vbo);

    void drawVBO(HwVBO vbo, int32_t instanceCount);

    /// 共享单位四边形 + glDrawElementsInstanced（顶点属性固定位置 0/2/3）
    void drawInstancedUnitQuad(int32_t instanceCount);

    //------------------------------------------------------Texture2D------------------------------------------------------
    HwTexture2D createTexture2DSync();

    void createTexture2DRender(HwTexture2D handle, ImageType imageType);

    void deleteTexture2D(HwTexture2D texture);

    void useTexture2D(HwTexture2D texture, uint32_t index);

    bool isTextureFormatSupported(PixelDataFormat textureFormat);

    void updateTexture2D(HwTexture2D texture, const TextureData& data);

    void updateSubTexture2D(HwTexture2D texture, const TextureData& data, int32_t x, int32_t y, int32_t width, int32_t height, const unsigned char* sourceData);

    //------------------------------------------------------GPUProgram------------------------------------------------------
    void useGPUProgram(HwGPUProgram program);

    HwGPUProgram createGPUProgramSync();

    void createGPUProgramRender(HwGPUProgram handle, const std::string& programFileName, const std::string& vertexShader, const std::string& fragmentShader);

    void deletGPUProgram(HwGPUProgram program);


    // All uniform setting via name (GPUProgramParam removed)
    void setGPUProgramParamAsInt(HwGPUProgram program, const std::string& uniformName, int32_t value);

    void setGPUProgramParamAsFloat(HwGPUProgram program, const std::string& uniformName, float value);

    void setGPUProgramParamAsVec2(HwGPUProgram program, const std::string& uniformName, float x, float y);

    void setGPUProgramParamAsVec3(HwGPUProgram program, const std::string& uniformName, float x, float y, float z);

    void setGPUProgramParamAsVec4(HwGPUProgram program, const std::string& uniformName, float x, float y, float z, float w);

    void setGPUProgramParamAsMat4(HwGPUProgram program, const std::string& uniformName, const Matrix4& mat);

    void setGPUProgramParamAsIntArray(HwGPUProgram program, const std::string& uniformName, const int32_t* values, int32_t size, int32_t step);

    void setGPUProgramParamAsFloatArray(HwGPUProgram program, const std::string& uniformName, const float* values, int32_t size, int32_t step);

    void setGPUProgramParamAsMat4Array(HwGPUProgram program, const std::string& uniformName, const std::vector<Matrix4>& values);

    //---------------------------------------------------UBO---------------------------------------------------
    HwUBO createUBOSync();

    void createUBORender(HwUBO handle);

    void updateUBO(HwUBO ubo, std::shared_ptr<UBOData> uboData);

    void bindUBO(HwGPUProgram program, HwUBO ubo, const std::string& blockName, uint32_t bindingPoint);

    /// 删除 UBO（GL 线程）：销毁注册表槽位，GL 缓冲随 ~GlUBO 删除
    void deleteUBO(HwUBO ubo);

    //---------------------------------------------------实例 arena（SSBO）---------------------------------------------------
    /// 把整块 staging 写入设备持有的实例 arena 当前环形分段（GL 线程）。
    void updateSSBOArena(std::shared_ptr<SSBOData> ssboData);

    /// 绑定实例 arena 当前分段内子区间（GL 线程）。
    void bindSSBOArenaRange(uint32_t bindingPoint, uint32_t offset, uint32_t size);

    /// 结束一次 arena 提交：当前分段插入 fence 并推进分段索引（GL 线程）。
    void endSSBOArenaSubmission();

    /// 关停阶段 2：删除实例 arena 缓冲与 fence（GL 线程，上下文存活时）。
    void releaseSSBOArena();

    /// 查询并缓存 SSBO 偏移对齐（需 GL 上下文当前；能力查询阶段调用一次）。
    uint32_t querySSBOOffsetAlignment();

    /// 已缓存的 SSBO 偏移对齐（未查询时返回 256 兜底）
    uint32_t ssboOffsetAlignment() const;

    void* insertFence();

    bool waitFence(void* fence, uint64_t timeoutNs);

    void deleteFence(void* fence);

    // FBO操作
    HwRenderTarget createRenderTargetSync();

    void createRenderTargetRender(HwRenderTarget rtHandle, int32_t w, int32_t h, HwTexture2D colorTexture);

    void deleteRenderTarget(HwRenderTarget rt);

    void bindRenderTarget(HwRenderTarget rt);

    void unbindRenderTarget();

    /// 帧末自检：RT 绑定栈应为空（bind/unbind 成对）；不为空打日志并回卷到
    /// 默认帧缓冲，不让未配对绑定跨帧累积（5.7 方案 2）
    void rollbackUnbalancedRenderTarget();

    // 深度/状态
    void clearDepth();

    // ── 内部辅助 ──
    ResourceRegistry& getRegistry() {
        return m_registry;
    }

    /// 关停审计：统计注册表内仍存活的 GPU 对象（应在渲染线程空闲时调用）
    uint32_t auditLiveGpuResources(const char* context) const {
        m_registry.logAllocationStats(context);
        return m_registry.logLiveResources(context);
    }

private:
    // GPU 状态缓存：避免重复调用相同的 GL 状态设置命令。
    // 每个状态设置函数在调用 GL 前先检查缓存，值未变化则跳过。
    struct GLStateCache {
        HwGPUProgram currentProgram{0};

        static constexpr uint32_t kMaxTextureUnits = 8;
        HwTexture2D currentTextures[kMaxTextureUnits] = {};

        // 当前激活纹理单元编号（glActiveTexture 的最后一次调用）：直绑路径
        //（上传/子区域更新/RT 创建）之外唯一作用在"当前激活单元"上的 GL 调用
        // 是 createRenderTargetRender 末尾的解绑，需要据此同步对应缓存项。
        uint32_t activeTextureUnit = 0;

        bool blendEnabled = false;
        bool blendStateValid = false;
        BlendFactor srcRgbBlendFactor = BlendFactor::ONE;
        BlendFactor dstRgbBlendFactor = BlendFactor::ZERO;
        BlendFactor srcAlphaBlendFactor = BlendFactor::ONE;
        BlendFactor dstAlphaBlendFactor = BlendFactor::ZERO;
        bool blendFuncValid = false;

        int32_t viewportX = 0, viewportY = 0, viewportW = 0, viewportH = 0;
        bool viewportValid = false;

        bool scissorEnabled = false;
        bool scissorStateValid = false;
        int32_t scissorX = 0, scissorY = 0, scissorW = 0, scissorH = 0;
        bool scissorRectValid = false;

        bool depthTestEnabled = false;
        bool depthTestValid = false;

        bool depthWriteEnabled = true;
        bool depthWriteValid = false;

        CullFaceMode cullFaceMode = CullFaceMode::NONE;
        bool cullFaceValid = false;

        /// 上下文切换或 RenderTarget 解绑后调用，强制下次全量设置
        void invalidate() {
            currentProgram = HwGPUProgram{0};
            for (auto& t : currentTextures)
                t = HwTexture2D{0};
            blendStateValid = false;
            blendFuncValid = false;
            viewportValid = false;
            scissorStateValid = false;
            scissorRectValid = false;
            depthTestValid = false;
            depthWriteValid = false;
            cullFaceValid = false;
        }
    };

    GLStateCache m_stateCache;

    /// 恢复记录：unbind 时弹出，恢复该层记录的 FBO 与 viewport。
    /// previous 无效表示上一层是默认帧缓冲。
    struct RenderTargetScope {
        HwRenderTarget previous{0};
        GLint viewportBefore[4] = {0, 0, 0, 0};
    };

    PlatformSharedPtr m_platform;
    // 当前绑定的 RT（栈顶之外单独记录：resolve 与 createRenderTargetRender 需要）
    HwRenderTarget m_boundRenderTarget{0};
    // 渲染目标绑定栈（bind 压入 / unbind 弹出，bind 与 unbind 须成对）。
    // 溢出时退化：不压栈、unbind 后由帧末回卷兜底（不变量 13，打日志）。
    static constexpr size_t kRenderTargetStackDepth = 8;
    RenderTargetScope m_renderTargetStack[kRenderTargetStackDepth];
    size_t m_renderTargetStackTop = 0;
    ResourceRegistry m_registry;
    // glProgramBinary 磁盘缓存（内容哈希键，源码变化自动失效）
    ShaderBinaryCache m_shaderBinaryCache;

    // ── 内部 GL helper（不对外暴露）──
    bool upLoadTexture(GlTexture2D* textureImp, const TextureData& data);

    bool upLoadOESTexture(GlTexture2D* textureImp, const TextureData& data);

    // ── 实例 arena：持久映射环形分段（仅 GL 线程访问）──
    void ensureSSBOArenaStorage(size_t size);
    void ensureUnitQuad();

    /// 单段 fence 等待上限：稳态下该段 3 帧前写入、早已 signal，立即返回；
    /// 只有渲染线程领先 GPU 超过 2 帧时才会短暂阻塞。
    static constexpr uint64_t kSSBOSectionWaitTimeoutNs = 50ULL * 1000 * 1000;

    GlSSBO m_instanceArena;
    GLuint m_unitQuadVao = 0;
    GLuint m_unitQuadVbo = 0;
    GLuint m_unitQuadEbo = 0;
    uint32_t m_ssboArenaSection = 0;
    GLint m_ssboOffsetAlignment = 0;
    bool m_ssboOffsetAlignmentKnown = false;
    bool m_ssboPersistentBroken = false;
    bool m_ssboVersionValidated = false;
    // 诊断计数（不变量 13/20），析构时汇总输出
    uint64_t m_ssboPersistentCreateCount = 0;
    uint64_t m_ssboPersistentRecreateCount = 0;
    uint64_t m_ssboArenaSubmissionCount = 0;
    uint64_t m_instancedQuadDrawCount = 0;
    uint64_t m_ssboSectionWaitCount = 0;
    uint64_t m_ssboSectionWaitTimeoutCount = 0;
    uint64_t m_ssboArenaBindRejectCount = 0;
    size_t m_ssboArenaMaxSectionBytes = 0;

    void enableBlend();

    void disableBlend();

    void setBlendFunc(BlendFactor srcRgbFactor, BlendFactor dstRgbFactor, BlendFactor srcAlphaFactor, BlendFactor dstAlphaFactor);

    void setDepthTest(bool enable);

    void setDepthWrite(bool enable);

    void setCullFace(CullFaceMode mode);

    bool checkCompileErrors(const std::string& programFileName, GLuint shader, std::string type);
};
} // namespace morrow

#endif  // MORROW_RENDERER_ESDEVICEIMP_H_
