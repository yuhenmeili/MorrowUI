//
// Created by lance on 2023/12/8.
//

#include "GLRenderDevice.h"
#include "GpuTypes.h"

#include <algorithm>
#include <cstring>
#include <fstream>

#include "GlResourceObjects.h"
#include "PixelFormat.h"
#include "ShaderReflection.h"
#include "TextureLoader.h"
#include "ToolUtils.h"
#include "utils/OpenglUtils.h"
#ifdef OPENGL_EGL
#include "egl/QNXPlatform.h"
#endif

#define MR_POSITION "a_position"
#define MR_NORMAL "a_normal"
#define MR_TEXCOORD "a_texCoord"
#define MR_TANGENT "a_tangent"
#define MR_COLOR "a_color"
#define MR_BATCH "a_batch"

namespace morrow {
GLRenderDevice::GLRenderDevice(PlatformSharedPtr platform, const RenderDeviceOptions& options) :
    m_platform(platform) {
    ShaderBinaryCache::Options cacheOptions;
    cacheOptions.dir = options.shaderBinaryCacheDir;
    cacheOptions.formatVersion = options.shaderCacheFormatVersion;
    m_shaderBinaryCache.configure(cacheOptions);
}

GLRenderDevice::~GLRenderDevice() {
    // 固定容量设施诊断汇总（不变量 13/20）
    if (m_ssboPersistentCreateCount > 0 || m_ssboPersistentRecreateCount > 0) {
        LOG_I("SSBO persistent ring summary: created={} recreated={} sectionWaits={} waitTimeouts={} frames={}",
              m_ssboPersistentCreateCount, m_ssboPersistentRecreateCount,
              m_ssboSectionWaitCount, m_ssboSectionWaitTimeoutCount, m_ssboFrameSequence);
    }
}

void GLRenderDevice::makeCurrent(void* window) {
#ifdef OPENGL_GLFW
    glfwMakeContextCurrent(static_cast<GLFWwindow*>(window));
    if (!gladLoadGLLoader((GLADloadproc)glfwGetProcAddress)) {
        LOG_E("Failed to initialize GLAD");
        return;
    }
#else
    auto* eglPlatform = dynamic_cast<QNXPlatform*>(m_platform.get());
    if (!eglPlatform) {
        return;
    }

    auto context = eglPlatform->getContext();
    if (!context) {
        return;
    }

    auto surface = static_cast<EGLSurface>(window);
    if (surface != nullptr) {
        if (eglGetCurrentSurface(EGL_DRAW) != surface || eglGetCurrentContext() != context->eglContext) {
            eglMakeCurrent(context->eglDisplay, surface, surface, context->eglContext);
        }
    } else {
        eglMakeCurrent(context->eglDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    }
#endif
}

void GLRenderDevice::present(void* window) {
#ifdef OPENGL_GLFW
    glfwSwapBuffers(static_cast<GLFWwindow*>(window));
#else
    auto* eglPlatform = dynamic_cast<QNXPlatform*>(m_platform.get());
    if (!eglPlatform || !window) {
        return;
    }

    auto context = eglPlatform->getContext();
    if (!context) {
        return;
    }

    eglSwapBuffers(context->eglDisplay, static_cast<EGLSurface>(window));
#endif
}

void GLRenderDevice::debugDriver() {
#ifdef OPENGL_EGL
    if (eglGetCurrentContext() == EGL_NO_CONTEXT) {
        LOG_W("GLRenderDevice::debugDriver skipped: no current EGL context");
        return;
    }
#endif
    const GLubyte* version = glGetString(GL_VERSION);
    if (!version) {
        LOG_W("OpenGL Version unavailable: glGetString(GL_VERSION) returned null");
        return;
    }
    LOG_I("OpenGL Version: {}", reinterpret_cast<const char*>(version));
}

void GLRenderDevice::clear() {
    GLboolean depthMask = GL_TRUE;
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depthMask);
    if (depthMask != GL_TRUE) {
        glDepthMask(GL_TRUE);
    }
    glClearDepthf(1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    if (depthMask != GL_TRUE) {
        glDepthMask(depthMask);
    }
}

void GLRenderDevice::setViewPort(int32_t x, int32_t y, int32_t width, int32_t height) {
    if (m_stateCache.viewportValid && m_stateCache.viewportX == x && m_stateCache.viewportY == y && m_stateCache.viewportW == width && m_stateCache.viewportH == height) {
        return;
    }
    m_stateCache.viewportX = x;
    m_stateCache.viewportY = y;
    m_stateCache.viewportW = width;
    m_stateCache.viewportH = height;
    m_stateCache.viewportValid = true;
    glViewport(x, y, width, height);
}

void GLRenderDevice::setScissorRect(bool enabled, int32_t x, int32_t y, int32_t width, int32_t height) {
    if (!m_stateCache.scissorStateValid || m_stateCache.scissorEnabled != enabled) {
        m_stateCache.scissorEnabled = enabled;
        m_stateCache.scissorStateValid = true;
        if (enabled) {
            glEnable(GL_SCISSOR_TEST);
        } else {
            glDisable(GL_SCISSOR_TEST);
        }
    }
    if (!enabled)
        return;
    if (m_stateCache.scissorRectValid &&
        m_stateCache.scissorX == x && m_stateCache.scissorY == y &&
        m_stateCache.scissorW == width && m_stateCache.scissorH == height) {
        return;
    }
    m_stateCache.scissorX = x;
    m_stateCache.scissorY = y;
    m_stateCache.scissorW = width;
    m_stateCache.scissorH = height;
    m_stateCache.scissorRectValid = true;
    glScissor(x, y, width, height);
}

void GLRenderDevice::setClearColor(float r, float g, float b, float alpha) {
    glClearColor(r, g, b, alpha);
}

void GLRenderDevice::dumpFrameBuffer(int32_t x, int32_t y, int32_t displayWidth, int32_t displayHeight, int32_t rectX, int32_t rectY, int32_t rectWidth, int32_t rectHeight,
                                     int32_t comp) {
    std::string fileName = "/data/log/framebuffer" + Math::generate_uuid() + ".png";
    std::vector<uint8_t> data(rectWidth * rectHeight * comp);
    rectY = displayHeight - rectHeight;
    glReadPixels(rectX, rectY, rectWidth, rectHeight, GL_RGBA, GL_UNSIGNED_BYTE, data.data());
    TextureFromFile::save(fileName.c_str(), rectWidth, rectHeight, comp, data.data(), 0, true);
}

bool GLRenderDevice::checkSSBOSupport() {
#ifdef OPENGL_EGL
    if (eglGetCurrentContext() == EGL_NO_CONTEXT) {
        LOG_W("GLRenderDevice::checkSSBOSupport skipped: no current EGL context");
        return false;
    }
#endif
    const char* versionStr = (const char*)glGetString(GL_VERSION);
    if (!versionStr) {
        return false;
    }

    // 检查桌面版OpenGL
    if (strstr(versionStr, "OpenGL ES") == nullptr) {
        // OpenGL桌面版
        GLint major, minor;
        glGetIntegerv(GL_MAJOR_VERSION, &major);
        glGetIntegerv(GL_MINOR_VERSION, &minor);
        return (major > 4 || (major == 4 && minor >= 3));
    } else {
        // OpenGL ES版
        return (strstr(versionStr, "OpenGL ES 3.1") || strstr(versionStr, "OpenGL ES 3.2") || strstr(versionStr, "OpenGL ES 4."));
    }
}

HwVBO GLRenderDevice::createVBOSync() {
    return m_registry.allocateVBO();
}

void GLRenderDevice::createVBORender(HwVBO handle) {
    auto* vbo = new GlVBO();
    glGenVertexArrays(1, &vbo->vertexArrayID);
    glBindVertexArray(vbo->vertexArrayID);
    glGenBuffers(1, &vbo->vertexbuffer);
    glGenBuffers(1, &vbo->elementbuffer);
    m_registry.commitVBO(handle, vbo);
}

void GLRenderDevice::updateVBO(HwGPUProgram program, HwVBO vbo, VBODataSharedPtr vboData) {
    auto* glVbo = m_registry.getVBO(vbo);
    auto* glProg = m_registry.getGPUProgram(program);
    if (!glVbo || !glProg)
        return;

    glBindVertexArray(glVbo->vertexArrayID);
    glBindBuffer(GL_ARRAY_BUFFER, glVbo->vertexbuffer);
    glBufferData(GL_ARRAY_BUFFER, vboData->vertexData.size(), vboData->vertexData.data(), GL_STATIC_DRAW);

    // 为每个属性设置顶点指针（现在是连续存储）
    for (const auto& attr : vboData->attributes) {
        GLint loc = -1;
        GLint size = 3;
        switch (attr.type) {
            case VertexAttributeType::Position:
                loc = glProg->getAttribLocation(MR_POSITION);
                size = 3;
                break;
            case VertexAttributeType::Color:
                loc = glProg->getAttribLocation(MR_COLOR);
                size = 4;
                break;
            case VertexAttributeType::UV:
                loc = glProg->getAttribLocation(MR_TEXCOORD);
                size = 2;
                break;
            case VertexAttributeType::Normal:
                loc = glProg->getAttribLocation(MR_NORMAL);
                size = 3;
                break;
            case VertexAttributeType::Tangent:
                loc = glProg->getAttribLocation(MR_TANGENT);
                size = 4;
                break;
            case VertexAttributeType::BatchID:
                loc = glProg->getAttribLocation(MR_BATCH);
                size = 1;
                break;
        }
        if (loc != -1) {
            glEnableVertexAttribArray(loc);
            glVertexAttribPointer(loc, size, GL_FLOAT, GL_FALSE, 0, (void*)(uintptr_t)attr.offset);
        }
    }

    // 处理索引数据
    if (vboData->indexCount > 0) {
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, glVbo->elementbuffer);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, vboData->indexCount * sizeof(uint32_t), vboData->indices.data(), GL_STATIC_DRAW);
    }

    glVbo->verticesCount = vboData->vertexCount;
    glVbo->indicesCount = vboData->indexCount;
    glVbo->drawMode = GLenum(vboData->drawMode);
}

void GLRenderDevice::deleteVBO(HwVBO vbo) {
    m_registry.destroyVBO(vbo);
}

void GLRenderDevice::drawVBO(HwVBO vbo, int32_t instanceCount) {
    auto* glVbo = m_registry.getVBO(vbo);
    if (!glVbo)
        return;
    glBindVertexArray(glVbo->vertexArrayID);
    if (glVbo->indicesCount == 0) {
        if (glVbo->drawMode == GL_POINTS) {
#ifdef OPENGL_GLFW
            glEnable(GL_PROGRAM_POINT_SIZE);
#endif
        }
        // glDrawArrays(glVbo->drawMode, 0, glVbo->verticesCount);
        if (instanceCount > 1) {
            glDrawArraysInstanced(glVbo->drawMode, 0, glVbo->verticesCount, instanceCount);
        } else {
            glDrawArrays(glVbo->drawMode, 0, glVbo->verticesCount);
        }
    } else {
        // glDrawElements(glVbo->drawMode, glVbo->indicesCount, GL_UNSIGNED_SHORT, (void*) 0);
        if (instanceCount > 1) {
            glDrawElementsInstanced(glVbo->drawMode, glVbo->indicesCount, GL_UNSIGNED_INT, (void*)0, instanceCount);
        } else {
            glDrawElements(glVbo->drawMode, glVbo->indicesCount, GL_UNSIGNED_INT, (void*)0);
        }
    }
}

HwTexture2D GLRenderDevice::createTexture2DSync() {
    return m_registry.allocateTexture2D();
}

void GLRenderDevice::createTexture2DRender(HwTexture2D handle, ImageType imageType) {
    GLuint textureID = 0;
    glGenTextures(1, &textureID);
    auto* realTexture = new GlTexture2D(textureID);
#ifdef OPENGL_GLFW
    realTexture->textureTarget = GL_TEXTURE_2D;
#else
    realTexture->textureTarget = imageType == ImageType::OES ? GL_TEXTURE_EXTERNAL_OES : GL_TEXTURE_2D;
#endif
    m_registry.commitTexture2D(handle, realTexture);
}

void GLRenderDevice::deleteTexture2D(HwTexture2D texture) {
    auto* realTex = m_registry.getTexture2D(texture);
    if (!realTex) {
        return;
    }
#ifdef OPENGL_GLFW
#else
    if (!realTex->m_eglImageMap.empty()) {
        auto p_eglDestroyImageKHR = (PFNEGLDESTROYIMAGEKHRPROC)eglGetProcAddress("eglDestroyImageKHR");
        if (p_eglDestroyImageKHR != nullptr) {
            auto qnxPlatform = std::dynamic_pointer_cast<QNXPlatform>(m_platform);
            if (qnxPlatform && qnxPlatform->getContext()) {
                for (auto& iter : realTex->m_eglImageMap) {
                    (*p_eglDestroyImageKHR)(qnxPlatform->getContext()->eglDisplay, iter.second);
                }
            }
        }
    }
#endif

    m_registry.destroyTexture2D(texture);
}

void GLRenderDevice::useTexture2D(HwTexture2D texture, uint32_t index) {
    if (index >= GLStateCache::kMaxTextureUnits)
        return;
    auto* textureImp = m_registry.getTexture2D(texture);
    if (!textureImp)
        return;
    if (m_stateCache.currentTextures[index] == texture)
        return;
    m_stateCache.currentTextures[index] = texture;
    glActiveTexture(GL_TEXTURE0 + index);
    m_stateCache.activeTextureUnit = index;
    glBindTexture(textureImp->textureTarget, textureImp->textureID);
}

bool GLRenderDevice::isTextureFormatSupported(PixelDataFormat textureFormat) {
    auto format = (int32_t)OpenglUtils::getFormat(textureFormat);
    int32_t num_formats;
    glGetIntegerv(GL_NUM_COMPRESSED_TEXTURE_FORMATS, &num_formats);
    if (num_formats > 0) {
        auto* formats = (int32_t*)alloca(num_formats * sizeof(int32_t));
        glGetIntegerv(GL_COMPRESSED_TEXTURE_FORMATS, formats);
        for (int32_t index = 0; index < num_formats; index++) {
            if (format == formats[index]) {
                return true;
            }
        }
    }
    return false;
}

void GLRenderDevice::updateTexture2D(HwTexture2D texture, const TextureData& data) {
    auto* tex = m_registry.getTexture2D(texture);
    if (!tex)
        return;
    data.imageType == ImageType::OES ? upLoadOESTexture(tex, data) : upLoadTexture(tex, data);
}

void GLRenderDevice::updateSubTexture2D(HwTexture2D texture, const TextureData& data, int32_t x, int32_t y, int32_t width, int32_t height, const unsigned char* sourceData) {
    auto* textureImp = m_registry.getTexture2D(texture);
    if (!textureImp)
        return;
    GLenum textureTarget = textureImp->textureTarget;
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(textureTarget, textureImp->textureID);
    // 直绑绕过了 useTexture2D：同步缓存（单元 0 的真实绑定已变成上传目标），
    // 否则下一次 useTexture2D 命中旧缓存项会跳过绑定、采到错误纹理（评估文档第 7 节）
    m_stateCache.currentTextures[0] = HwTexture2D{0};
    m_stateCache.activeTextureUnit = 0;

    int32_t unpackAlignment = data.imageType == ImageType::TEXT ? 1 : PixelFormat::alignmentInBytes(data.format, PixelDataType::UBYTE, data.width);
    glPixelStorei(GL_UNPACK_ALIGNMENT, unpackAlignment);

    GLenum format = OpenglUtils::getFormat(data.format);
    glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, width, height, format, GL_UNSIGNED_BYTE, sourceData);

    GLenum error = glGetError();
    if (error != GL_NO_ERROR) {
        LOG_E("glTexSubImage2D failed for texture update, imageType={}, format={}, formatEnum={}, region=({}, {}, {}, {}), glError={}",
              static_cast<int32_t>(data.imageType), static_cast<int32_t>(data.format), static_cast<uint32_t>(format), x, y, width, height, static_cast<uint32_t>(error));
    }
}

bool GLRenderDevice::upLoadTexture(GlTexture2D* textureImp, const TextureData& data) {
    GLenum textureTarget = textureImp->textureTarget;
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(textureTarget, textureImp->textureID);
    // 直绑绕过了 useTexture2D：同步缓存（同 updateSubTexture2D 注释）
    m_stateCache.currentTextures[0] = HwTexture2D{0};
    m_stateCache.activeTextureUnit = 0;

    GLint minFilterType = OpenglUtils::getMinFilterType(data.minFilterType);
    GLint magFilterType = OpenglUtils::getMagFilterType(data.magFilterType);

    glTexParameteri(textureTarget, GL_TEXTURE_MIN_FILTER, minFilterType);
    glTexParameteri(textureTarget, GL_TEXTURE_MAG_FILTER, magFilterType);
    glTexParameteri(textureTarget, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(textureTarget, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    GLenum internalFormat = OpenglUtils::getInternalFormat(data.format);
    GLenum format = OpenglUtils::getFormat(data.format);

    int32_t unpackAlignment = data.imageType == ImageType::TEXT ? 1 : PixelFormat::alignmentInBytes(data.format, PixelDataType::UBYTE, data.width);
    glPixelStorei(GL_UNPACK_ALIGNMENT, unpackAlignment);

    if (data.compressedTexture) {
        glCompressedTexImage2D(textureTarget, 0, internalFormat, data.width, data.height, 0, data.bytes, data.pixels);
    } else {
        glTexImage2D(textureTarget, 0, internalFormat, data.width, data.height, 0, format, GL_UNSIGNED_BYTE, data.pixels);
    }

    GLenum error = glGetError();
    if (error != GL_NO_ERROR) {
        LOG_E("glTexImage2D failed, imageType={}, format={}, internalFormat={}, formatEnum={}, size={}x{}, glError={}", static_cast<int32_t>(data.imageType),
              static_cast<int32_t>(data.format), static_cast<uint32_t>(internalFormat), static_cast<uint32_t>(format), data.width, data.height, static_cast<uint32_t>(error));
    }
    //    free(data.pixels);
    return true;
}

bool GLRenderDevice::upLoadOESTexture(GlTexture2D* textureImp, const TextureData& data) {
#ifdef OPENGL_GLFW
    // do nothing
#else
    GLenum textureTarget = textureImp->textureTarget;

    QnxPlatformSharedPtr qnxPlatform = std::static_pointer_cast<QNXPlatform>(m_platform);
    EGLDisplay egl_display = qnxPlatform->getContext()->eglDisplay;
    EGLContext egl_context = qnxPlatform->getContext()->eglContext;

    textureImp->p_eglCreateImageKHR = (PFNEGLCREATEIMAGEKHRPROC)eglGetProcAddress("eglCreateImageKHR");
    if (textureImp->p_eglCreateImageKHR == nullptr) {
        LOG_I("ERROR: no eglCreateImageKHR support");
        return false;
    }
    textureImp->p_glEGLImageTargetTexture2DOES = (PFNGLEGLIMAGETARGETTEXTURE2DOESPROC)eglGetProcAddress("glEGLImageTargetTexture2DOES");
    if (textureImp->p_glEGLImageTargetTexture2DOES == NULL) {
        LOG_I("ERROR: no glEGLImageTargetTexture2DOES support");
        return false;
    }

    uint32_t width = data.width;
    uint32_t height = data.height;

    // default GL_RGBA
    uint32_t alignment = 64;
    uint32_t numbers = 4;
    GLenum format = EGL_FORMAT_RGBA_8888_QCOM;
    if (data.format == PixelDataFormat::RGB) {
        // 应用端确定
        alignment = 256;
        numbers = 3;
        format = EGL_FORMAT_RGB_888_QCOM;
    }
    uint32_t stride = numbers * ((width + (alignment - 1)) & ~(alignment - 1)); // YUV is 2*...
    uint32_t size = (((stride * height) + 4096 - 1) & ~(4096 - 1));
    EGLint attribs[] = {EGL_WIDTH,
                        (GLint)width,
                        EGL_HEIGHT,
                        (GLint)height,
                        EGL_IMAGE_FORMAT_QCOM,
                        (GLint)format,
                        EGL_IMAGE_EXT_BUFFER_BASE_ADDR_LOW_QCOM,
                        0,
                        EGL_IMAGE_EXT_BUFFER_BASE_ADDR_HIGH_QCOM,
                        0,
                        EGL_IMAGE_EXT_BUFFER_SIZE_QCOM,
                        (EGLint)(size),
                        EGL_IMAGE_EXT_BUFFER_STRIDE_QCOM,
                        (GLint)stride,
                        EGL_IMAGE_EXT_BUFFER_MEMORY_TYPE_QCOM,
                        EGL_IMAGE_EXT_BUFFER_MEMORY_TYPE_PMEM_QCOM,
                        EGL_IMAGE_EXT_BUFFER_PLANE0_OFFSET_QCOM,
                        0, // for RGB format only
                        EGL_NONE};

    auto buff_addr = (unsigned char*)(data.pixels);

    auto imageIt = textureImp->m_eglImageMap.find(data.pixels);
    if (imageIt == textureImp->m_eglImageMap.end()) {
        attribs[7] = (EGLint)(((uint64_t)(buff_addr)) & 0xFFFFFFFF);
        attribs[9] = (EGLint)(((uint64_t)(buff_addr)) >> 32);

        textureImp->m_pixel = (*textureImp->p_eglCreateImageKHR)(egl_display, egl_context, EGL_NEW_IMAGE_QCOM, (EGLClientBuffer)0, attribs);
        if (textureImp->m_pixel == EGL_NO_IMAGE_KHR) {
            LOG_I("ERROR: eglCreateImageKHR failed with Image width {}, height {}, format {}", data.width, data.height, data.format);
            if (textureImp->m_debugTimes == 0) {
                ToolUtils::debugTexture(buff_addr, data.width, data.height, "/data/log/image_" + Math::generate_uuid(), data.imageType, data.format);
                textureImp->m_debugTimes++;
            }
            return false;
        }

        textureImp->m_eglImageMap.insert(std::make_pair(data.pixels, textureImp->m_pixel));
    } else {
        textureImp->m_pixel = imageIt->second;
    }

    if (textureImp->m_pixel != nullptr) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(textureTarget, textureImp->textureID);
        // 直绑绕过了 useTexture2D：同步缓存（同 updateSubTexture2D 注释）
        m_stateCache.currentTextures[0] = HwTexture2D{0};
        m_stateCache.activeTextureUnit = 0;

        GLint minFilterType = OpenglUtils::getMinFilterType(data.minFilterType);
        GLint magFilterType = OpenglUtils::getMagFilterType(data.magFilterType);

        glTexParameteri(textureTarget, GL_TEXTURE_MIN_FILTER, minFilterType);
        glTexParameteri(textureTarget, GL_TEXTURE_MAG_FILTER, magFilterType);
        glTexParameteri(textureTarget, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(textureTarget, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

        (*textureImp->p_glEGLImageTargetTexture2DOES)(textureTarget, (GLeglImageOES)textureImp->m_pixel);
        EGLint errorNumber = eglGetError();
        if (EGL_SUCCESS != errorNumber) {
            LOG_I("eglGetError({}), upload data to GPU error, data is invalid!", errorNumber);
            return false;
        }
    }
#endif
    return true;
}

void GLRenderDevice::enableBlend() {
    if (m_stateCache.blendStateValid && m_stateCache.blendEnabled)
        return;
    m_stateCache.blendEnabled = true;
    m_stateCache.blendStateValid = true;
    glEnable(GL_BLEND);
}

void GLRenderDevice::disableBlend() {
    if (m_stateCache.blendStateValid && !m_stateCache.blendEnabled)
        return;
    m_stateCache.blendEnabled = false;
    m_stateCache.blendStateValid = true;
    glDisable(GL_BLEND);
}

void GLRenderDevice::setBlendFunc(BlendFactor srcRgbFactor, BlendFactor dstRgbFactor, BlendFactor srcAlphaFactor, BlendFactor dstAlphaFactor) {
    if (m_stateCache.blendFuncValid && m_stateCache.srcRgbBlendFactor == srcRgbFactor && m_stateCache.dstRgbBlendFactor == dstRgbFactor &&
        m_stateCache.srcAlphaBlendFactor == srcAlphaFactor && m_stateCache.dstAlphaBlendFactor == dstAlphaFactor)
        return;
    m_stateCache.srcRgbBlendFactor = srcRgbFactor;
    m_stateCache.dstRgbBlendFactor = dstRgbFactor;
    m_stateCache.srcAlphaBlendFactor = srcAlphaFactor;
    m_stateCache.dstAlphaBlendFactor = dstAlphaFactor;
    m_stateCache.blendFuncValid = true;
    glBlendEquation(GL_FUNC_ADD);
    glBlendFuncSeparate(OpenglUtils::toGLBlendFactor(srcRgbFactor), OpenglUtils::toGLBlendFactor(dstRgbFactor), OpenglUtils::toGLBlendFactor(srcAlphaFactor),
                        OpenglUtils::toGLBlendFactor(dstAlphaFactor));
}

void GLRenderDevice::bindPipelineState(const GraphicsPipelineState& state) {
    useGPUProgram(state.program);
    if (state.blendEnabled) {
        enableBlend();
        setBlendFunc(state.srcRgbBlendFactor, state.dstRgbBlendFactor, state.srcAlphaBlendFactor, state.dstAlphaBlendFactor);
    } else {
        disableBlend();
    }
    setDepthTest(state.depthTestEnabled);
    setDepthWrite(state.depthWriteEnabled);
    setCullFace(state.cullFaceMode);
}

HwGPUProgram GLRenderDevice::createGPUProgramSync() {
    return m_registry.allocateGPUProgram();
}

void GLRenderDevice::createGPUProgramRender(HwGPUProgram handle, const std::string& programFileName, const std::string& vertexShaderStr, const std::string& fragmentShaderStr) {
    // 1) 磁盘二进制缓存：键 = 驱动标识 + 完整源码的内容哈希，
    //    修改 shader 后哈希自动变化，无需手工重置缓存。
    const uint64_t cacheKey =
        m_shaderBinaryCache.enabled() ? m_shaderBinaryCache.computeKey(vertexShaderStr, fragmentShaderStr) : 0;

    auto programObject = glCreateProgram();
    bool linked = false;

    if (m_shaderBinaryCache.enabled()) {
        std::vector<uint8_t> binary;
        uint32_t binaryFormat = 0;
        if (m_shaderBinaryCache.loadBinary(cacheKey, programFileName, binary, binaryFormat)) {
            glProgramBinary(programObject, binaryFormat, binary.data(), static_cast<GLsizei>(binary.size()));
            linked = checkCompileErrors(programFileName, programObject, "PROGRAM");
            if (linked) {
                m_registry.commitGPUProgram(handle, new GlProgram(programObject));
                return;
            }
            // 缓存与当前驱动不兼容（如缓存写入后驱动更新）：回退源码编译。
            glDeleteProgram(programObject);
            programObject = glCreateProgram();
        }
    }

    // 2) 源码编译（缓存未启用或未命中）
    const char* vShaderCode = vertexShaderStr.c_str();
    const char* fShaderCode = fragmentShaderStr.c_str();

    uint32_t vertex, fragment;
    // vertex shader
    vertex = glCreateShader(GL_VERTEX_SHADER);
    glShaderSource(vertex, 1, &vShaderCode, nullptr);
    glCompileShader(vertex);
    checkCompileErrors(programFileName, vertex, "VERTEX");
    // fragment Shader
    fragment = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(fragment, 1, &fShaderCode, nullptr);
    glCompileShader(fragment);
    checkCompileErrors(programFileName, fragment, "FRAGMENT");
    // shader Program
    glAttachShader(programObject, vertex);
    glAttachShader(programObject, fragment);
    glLinkProgram(programObject);
    linked = checkCompileErrors(programFileName, programObject, "PROGRAM");

    // 3) 编译成功后写入缓存，供下次冷启动直接 glProgramBinary 加载
    if (linked && m_shaderBinaryCache.enabled()) {
        GLint supportedFormats = 0;
        glGetIntegerv(GL_NUM_PROGRAM_BINARY_FORMATS, &supportedFormats);
        GLint binaryLength = 0;
        glGetProgramiv(programObject, GL_PROGRAM_BINARY_LENGTH, &binaryLength);
        if (supportedFormats >= 1 && binaryLength > 0) {
            std::vector<uint8_t> binary(static_cast<size_t>(binaryLength));
            GLenum binaryFormat = 0;
            glGetProgramBinary(programObject, binaryLength, nullptr, &binaryFormat, binary.data());
            m_shaderBinaryCache.storeBinary(cacheKey, programFileName, binary.data(), binary.size(), binaryFormat);
        }
    }

    // delete the shaders as they're linked into our program now and no longer necessery
    glDeleteShader(vertex);
    glDeleteShader(fragment);

    m_registry.commitGPUProgram(handle, new GlProgram(programObject));
}

bool GLRenderDevice::checkCompileErrors(const std::string& programFileName, GLuint shader, std::string type) {
    GLint success;
    if (type != "PROGRAM") {
        glGetShaderiv(shader, GL_COMPILE_STATUS, &success);
        if (success == GL_FALSE) {
            GLint infoLen = 0;
            glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &infoLen);
            if (infoLen > 1) {
                char* infoLog = (char*)malloc(sizeof(char) * infoLen);
                glGetShaderInfoLog(shader, infoLen, nullptr, infoLog);
                LOG_I("{}, {}, ERROR: {}", programFileName, type, infoLog);
                free(infoLog);
            } else {
                LOG_E("{}, {}, ERROR", programFileName, type);
            }
        }
    } else {
        glGetProgramiv(shader, GL_LINK_STATUS, &success);
        if (!success) {
            GLint infoLen = 0;
            glGetProgramiv(shader, GL_INFO_LOG_LENGTH, &infoLen);
            if (infoLen > 1) {
                char* infoLog = (char*)malloc(sizeof(char) * infoLen);
                glGetProgramInfoLog(shader, infoLen, nullptr, infoLog);
                LOG_I("{}, {}, ERROR: {}", programFileName, type, infoLog);
                free(infoLog);
            } else {
                LOG_E("{}, {}, ERROR", programFileName, type);
            }
        }
    }
    return !!success;
}

void GLRenderDevice::useGPUProgram(HwGPUProgram program) {
    if (m_stateCache.currentProgram == program)
        return;
    m_stateCache.currentProgram = program;
    auto* prog = m_registry.getGPUProgram(program);
    if (!prog)
        return;
    glUseProgram(prog->ProgramID);
}

void GLRenderDevice::deletGPUProgram(HwGPUProgram program) {
    m_registry.destroyGPUProgram(program);
}

// ---------------------------------------------------------------------------
// P3：SSBO block 反射（需持有 GL context）
// ---------------------------------------------------------------------------
namespace {
// 去掉 buffer variable 全名中的数组前缀（"instances[0].model" -> "model"）
std::string shortBufferVariableName(const std::string& fullName) {
    const auto pos = fullName.rfind('.');
    if (pos != std::string::npos) {
        return fullName.substr(pos + 1);
    }
    return fullName;
}

SSBOReflectedLayout reflectSSBOBlockGL(GLuint program, const std::string& blockName) {
    SSBOReflectedLayout out;
    const GLuint blockIndex = glGetProgramResourceIndex(program, GL_SHADER_STORAGE_BLOCK, blockName.c_str());
    if (blockIndex == GL_INVALID_INDEX) {
        return out;
    }

    // 顶层数组元素 stride（查询顶层数组变量 instances 的 GL_TOP_LEVEL_ARRAY_STRIDE）
    static const char* kArrayNames[] = {"instances", "instances[0]"};
    for (const char* arrayName : kArrayNames) {
        const GLuint varIndex = glGetProgramResourceIndex(program, GL_BUFFER_VARIABLE, arrayName);
        if (varIndex != GL_INVALID_INDEX) {
            GLenum props[] = {GL_TOP_LEVEL_ARRAY_STRIDE};
            GLint stride = -1;
            glGetProgramResourceiv(program, GL_BUFFER_VARIABLE, varIndex, 1, props, 1, nullptr, &stride);
            out.topLevelArrayStride = stride;
            break;
        }
    }

    // active buffer variables
    GLint numVariables = 0;
    {
        GLenum props[] = {GL_NUM_ACTIVE_VARIABLES};
        glGetProgramResourceiv(program, GL_SHADER_STORAGE_BLOCK, blockIndex, 1, props, 1, nullptr, &numVariables);
    }

    if (numVariables > 0) {
        std::vector<GLint> variableIndices(static_cast<size_t>(numVariables));
        {
            GLenum props[] = {GL_ACTIVE_VARIABLES};
            glGetProgramResourceiv(program, GL_SHADER_STORAGE_BLOCK, blockIndex, 1, props, numVariables, nullptr, variableIndices.data());
        }

        for (GLint varIndex : variableIndices) {
            char nameBuf[256] = {};
            GLsizei nameLen = 0;
            glGetProgramResourceName(program, GL_BUFFER_VARIABLE, varIndex, 255, &nameLen, nameBuf);

            GLenum props[] = {GL_TYPE, GL_OFFSET, GL_ARRAY_STRIDE, GL_MATRIX_STRIDE};
            GLint params[4] = {-1, -1, -1, -1};
            glGetProgramResourceiv(program, GL_BUFFER_VARIABLE, varIndex, 4, props, 4, nullptr, params);

            SSBOReflectedField field;
            field.name = shortBufferVariableName(std::string(nameBuf, nameLen));
            field.type = OpenglUtils::mapGLTypeToShaderDataType(static_cast<GLenum>(params[0]));
            field.offset = params[1];
            field.arrayStride = params[2];
            field.matrixStride = params[3];
            out.fields.push_back(std::move(field));
        }
    }

    out.valid = true;
    return out;
}
} // namespace

SSBOReflectedLayout GLRenderDevice::reflectSSBOBlock(HwGPUProgram program, const std::string& blockName) {
    auto* prog = m_registry.getGPUProgram(program);
    if (prog == nullptr) {
        return {};
    }
    return reflectSSBOBlockGL(prog->ProgramID, blockName);
}

void GLRenderDevice::setGPUProgramParamAsInt(HwGPUProgram program, const std::string& uniformName, int32_t value) {
    auto* prog = m_registry.getGPUProgram(program);
    if (!prog)
        return;
    glUniform1i(prog->getUniformLocation(uniformName), value);
}

void GLRenderDevice::setGPUProgramParamAsFloat(HwGPUProgram program, const std::string& uniformName, float value) {
    auto* prog = m_registry.getGPUProgram(program);
    if (!prog)
        return;
    glUniform1f(prog->getUniformLocation(uniformName), value);
}

void GLRenderDevice::setGPUProgramParamAsVec2(HwGPUProgram program, const std::string& uniformName, float x, float y) {
    auto* prog = m_registry.getGPUProgram(program);
    if (!prog)
        return;
    glUniform2f(prog->getUniformLocation(uniformName), x, y);
}

void GLRenderDevice::setGPUProgramParamAsVec3(HwGPUProgram program, const std::string& uniformName, float x, float y, float z) {
    auto* prog = m_registry.getGPUProgram(program);
    if (!prog)
        return;
    glUniform3f(prog->getUniformLocation(uniformName), x, y, z);
}

void GLRenderDevice::setGPUProgramParamAsVec4(HwGPUProgram program, const std::string& uniformName, float x, float y, float z, float w) {
    auto* prog = m_registry.getGPUProgram(program);
    if (!prog)
        return;
    glUniform4f(prog->getUniformLocation(uniformName), x, y, z, w);
}

void GLRenderDevice::setGPUProgramParamAsMat4(HwGPUProgram program, const std::string& uniformName, const Matrix4& mat) {
    auto* prog = m_registry.getGPUProgram(program);
    if (!prog)
        return;
    glUniformMatrix4fv(prog->getUniformLocation(uniformName), 1, GL_FALSE, mat.elements);
}

void GLRenderDevice::setGPUProgramParamAsIntArray(HwGPUProgram program, const std::string& uniformName, const int32_t* values, int32_t size, int32_t step) {
    auto* prog = m_registry.getGPUProgram(program);
    if (!prog)
        return;
    GLint loc = prog->getUniformLocation(uniformName);
    if (step == 1)
        glUniform1iv(loc, size, values);
    else if (step == 2)
        glUniform2iv(loc, size, values);
    else if (step == 3)
        glUniform3iv(loc, size, values);
    else if (step == 4)
        glUniform4iv(loc, size, values);
}

void GLRenderDevice::setGPUProgramParamAsFloatArray(HwGPUProgram program, const std::string& uniformName, const float* values, int32_t size, int32_t step) {
    auto* prog = m_registry.getGPUProgram(program);
    if (!prog)
        return;
    GLint loc = prog->getUniformLocation(uniformName);
    if (step == 1)
        glUniform1fv(loc, size, values);
    else if (step == 2)
        glUniform2fv(loc, size, values);
    else if (step == 3)
        glUniform3fv(loc, size, values);
    else if (step == 4)
        glUniform4fv(loc, size, values);
}

void GLRenderDevice::setGPUProgramParamAsMat4Array(HwGPUProgram program, const std::string& uniformName, const std::vector<Matrix4>& values) {
    // glUniformMatrix4fv with array — TODO if needed
}

//---------------------------------------------------UBO---------------------------------------------------
HwUBO GLRenderDevice::createUBOSync() {
    return m_registry.allocateUBO();
}

void GLRenderDevice::createUBORender(HwUBO handle) {
    auto* ubo = new GlUBO();
    glGenBuffers(1, &ubo->bufferID);
    m_registry.commitUBO(handle, ubo);
}

void GLRenderDevice::updateUBO(HwUBO ubo, std::shared_ptr<UBOData> uboData) {
    auto* glUbo = m_registry.getUBO(ubo);
    if (!glUbo || !uboData) {
        return;
    }

    const uint32_t byteSize = uboData->size > 0 ? uboData->size : static_cast<uint32_t>(uboData->data.size());
    if (byteSize == 0 || uboData->data.empty()) {
        return;
    }

    glBindBuffer(GL_UNIFORM_BUFFER, glUbo->bufferID);
    glBufferData(GL_UNIFORM_BUFFER, byteSize, uboData->data.data(), GL_DYNAMIC_DRAW);
    glBindBuffer(GL_UNIFORM_BUFFER, 0);
}

void GLRenderDevice::bindUBO(HwGPUProgram program, HwUBO ubo, const std::string& blockName, uint32_t bindingPoint) {
    auto* glUbo = m_registry.getUBO(ubo);
    auto* glProg = m_registry.getGPUProgram(program);
    if (!glUbo || !glProg)
        return;
    GLuint programID = glProg->ProgramID;
    GLuint blockIndex = glGetUniformBlockIndex(programID, blockName.c_str());

    if (blockIndex != GL_INVALID_INDEX) {
        glUniformBlockBinding(programID, blockIndex, bindingPoint);
        glBindBufferBase(GL_UNIFORM_BUFFER, bindingPoint, glUbo->bufferID);
    }
}

void GLRenderDevice::deleteUBO(HwUBO ubo) {
    // 注册表销毁槽位，GL 缓冲由 ~GlUBO 执行 glDeleteBuffers（须在 GL 线程调用）
    m_registry.destroyUBO(ubo);
}

HwSSBO GLRenderDevice::createSSBOSync() {
    return m_registry.allocateSSBO();
}

void GLRenderDevice::createSSBORender(HwSSBO handle) {
    auto* ssbo = new GlSSBO();
    glGenBuffers(1, &ssbo->bufferID);
    m_registry.commitSSBO(handle, ssbo);
}

// ---------------------------------------------------------------------------
// SSBO：持久映射环形分段（glBufferStorage，唯一上传路径，无回退）
//
// 每帧上传改为 memcpy 进常驻持久映射存储的分段，取代 glBufferData 整块重分配；
// 段间用独立 fence 做 GPU 帧隔离：写入某段前必须等待该段上一次写入的 fence
// （稳态下该段 3 帧前写入、GPU 早已完成，立即返回）。
// desktop GL ≥ 4.4 为核心 API；ES（含 3.2）从未纳入核心，走 EXT_buffer_storage
// 扩展入口点（eglGetProcAddress 运行时加载）。驱动能力不足时输出 LOG_E 并
// 跳过上传（无回退语义，仅防御硬崩溃）。
// ---------------------------------------------------------------------------

void GLRenderDevice::ensureSSBOStorage(GlSSBO* glSsbo, size_t size) {
    if (glSsbo->persistentMapped && glSsbo->sectionBytes >= size) {
        return;
    }

#ifdef OPENGL_GLFW
    if (!glBufferStorage) {
        LOG_E("glBufferStorage unavailable (need OpenGL 4.4+), SSBO upload skipped");
        m_ssboPersistentBroken = true;
        return;
    }
#else
    if (!m_ssboVersionValidated) {
        m_ssboVersionValidated = true;
        const char* versionStr = (const char*)glGetString(GL_VERSION);
        if (!versionStr || !strstr(versionStr, "OpenGL ES 3.2")) {
            LOG_E("SSBO persistent ring requires OpenGL ES 3.2, found: {}",
                  versionStr ? versionStr : "unknown");
        }
    }
    // ES 无核心 glBufferStorage（EXT_buffer_storage 扩展专用），入口点按扩展
    // 函数规范经 eglGetProcAddress 运行时加载；加载失败与后续映射失败同样走
    // m_ssboPersistentBroken 防御路径。渲染线程单线程访问，无需原子。
    static PFNGLBUFFERSTORAGEEXTPROC bufferStorageFn = nullptr;
    if (!bufferStorageFn) {
        bufferStorageFn = reinterpret_cast<PFNGLBUFFERSTORAGEEXTPROC>(
            eglGetProcAddress("glBufferStorageEXT"));
        if (!bufferStorageFn) {
            LOG_E("glBufferStorageEXT unavailable (need GL_EXT_buffer_storage), SSBO upload skipped");
            m_ssboPersistentBroken = true;
            return;
        }
    }
#endif

    if (m_ssboOffsetAlignment <= 0) {
        glGetIntegerv(GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT, &m_ssboOffsetAlignment);
        if (m_ssboOffsetAlignment <= 0)
            m_ssboOffsetAlignment = 256;
    }

    const size_t alignment = static_cast<size_t>(m_ssboOffsetAlignment);
    const size_t sectionBytes = ((size + alignment - 1) / alignment) * alignment;
    const GLsizeiptr capacity = static_cast<GLsizeiptr>(sectionBytes * GlSSBO::kSectionCount);
    const bool recreate = glSsbo->persistentMapped;

    if (glSsbo->bufferID)
        glDeleteBuffers(1, &glSsbo->bufferID);
    for (void*& fence : glSsbo->sectionFences) {
        if (fence) {
            glDeleteSync(static_cast<GLsync>(fence));
            fence = nullptr;
        }
    }

    glGenBuffers(1, &glSsbo->bufferID);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, glSsbo->bufferID);
#ifdef OPENGL_GLFW
    glBufferStorage(GL_SHADER_STORAGE_BUFFER, capacity, nullptr,
                    GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT);
#else
    bufferStorageFn(GL_SHADER_STORAGE_BUFFER, capacity, nullptr,
                    GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT);
#endif
    glSsbo->mappedBase = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, capacity,
                                          GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT);
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);

    if (!glSsbo->mappedBase) {
        LOG_E("SSBO persistent map failed (capacity {} bytes), SSBO upload skipped",
              static_cast<size_t>(capacity));
        glDeleteBuffers(1, &glSsbo->bufferID);
        glSsbo->bufferID = 0;
        m_ssboPersistentBroken = true;
        return;
    }

    glSsbo->persistentMapped = true;
    glSsbo->sectionBytes = sectionBytes;

    if (recreate) {
        ++m_ssboPersistentRecreateCount;
        if (m_ssboPersistentRecreateCount == 1 || m_ssboPersistentRecreateCount % 16 == 0) {
            LOG_I("SSBO persistent ring recreated: sectionBytes={}B (count={})",
                  sectionBytes, m_ssboPersistentRecreateCount);
        }
    } else {
        ++m_ssboPersistentCreateCount;
        LOG_I("SSBO persistent ring created: sectionBytes={}B sections={} capacity={}B",
              sectionBytes, GlSSBO::kSectionCount, static_cast<size_t>(capacity));
    }
}

void GLRenderDevice::updateSSBO(HwSSBO ssbo, std::shared_ptr<SSBOData> ssboData, uint32_t bindingPoint) {
    if (m_ssboPersistentBroken)
        return;
    auto* glSsbo = m_registry.getSSBO(ssbo);
    if (!glSsbo || !ssboData || ssboData->size == 0)
        return;

    ensureSSBOStorage(glSsbo, ssboData->size);
    if (!glSsbo->persistentMapped)
        return;

    const uint32_t sectionIndex = m_ssboFrameSequence % GlSSBO::kSectionCount;

    // 段隔离：等待该段上一次写入的 GPU fence（超时上限见 kSSBOSectionWaitTimeoutNs）
    if (void* fence = glSsbo->sectionFences[sectionIndex]) {
        if (!waitFence(fence, kSSBOSectionWaitTimeoutNs)) {
            ++m_ssboSectionWaitTimeoutCount;
            if (m_ssboSectionWaitTimeoutCount == 1 || m_ssboSectionWaitTimeoutCount % 100 == 0) {
                LOG_W("SSBO section {} fence wait exceeded {}ms (timeouts={})",
                      sectionIndex, kSSBOSectionWaitTimeoutNs / 1000000, m_ssboSectionWaitTimeoutCount);
            }
        }
        glDeleteSync(static_cast<GLsync>(fence));
        glSsbo->sectionFences[sectionIndex] = nullptr;
        ++m_ssboSectionWaitCount;
    }

    uint8_t* dst = static_cast<uint8_t*>(glSsbo->mappedBase) + sectionIndex * glSsbo->sectionBytes;
    std::memcpy(dst, ssboData->data.data(), ssboData->size);

    glBindBuffer(GL_SHADER_STORAGE_BUFFER, glSsbo->bufferID);
    glBindBufferRange(GL_SHADER_STORAGE_BUFFER, bindingPoint, glSsbo->bufferID,
                      static_cast<GLintptr>(sectionIndex * glSsbo->sectionBytes),
                      static_cast<GLsizeiptr>(ssboData->size));
    glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);

    // 绑定校验：每个 SSBO 生命周期一次（此前每帧执行，构成每帧一次同步查询）
    if (!glSsbo->bindingValidated) {
        glSsbo->bindingValidated = true;
        GLint boundBuffer = 0;
        glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING, bindingPoint, &boundBuffer);
        if (static_cast<GLuint>(boundBuffer) != glSsbo->bufferID) {
            LOG_E("SSBO bound at point {}: {} (expected: {})", bindingPoint, boundBuffer, glSsbo->bufferID);
        }
    }

    m_ssboFrameSectionWrites.emplace_back(ssbo, sectionIndex);
}

void GLRenderDevice::deleteSSBO(HwSSBO ssbo) {
    // 注册表销毁槽位，GL 缓冲与分段 fence 由 ~GlSSBO 清理（须在 GL 线程调用；
    // 持久映射的 glBufferStorage 随缓冲删除解除）。
    // 关停路径（阶段 3 sync 之后）不可能有本帧未 fence 的在途段写入。
    m_registry.destroySSBO(ssbo);
}

void GLRenderDevice::endSSBOFrame() {
    for (const auto& [handle, section] : m_ssboFrameSectionWrites) {
        auto* glSsbo = m_registry.getSSBO(handle);
        if (!glSsbo)
            continue;
        if (glSsbo->sectionFences[section])
            glDeleteSync(static_cast<GLsync>(glSsbo->sectionFences[section]));
        glSsbo->sectionFences[section] = insertFence();
    }
    m_ssboFrameSectionWrites.clear();
    ++m_ssboFrameSequence;
}

void* GLRenderDevice::insertFence() {
    return (void*)glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
}

bool GLRenderDevice::waitFence(void* fence, uint64_t timeoutNs) {
    if (!fence)
        return true;
    GLenum r = glClientWaitSync((GLsync)fence, GL_SYNC_FLUSH_COMMANDS_BIT, timeoutNs);
    return (r == GL_ALREADY_SIGNALED || r == GL_CONDITION_SATISFIED);
}

void GLRenderDevice::deleteFence(void* fence) {
    if (!fence)
        return;
    glDeleteSync((GLsync)fence);
}

// ---------------------------------------------------------------------------
// RenderTarget (FBO)
// ---------------------------------------------------------------------------
HwRenderTarget GLRenderDevice::createRenderTargetSync() {
    return m_registry.allocateRenderTarget();
}

void GLRenderDevice::createRenderTargetRender(HwRenderTarget rtHandle, int32_t w, int32_t h, HwTexture2D colorTexture) {
    auto* colorTex = m_registry.getTexture2D(colorTexture);
    if (!colorTex || colorTex->textureTarget != GL_TEXTURE_2D) {
        LOG_E("GLRenderDevice::createRenderTargetRender requires a valid GL_TEXTURE_2D color attachment");
        return;
    }

    auto* rt = new GlRenderTarget();
    rt->width = w;
    rt->height = h;

    GLint maxSamples = 1;
#ifdef OPENGL_GLFW
    glGetIntegerv(GL_MAX_SAMPLES, &maxSamples);
#else
    if (eglGetCurrentContext() != EGL_NO_CONTEXT) {
        glGetIntegerv(GL_MAX_SAMPLES, &maxSamples);
    }
#endif
    const int32_t requestedSamples = m_platform ? std::max(m_platform->getRequestedSamples(), 1) : 1;
    rt->samples = std::max(1, std::min(requestedSamples, maxSamples));
    LOG_I("GLRenderDevice::createRenderTarget {}x{}, requestedSamples={}, actualSamples={}", w, h, requestedSamples, rt->samples);

    // Allocate storage for the caller-owned texture and attach it below.
    glBindTexture(GL_TEXTURE_2D, colorTex->textureID);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    // 这对绑定/解绑作用在"当前激活单元"上（未调 glActiveTexture）：真实绑定
    // 最终为默认纹理 0，对应缓存项必须置空，否则同单元下一次 useTexture2D
    // 命中旧缓存项会跳过绑定、采到错误纹理（评估文档第 7 节）
    m_stateCache.currentTextures[m_stateCache.activeTextureUnit] = HwTexture2D{0};

    if (rt->samples > 1) {
        glGenRenderbuffers(1, &rt->colorRBOID);
        glBindRenderbuffer(GL_RENDERBUFFER, rt->colorRBOID);
        glRenderbufferStorageMultisample(GL_RENDERBUFFER, rt->samples, GL_RGBA8, w, h);

        glGenRenderbuffers(1, &rt->depthRBOID);
        glBindRenderbuffer(GL_RENDERBUFFER, rt->depthRBOID);
        glRenderbufferStorageMultisample(GL_RENDERBUFFER, rt->samples, GL_DEPTH_COMPONENT16, w, h);
        glBindRenderbuffer(GL_RENDERBUFFER, 0);

        glGenFramebuffers(1, &rt->fboID);
        glBindFramebuffer(GL_FRAMEBUFFER, rt->fboID);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rt->colorRBOID);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, rt->depthRBOID);

        GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        if (status != GL_FRAMEBUFFER_COMPLETE) {
            LOG_E("GLRenderDevice: MSAA FBO incomplete, status=0x{:X}, samples={}", status, rt->samples);
        }

        glGenFramebuffers(1, &rt->resolveFBOID);
        glBindFramebuffer(GL_FRAMEBUFFER, rt->resolveFBOID);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, colorTex->textureID, 0);

        status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        if (status != GL_FRAMEBUFFER_COMPLETE) {
            LOG_E("GLRenderDevice: resolve FBO incomplete, status=0x{:X}", status);
        }
    } else {
        glGenRenderbuffers(1, &rt->depthRBOID);
        glBindRenderbuffer(GL_RENDERBUFFER, rt->depthRBOID);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, w, h);
        glBindRenderbuffer(GL_RENDERBUFFER, 0);

        glGenFramebuffers(1, &rt->fboID);
        glBindFramebuffer(GL_FRAMEBUFFER, rt->fboID);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, colorTex->textureID, 0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, rt->depthRBOID);

        GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        if (status != GL_FRAMEBUFFER_COMPLETE) {
            LOG_E("GLRenderDevice: FBO incomplete, status=0x{:X}", status);
        }
    }

    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    m_registry.commitRenderTarget(rtHandle, rt);
}

void GLRenderDevice::deleteRenderTarget(HwRenderTarget rt) {
    m_registry.destroyRenderTarget(rt);
    if (m_boundRenderTarget == rt) {
        m_boundRenderTarget = HwRenderTarget{0};
    }
}

void GLRenderDevice::bindRenderTarget(HwRenderTarget rt) {
    auto* glRt = m_registry.getRenderTarget(rt);
    if (!glRt)
        return;
    glGetIntegerv(GL_VIEWPORT, m_viewportBeforeRenderTarget);
    glBindFramebuffer(GL_FRAMEBUFFER, glRt->fboID);
    glViewport(0, 0, glRt->width, glRt->height);
    // FBO 切换后 viewport 已变更，同步缓存
    m_stateCache.viewportX = 0;
    m_stateCache.viewportY = 0;
    m_stateCache.viewportW = glRt->width;
    m_stateCache.viewportH = glRt->height;
    m_stateCache.viewportValid = true;
    m_boundRenderTarget = rt;
}

void GLRenderDevice::unbindRenderTarget() {
    const bool hasBoundRenderTarget = m_boundRenderTarget.isValid();
    if (hasBoundRenderTarget) {
        auto* glRt = m_registry.getRenderTarget(m_boundRenderTarget);
        if (glRt && glRt->resolveFBOID != 0 && glRt->samples > 1) {
            glBindFramebuffer(GL_READ_FRAMEBUFFER, glRt->fboID);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, glRt->resolveFBOID);
            glBlitFramebuffer(0, 0, glRt->width, glRt->height, 0, 0, glRt->width, glRt->height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        }
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (hasBoundRenderTarget) {
        glViewport(m_viewportBeforeRenderTarget[0], m_viewportBeforeRenderTarget[1], m_viewportBeforeRenderTarget[2], m_viewportBeforeRenderTarget[3]);
        m_stateCache.viewportX = m_viewportBeforeRenderTarget[0];
        m_stateCache.viewportY = m_viewportBeforeRenderTarget[1];
        m_stateCache.viewportW = m_viewportBeforeRenderTarget[2];
        m_stateCache.viewportH = m_viewportBeforeRenderTarget[3];
        m_stateCache.viewportValid = true;
    } else {
        m_stateCache.viewportValid = false;
    }
    m_boundRenderTarget = HwRenderTarget{0};
}

// ---------------------------------------------------------------------------
// Depth / rasteriser state
// ---------------------------------------------------------------------------

void GLRenderDevice::setDepthTest(bool enable) {
    if (m_stateCache.depthTestValid && m_stateCache.depthTestEnabled == enable)
        return;
    m_stateCache.depthTestEnabled = enable;
    m_stateCache.depthTestValid = true;
    if (enable) {
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
    } else {
        glDisable(GL_DEPTH_TEST);
    }
}

void GLRenderDevice::setDepthWrite(bool enable) {
    if (m_stateCache.depthWriteValid && m_stateCache.depthWriteEnabled == enable)
        return;
    m_stateCache.depthWriteEnabled = enable;
    m_stateCache.depthWriteValid = true;
    glDepthMask(enable ? GL_TRUE : GL_FALSE);
}

void GLRenderDevice::setCullFace(CullFaceMode mode) {
    if (m_stateCache.cullFaceValid && m_stateCache.cullFaceMode == mode)
        return;
    m_stateCache.cullFaceMode = mode;
    m_stateCache.cullFaceValid = true;
    if (mode == CullFaceMode::NONE) {
        glDisable(GL_CULL_FACE);
        return;
    }
    glEnable(GL_CULL_FACE);
    switch (mode) {
        case CullFaceMode::FRONT:
            glCullFace(GL_FRONT);
            break;
        case CullFaceMode::BACK:
            glCullFace(GL_BACK);
            break;
        case CullFaceMode::FRONT_AND_BACK:
            glCullFace(GL_FRONT_AND_BACK);
            break;
        default:
            break;
    }
}

void GLRenderDevice::clearDepth() {
    GLboolean depthMask = GL_TRUE;
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depthMask);
    if (depthMask != GL_TRUE) {
        glDepthMask(GL_TRUE);
    }
    glClear(GL_DEPTH_BUFFER_BIT);
    if (depthMask != GL_TRUE) {
        glDepthMask(depthMask);
    }
}
} // namespace morrow
