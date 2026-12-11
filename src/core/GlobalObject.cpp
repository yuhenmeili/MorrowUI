//
// Created by lance on 24-8-21.
//

#include "GlobalObject.h"

#include "FontManager.h"
#include "TextureManager.h"
#include "ui/effects/BackdropBlurManager.h"
#include "ssbo/SSBOManager.h"

namespace morrow
{
void GlobalObject::destroyResources()
{
    // 关停协议阶段 2（~Engine 调用）：先释放背景模糊链的 RT/VBO（仍需要
    // 存活的渲染设备），再释放字体（SDF 字形图集纹理）与纹理管理器
    //（含内建缺省白纹理）。删除命令此时入队，由阶段 3 的 sync 执行。
    BackdropBlurManager::getInstance().destroy();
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
