//
// Created by lance on 24-8-21.
//

#ifndef MORROW_CORE_GLOBALOBJECT_H_
#define MORROW_CORE_GLOBALOBJECT_H_

#include "RenderingThread.h"

#define RENDERINGTHREAD GlobalObject::getInstance().getRenderingThread()->getDevice()
#define REQUESTRENDER GlobalObject::getInstance().getRenderingThread()->requestRender()

namespace morrow
{
class SSBOManager;
class FontManager;
class TextureManager;
class GlobalObject : public Singleton<GlobalObject>
{
    friend class Singleton<GlobalObject>;
public:
    /// 关停协议阶段 2：释放 GPU 资源所有者（模糊链、字体、纹理管理器），
    /// 删除命令入队时设备仍存活。幂等。
    void destroyResources();

    /// 关停协议阶段 5：拆除渲染线程与设备本体（内部先调 destroyResources，
    /// 正常关停路径下为空操作）。幂等。
    void destroy();

    std::shared_ptr<FontManager> getFontManager();

    std::shared_ptr<TextureManager> getTextureManager();

    std::shared_ptr<RenderingThread> getRenderingThread();

    std::shared_ptr<SSBOManager> getSSBOManager();

private:
    GlobalObject();

    ~GlobalObject() = default;

    std::shared_ptr<FontManager> m_fontManager;
    std::shared_ptr<TextureManager> m_textureManager;
    std::shared_ptr<RenderingThread> m_renderingThread;
    std::shared_ptr<SSBOManager> m_ssboManager;
};

} // MORROWGUI

#endif //MORROW_CORE_GLOBALOBJECT_H_
