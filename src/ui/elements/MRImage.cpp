//
// Created by lance on 2023/5/11.
//

#include "morrow/elements/MRImage.h"

#include <algorithm>
#include <vector>

#include "morrow/base/Transform.h"
#include "GlobalObject.h"
#include "TextureManager.h"
#include "morrow/utils/Log.h"
#include "renderer/resource/ssbo/layouts/ImageSSBOLayout.h"
#include "renderer/resource/ssbo/layouts/NinePatchImageSSBOLayout.h"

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
        // 源矩形留存：九宫格以裁剪矩形为源区域；按需渲染门控下必须显式
        // 请求渲染，否则运行期裁剪可能不上屏
        m_scissorX = x;
        m_scissorY = y;
        m_scissorWidth = width;
        m_scissorHeight = height;
        m_hasScissor = true;
        m_patchDirty = true;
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

    // shader / layout 统一在 update 的重算里切换：此时新纹理的尺寸（尤其
    // 惰性解码的文件纹理）尚未就绪，无法判定九宫格是否可用
    m_patchSourceWidth = 0.0f;
    m_patchSourceHeight = 0.0f;
    m_patchMissingLogged = false;
    m_patchDirty = true;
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
                // region 带 split 元数据时自动启用九宫格（.atlas 顺序
                // left,right,top,bottom 转 API 顺序 left,top,right,bottom）；
                // 之后显式调用 setPatchMargins 以用户值为准
                if (m_atlasRegion->hasSplit()) {
                    setPatchMargins(static_cast<float>(m_atlasRegion->getSplitLeft()), static_cast<float>(m_atlasRegion->getSplitTop()),
                                    static_cast<float>(m_atlasRegion->getSplitRight()), static_cast<float>(m_atlasRegion->getSplitBottom()));
                }
                // 源区域变化：重算九宫格
                m_patchSourceWidth = 0.0f;
                m_patchSourceHeight = 0.0f;
                m_patchMissingLogged = false;
                m_patchDirty = true;
                requestRender("setAtlasTexture");
            } else {
                LOG_E("Can't find texture {} in atlas", textureName);
            }
        }
    }
}

void MRImage::setPatchMargins(float left, float top, float right, float bottom) {
    const Vector4 margins(std::max(0.0f, left), std::max(0.0f, top), std::max(0.0f, right), std::max(0.0f, bottom));
    if (m_patchMargins == margins) {
        return;
    }
    m_patchMargins = margins;
    m_patchMappedMargins = margins;
    m_patchMissingLogged = false;
    m_patchDirty = true;
    requestRender("setPatchMargins");
}

void MRImage::setPatchAxisMode(NinePatchAxisMode horizontal, NinePatchAxisMode vertical) {
    if (m_patchAxisH == horizontal && m_patchAxisV == vertical) {
        return;
    }
    m_patchAxisH = horizontal;
    m_patchAxisV = vertical;
    m_patchDirty = true;
    requestRender("setPatchAxisMode");
}

void MRImage::setPatchDrawCenter(bool drawCenter) {
    if (m_patchDrawCenter == drawCenter) {
        return;
    }
    m_patchDrawCenter = drawCenter;
    m_patchDirty = true;
    requestRender("setPatchDrawCenter");
}

Vector2 MRImage::getPatchMinimumSize() const {
    return Vector2(m_patchMargins.x + m_patchMargins.z, m_patchMargins.y + m_patchMargins.w);
}

bool MRImage::patchRequested() const {
    return m_patchMargins.x > 0.0f || m_patchMargins.y > 0.0f || m_patchMargins.z > 0.0f || m_patchMargins.w > 0.0f;
}

void MRImage::update(FrameStateSharedPtr frameState) {
    // 换算在 update 阶段执行且只在脏时进行：静止帧零开销（方案 §4.5）。
    // 必须先于 UIWidget::update（组件更新含渲染提交）。
    if (m_patchDirty) {
        recalcPatch();
    }
    UIWidget::update(frameState);
}

void MRImage::recalcPatch() {
    m_patchDirty = false;
    m_patchSourceWidth = 0.0f;
    m_patchSourceHeight = 0.0f;
    m_patchRegion = Vector4(0.0f, 0.0f, 1.0f, 1.0f);
    m_patchMappedMargins = m_patchMargins;
    if (patchRequested()) {
        computePatchSource();
    }
    applyPatchMaterialState();
}

void MRImage::computePatchSource() {
    const TextureSharedPtr sourceTexture = m_atlasRegion ? m_atlasRegion->getTexture() : m_texture;
    if (!sourceTexture) {
        return;
    }
    if (m_atlasRegion) {
        // 图集区域：像素尺寸与 UV 来自 region 元数据，不依赖页纹理解码。
        // 翻转的 region（u/u2 或 v/v2 倒置）归一为正矩形，并把交换的边框还原
        // 到视觉方向（上下互换 / 左右互换）。
        const float textureWidth = static_cast<float>(sourceTexture->getWidth());
        const float textureHeight = static_cast<float>(sourceTexture->getHeight());
        if (textureWidth <= 0.0f || textureHeight <= 0.0f) {
            return;
        }
        const float u = m_atlasRegion->getU();
        const float v = m_atlasRegion->getV();
        const float u2 = m_atlasRegion->getU2();
        const float v2 = m_atlasRegion->getV2();
        m_patchRegion = Vector4(std::min(u, u2), std::min(v, v2), std::fabs(u2 - u), std::fabs(v2 - v));
        m_patchSourceWidth = static_cast<float>(std::max(1, m_atlasRegion->getRegionWidth()));
        m_patchSourceHeight = static_cast<float>(std::max(1, m_atlasRegion->getRegionHeight()));
        if (u > u2) {
            std::swap(m_patchMappedMargins.x, m_patchMappedMargins.z);
        }
        if (v > v2) {
            std::swap(m_patchMappedMargins.y, m_patchMappedMargins.w);
        }
    } else if (m_hasScissor) {
        // setScissor 子区域作为源区域（仅整图纹理支持，与 UV 写入一致）
        sourceTexture->prepare();
        const float textureWidth = static_cast<float>(sourceTexture->getWidth());
        const float textureHeight = static_cast<float>(sourceTexture->getHeight());
        if (textureWidth <= 0.0f || textureHeight <= 0.0f || m_scissorWidth <= 0.0f || m_scissorHeight <= 0.0f) {
            return;
        }
        m_patchSourceWidth = m_scissorWidth;
        m_patchSourceHeight = m_scissorHeight;
        m_patchRegion = Vector4(m_scissorX / textureWidth, m_scissorY / textureHeight, m_scissorWidth / textureWidth, m_scissorHeight / textureHeight);
    } else {
        // 整图：prepare() 与首次绘制时 Material::apply 的 texture->render 是同一
        // 件事，把解码提前到 update，保证此处宽高可用
        sourceTexture->prepare();
        const float width = static_cast<float>(sourceTexture->getWidth());
        const float height = static_cast<float>(sourceTexture->getHeight());
        if (width <= 0.0f || height <= 0.0f) {
            // 加载失败或压缩格式未启用解码：保持普通图片显示，只告警一次
            if (!m_patchMissingLogged) {
                m_patchMissingLogged = true;
                LOG_W("MRImage: patch margins set but source size unavailable ({}), "
                      "falling back to plain image",
                      sourceTexture->getImageInfo());
            }
            return;
        }
        m_patchSourceWidth = width;
        m_patchSourceHeight = height;
    }
}

void MRImage::applyPatchMaterialState() {
    const TextureSharedPtr sourceTexture = m_atlasRegion ? m_atlasRegion->getTexture() : m_texture;
    const ImageType sourceType = sourceTexture ? sourceTexture->getImageType() : ImageType::IMAGE;
    const bool patchActive = patchRequested() && m_patchSourceWidth > 0.0f && m_patchSourceHeight > 0.0f && sourceType == ImageType::IMAGE;

    if (patchActive) {
        const float axisModes = static_cast<float>(static_cast<int>(m_patchAxisH) + 4 * static_cast<int>(m_patchAxisV));
        m_material->setVector("patchMargins", m_patchMappedMargins);
        m_material->setVector("patchRegion", m_patchRegion);
        m_material->setVector("patchParams", Vector4(m_patchSourceWidth, m_patchSourceHeight, axisModes, m_patchDrawCenter ? 1.0f : 0.0f));
        m_material->setShader("image_nine_patch");
        m_material->setSSBOLayout(std::make_shared<NinePatchImageSSBOLayout>());
    } else {
        // 清理 patch 参数：SSBO 合批路径只消费绑定表字段与纹理，残留参数会
        // 触发参数绑定护栏告警（不变量 22）
        m_material->removeVector("patchMargins");
        m_material->removeVector("patchRegion");
        m_material->removeVector("patchParams");
        if (sourceType == ImageType::OES) {
            m_material->setShader("image_oes");
        } else if (sourceType == ImageType::TEXT) {
            m_material->setShader("image_text_debug");
        } else {
            m_material->setShader("image_normal");
        }
        m_material->setSSBOLayout(std::make_shared<ImageSSBOLayout>());
    }
    requestRender("patchState");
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
