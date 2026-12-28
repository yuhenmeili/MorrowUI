// GlResourceObjects.h
//
// GPU 资源对象的内部定义 — GL 资源的轻量 RAII 包装。
// 由 GLRenderDevice 和 ResourceRegistry 共享，确保 delete 时类型完整。

#pragma once

#ifdef OPENGL_GLFW
#include "platform/wgl/OpenglHeader.h"
#else
#include "platform/egl/EGLHeader.h"
#include "platform/egl/GLESHeader.h"
#endif

#include <string>
#include <unordered_map>

namespace morrow {
class GlProgram {
public:
    explicit GlProgram(GLuint id) : ProgramID(id) {
    }

    ~GlProgram() {
        glDeleteProgram(ProgramID);
    }

    // uniform / attribute location 与 GL 程序对象恒定，缓存查询结果：
    // 每次 draw 的每个 uniform 省一次驱动侧字符串查询（PERFORMANCE_OPTIMIZATION_ROADMAP.md
    // R-2；缓存挂在 GlProgram 内与对象同生命周期，不存在跨程序的过期条目）。
    // 未使用 uniform 返回 -1，同样缓存——glUniform* 对 -1 静默忽略，行为不变。
    // 仅渲染线程（多线程）或引擎线程（单线程模式）访问，无需加锁。
    GLint getUniformLocation(const std::string& name) const {
        auto it = m_uniformLocations.find(name);
        if (it != m_uniformLocations.end()) {
            return it->second;
        }
        const GLint location = glGetUniformLocation(ProgramID, name.c_str());
        m_uniformLocations.emplace(name, location);
        return location;
    }

    GLint getAttribLocation(const std::string& name) const {
        auto it = m_attribLocations.find(name);
        if (it != m_attribLocations.end()) {
            return it->second;
        }
        const GLint location = glGetAttribLocation(ProgramID, name.c_str());
        m_attribLocations.emplace(name, location);
        return location;
    }

    GLuint ProgramID;

private:
    mutable std::unordered_map<std::string, GLint> m_uniformLocations;
    mutable std::unordered_map<std::string, GLint> m_attribLocations;
};

class GlTexture2D {
public:
    explicit GlTexture2D(GLuint id) : textureID(id) {
    }

    ~GlTexture2D() {
        if (textureID)
            glDeleteTextures(1, &textureID);
    }

    GLuint textureID;
    GLenum textureTarget = GL_TEXTURE_2D;
#ifdef OPENGL_EGL
    PFNEGLCREATEIMAGEKHRPROC p_eglCreateImageKHR = nullptr;
    PFNGLEGLIMAGETARGETTEXTURE2DOESPROC p_glEGLImageTargetTexture2DOES = nullptr;
    EGLImageKHR m_pixel = nullptr;
    std::unordered_map<void*, EGLImageKHR> m_eglImageMap;
#endif
    uint32_t m_debugTimes = 0;
};

class GlVBO {
public:
    ~GlVBO() {
        if (vertexArrayID)
            glDeleteVertexArrays(1, &vertexArrayID);
        if (vertexbuffer)
            glDeleteBuffers(1, &vertexbuffer);
        if (elementbuffer)
            glDeleteBuffers(1, &elementbuffer);
    }

    GLuint vertexArrayID = 0;
    GLuint vertexbuffer = 0;
    GLuint verticesCount = 0;
    GLuint elementbuffer = 0;
    GLuint indicesCount = 0;
    GLenum drawMode = GL_TRIANGLES;
};

class GlUBO {
public:
    ~GlUBO() {
        if (bufferID)
            glDeleteBuffers(1, &bufferID);
    }

    GLuint bufferID = 0;
    size_t bufferSize = 0;
    uint32_t bindingPoint = 0;
};

class GlSSBO {
public:
    // 持久映射环形分段数：与渲染命令环形槽位（kRingSize=3）同深，
    // 每段独立 fence 做 GPU 帧隔离（写入前等待该段上一次写入的 fence）。
    static constexpr uint32_t kSectionCount = 3;

    ~GlSSBO() {
        if (bufferID)
            glDeleteBuffers(1, &bufferID);
        for (void*& fence : sectionFences) {
            if (fence)
                glDeleteSync(static_cast<GLsync>(fence));
        }
    }

    GLuint bufferID = 0;
    size_t bufferSize = 0;
    uint32_t bindingPoint = 0;

    // ── 持久映射环形分段（glBufferStorage，唯一上传路径，无回退）──
    bool persistentMapped = false;
    void* mappedBase = nullptr;
    size_t sectionBytes = 0;
    void* sectionFences[kSectionCount] = {};
    bool bindingValidated = false;
    // 本帧（m_ssboFrameSequence 对应分段）最后写入的区间：仅供同帧 bindSSBO 复用
    size_t lastUploadedSize = 0;
    uint32_t lastUploadedSection = 0xFFFFFFFFu;
};

class GlRenderTarget {
public:
    ~GlRenderTarget() {
        if (fboID)
            glDeleteFramebuffers(1, &fboID);
        if (resolveFBOID)
            glDeleteFramebuffers(1, &resolveFBOID);
        if (colorRBOID)
            glDeleteRenderbuffers(1, &colorRBOID);
        if (depthRBOID)
            glDeleteRenderbuffers(1, &depthRBOID);
    }

    GLuint fboID = 0;
    GLuint resolveFBOID = 0;
    GLuint colorRBOID = 0;
    GLuint depthRBOID = 0;
    int32_t width = 0, height = 0;
    int32_t samples = 1;
};
}  // namespace morrow
