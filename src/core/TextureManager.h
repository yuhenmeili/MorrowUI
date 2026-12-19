//
// Created by lance on 24-8-12.
//

#ifndef MORROW_CORE_TEXTUREMANAGER_H_
#define MORROW_CORE_TEXTUREMANAGER_H_

#include <unordered_map>
#include <vector>
#include "morrow/Texture.h"

namespace morrow
{

class TextureManager
{
public:
    void addTexture(const std::string& name, TextureWeakPtr texture);

    TextureSharedPtr getTexture(const std::string& name);

    void removeTexture(const std::string& name);

    /// 内建缺省白纹理（1x1 白色，惰性创建，与本管理器同生命周期）。
    /// 取代原先 MRImage 的函数级 static 持有——进程级 static 活得比设备久，
    /// 是退出崩溃（1.5 形态 1）的直接肇事者；收归引擎生命周期后随关停
    /// 协议阶段 2（管理器 reset）释放。
    TextureSharedPtr getBuiltinWhiteTexture();

private:
    std::unordered_map<std::string, TextureWeakPtr> m_textures;

    TextureSharedPtr m_builtinWhiteTexture;
};

using TextureManagerSharedPtr = std::shared_ptr<TextureManager>;

} // MORROWGUI

#endif //MORROW_CORE_TEXTUREMANAGER_H_
