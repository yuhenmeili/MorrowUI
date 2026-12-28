//
// Created by lance on 24-8-21.
//

#include "GlobalObject.h"

#include "FontManager.h"
#include "GLTFLoader.h"
#include "TextureManager.h"
#include "ui/effects/BackdropBlurManager.h"
#include "ssbo/SSBOManager.h"

namespace morrow
{
void GlobalObject::destroyResources()
{
    // 关停协议阶段 2（~Engine 调用）：字形工线程必须最先停止（置停止标志 →
    // 通知 → join），在途结果废弃——工线程不引用 DynamicFont 与渲染设备，
    // join 后拆除字体与页纹理才是安全的。随后释放背景模糊链的 RT/VBO
    //（仍需要存活的渲染设备）与纹理管理器（含内建缺省白纹理）。
    // 删除命令此时入队，由阶段 3 的 sync 执行。
    if (m_fontManager) {
        m_fontManager->shutdown();
    }
    // GLTF 在途解析线程汇合：detach 线程可能在进程退出时访问已析构的静态
    // 对象（4.4-4）；此时 MainThreadDispatcher 已停（阶段 1），在途结果的
    // 回调 post 不再被接收，随解析完成自然丢弃
    GLTFLoader::joinPending();
    BackdropBlurManager::getInstance().destroy();
    if (m_ssboManager) {
        m_ssboManager->releaseResources();
    }
    m_fontManager.reset();
    m_textureManager.reset();
}

void GlobalObject::destroy()
{
    // 关停协议阶段 5：资源所有者已在阶段 2 释放（此处幂等重入为空操作），
    // 只拆除设备本体。
    destroyResources();
    m_renderingThread.reset();
}

std::shared_ptr<FontManager> GlobalObject::getFontManager()
{
    return m_fontManager;
}

std::shared_ptr<TextureManager> GlobalObject::getTextureManager()
{
    return m_textureManager;
}

std::shared_ptr<RenderingThread> GlobalObject::getRenderingThread()
{
    return m_renderingThread;
}

std::shared_ptr<SSBOManager> GlobalObject::getSSBOManager() {
    return m_ssboManager;
}

GlobalObject::GlobalObject() {
    m_fontManager = std::make_shared<FontManager>();
    m_textureManager = std::make_shared<TextureManager>();
    m_renderingThread = std::make_shared<RenderingThread>();
    m_ssboManager = std::make_shared<SSBOManager>();
}
} // MORROWGUI
