//
// Created by lance on 2023/5/11.
//

#include "morrow/elements/MRImage.h"

#include <vector>

#include "morrow/base/Transform.h"
#include "GlobalObject.h"
#include "TextureManager.h"
#include "morrow/utils/Log.h"
#include "renderer/resource/ssbo/layouts/ImageSSBOLayout.h"

namespace morrow {
namespace {

/// 缺省白纹理收归 TextureManager 内建资源（引擎生命周期，关停协议阶段 2 随
/// 管理器释放）。原先的函数级 static 是 1.5 形态 1（退出崩溃）的直接肇事者：
/// 进程级存活、GlobalObject::destroy() 之后才析构、且是唯一强引用。
TextureSharedPtr defaultWhiteTexture() {
    const auto textureManager = GlobalObject::getInstance().getTextureManager();
    if (!textureManager) {
        LOG_E("MRImage: texture manager unavailable (engine already destroyed?), "
              "default white texture skipped");
        return nullptr;
    }
    return textureManager->getBuiltinWhiteTexture();
}

/// 按纹理类型选择内置 shader。图集重载此前不参与选择：从 OES 纹理切到
/// 图集区域后材质会停留在 image_oes。
void applyImageShaderByTextureType(const MaterialSharedPtr& material, const TextureSharedPtr& texture) {
    if (!texture) {
        material->setShader("image_normal");
        return;
    }
    if (texture->getImageType() == ImageType::OES) {
        material->setShader("image_oes");
    } else if (texture->getImageType() == ImageType::TEXT) {
        material->setShader("image_text_debug");
    } else {
        material->setShader("image_normal");
    }
}

}  // namespace

MRImageSharedPtr MRImage::create() {
    return std::shared_ptr<MRImage>(new MRImage());
}

MRImage::MRImage() {
    setWidgetType("MRImage");
    m_material->setShader("image_normal");
    m_material->setSSBOLayout(std::make_shared<ImageSSBOLayout>());
    m_material->setFloat("rounding", 0.0f);

    auto transform = getComponent<Transform>();
    transform->addSizeChangeListener([this]() {
        auto transform = getComponent<Transform>();
        m_material->setVector("displaySize", transform->getSize());
        requestRender("transformSizeChanged");
    });
    setTexture(defaultWhiteTexture());
}

void MRImage::setRounding(float rounding) {
    if (m_rounding != rounding) {
        m_rounding = rounding;
        m_material->setFloat("rounding", rounding);
        requestRender("setRounding");
    }
}

void MRImage::setScissor(float x, float y, float width, float height) {
    if (m_texture) {
        float imageWidth = m_texture->getWidth();
        float imageHeight = m_texture->getHeight();
        m_meshFilter->setUVData(x / imageWidth, y / imageHeight, (x + width) / imageWidth, (y + height) / imageHeight);
        // 按需渲染门控下必须显式请求渲染，否则运行期裁剪可能不上屏
        requestRender("setScissor");
    } else {
        LOG_I("Can't set scissor, atlas texture is not supported");
    }
}

void MRImage::setTexture(TextureSharedPtr texture) {
    m_texture = texture ? std::move(texture) : defaultWhiteTexture();
    m_textureAtlas.reset();
    m_atlasRegion.reset();
    m_atlasRegionName.clear();

    applyImageShaderByTextureType(m_material, m_texture);
    m_material->setTexture("texture", m_texture);
    requestRender("setTexture");
}

void MRImage::setTexture(TextureAtlasSharedPtr texture, const std::string& textureName) {
    if (m_textureAtlas != texture || m_atlasRegionName != textureName) {
        m_textureAtlas = texture;
        m_atlasRegionName = textureName;
        if (m_textureAtlas) {
            m_atlasRegion = m_textureAtlas->findRegion(textureName);
            if (m_atlasRegion) {
                m_meshFilter->setUVData(m_atlasRegion->getU(), m_atlasRegion->getV(), m_atlasRegion->getU2(), m_atlasRegion->getV2());
                m_material->setTexture("texture", m_atlasRegion->getTexture());
                // 图集重载与整图路径同样参与 shader 选择与渲染请求
                applyImageShaderByTextureType(m_material, m_atlasRegion->getTexture());
                requestRender("setAtlasTexture");
            } else {
                LOG_E("Can't find texture {} in atlas", textureName);
            }
        }
    }
}

void MRImage::debugTexture() {
    auto texture = m_texture;
    if (!texture && m_atlasRegion) {
        texture = m_atlasRegion->getTexture();
    }
    if (texture) {
        texture->debugTexture(getIdentityInfo());
    }
    Widget::debugTexture();
}
}
