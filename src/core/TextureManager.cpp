//
// Created by lance on 24-8-12.
//

#include "TextureManager.h"

namespace morrow
{
void TextureManager::addTexture(const std::string& name, TextureWeakPtr texture)
{
    m_textures[name] = texture;
}

TextureSharedPtr TextureManager::getTexture(const std::string& name)
{
    if (m_textures.find(name) != m_textures.end()) {
        return m_textures[name].lock();
    }
    return nullptr;
}

void TextureManager::removeTexture(const std::string& name)
{
    if (m_textures.find(name) != m_textures.end()) {
        m_textures.erase(name);
    }
}

TextureSharedPtr TextureManager::getBuiltinWhiteTexture()
{
    if (!m_builtinWhiteTexture) {
        m_builtinWhiteTexture = Texture::create(ImageType::IMAGE);
        auto pixels = std::make_shared<std::vector<unsigned char>>(4, 255);
        m_builtinWhiteTexture->setTextureData(pixels, 1, 1, PixelDataFormat::RGBA);
        m_builtinWhiteTexture->setTextureName("morrow_default_white");
    }
    return m_builtinWhiteTexture;
}
} // MORROWGUI