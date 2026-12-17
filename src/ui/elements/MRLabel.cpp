//
// Created by 0060328 on 25-10-9.
//

#include "morrow/elements/MRLabel.h"

#include <algorithm>

#include "FontManager.h"
#include "GlobalObject.h"
#include "DynamicFont.h"
#include "morrow/Material.h"
#include "BatchManager.h"
#include "ssbo/ShaderStorageBuffer.h"
#include "morrow/base/Transform.h"
#include "renderer/resource/ssbo/layouts/FontSSBOLayout.h"

namespace morrow {
namespace {
// 生成单个字符的字形四边形顶点/UV/索引（贴到调用方已收集的网格数组尾部）。
// a_position.z 携带字形所在图集页号（font.vert 消费，变换前置 0）。
void renderGlyphQuad(const FontGlyph* glyph, float x, float baselineY, int32_t page,
                     std::vector<Vector3>& vertices,
                     std::vector<Vector2>& uvs,
                     std::vector<int16_t>& indices) {
    // 计算四边形顶点（考虑bearing）
    float x0 = x + glyph->bearingX;
    float y0 = baselineY + glyph->bearingY; // 注意坐标系
    float x1 = x0 + glyph->width;
    float y1 = y0 + glyph->height;

    // 纹理坐标
    float u0 = glyph->texCoordX;
    float v0 = glyph->texCoordY;
    float u1 = u0 + glyph->texCoordWidth;
    float v1 = v0 + glyph->texCoordHeight;

    // 获取当前顶点索引
    auto currentIndex = static_cast<int16_t>(vertices.size());
    const float pageZ = static_cast<float>(page);

    // 添加四个顶点（逆时针顺序）
    vertices.emplace_back(x0, y0, pageZ); // 左上
    vertices.emplace_back(x1, y0, pageZ); // 右上
    vertices.emplace_back(x1, y1, pageZ); // 右下
    vertices.emplace_back(x0, y1, pageZ); // 左下

    // 添加纹理坐标
    uvs.emplace_back(u0, v0); // 左上
    uvs.emplace_back(u1, v0); // 右上
    uvs.emplace_back(u1, v1); // 右下
    uvs.emplace_back(u0, v1); // 左下

    // 添加三角形索引（两个三角形组成四边形）
    indices.emplace_back(currentIndex); // 左上
    indices.emplace_back(currentIndex + 1); // 右上
    indices.emplace_back(currentIndex + 2); // 右下

    indices.emplace_back(currentIndex + 2); // 右下
    indices.emplace_back(currentIndex + 3); // 左下
    indices.emplace_back(currentIndex); // 左上
}
}  // namespace

MRLabel::MRLabel() {
    setWidgetType("MRTextRenderer");
    m_material->setShader("font");
    m_material->setSSBOLayout(std::make_shared<FontSSBOLayout>());
    m_material->setVector("fontColor", Vector4(1.0f, 1.0f, 1.0f, 1.0f));
    // 文字阴影材质：默认 shadowColor alpha = 0（关闭）
    m_shadowMaterial = Material::create();
    m_shadowMaterial->setShader("font_shadow");
    m_shadowMaterial->setVector("shadowColor", Vector4(0.0f, 0.0f, 0.0f, 0.0f));
    m_shadowMaterial->setFloat("alpha", 1.0f);
    m_shadowMaterial->setVector("shadowOffset", Vector2(m_textShadowOffset.x, -m_textShadowOffset.y));
    m_shadowMaterial->setFloat("shadowBlur", 0.0f);
    m_shadowMaterial->setFloat("shadowSpread", 0.0f);
    const float sdfScale = m_fontSize / DynamicFont::REFERENCE_FONT_SIZE;
    m_material->setFloat("sdfScale", sdfScale);
    m_shadowMaterial->setFloat("sdfScale", sdfScale);
    // 文字描边：默认关闭（宽度 0 / 描边色全透明）；过渡带 0.5px = 既有 AA
    m_material->setVector("outlineColor", Vector4(0.0f, 0.0f, 0.0f, 0.0f));
    m_material->setFloat("outlineWidth", 0.0f);
    m_material->setFloat("outlineSoftness", 0.5f);
    auto transform = getComponent<Transform>();
    transform->addSizeChangeListener([this]() {
        m_isAlignDirty = true;
        requestRender("labelSizeChanged");
    });
}

void MRLabel::setText(const std::wstring& text, const std::string& fontName) {
    if (m_text != text || m_fontName != fontName) {
        m_text = text;
        m_fontName = fontName;
        m_isTextLayoutDirty = true;
        requestRender("setText");
    }
}

void MRLabel::setFontSize(float fontSize) {
    fontSize = std::max(1.0f, fontSize);
    if (m_fontSize != fontSize) {
        m_fontSize = fontSize;
        // 同一 SDF 图集服务所有字号：shader 内按缩放系数重建 AA 带宽
        const float sdfScale = m_fontSize / DynamicFont::REFERENCE_FONT_SIZE;
        m_material->setFloat("sdfScale", sdfScale);
        m_shadowMaterial->setFloat("sdfScale", sdfScale);
        m_isTextLayoutDirty = true;
        m_isAlignDirty = true;
        requestRender("setFontSize");
    }
}

float MRLabel::getFontSize() const {
    return m_fontSize;
}

void MRLabel::setFontColor(float r, float g, float b, float a) {
    setFontColor(Vector4(r, g, b, a));
}

void MRLabel::setFontColor(const Vector4& color) {
    m_material->setVector("fontColor", color);
    requestRender("setFontColor");
}

void MRLabel::setAlign(HorizontalAlignment horizontalAlignment, VerticalAlignment verticalAlignment) {
    m_horizontalAlignment = horizontalAlignment;
    m_verticalAlignment = verticalAlignment;
    m_isAlignDirty = true;
    requestRender("setAlign");
}

void MRLabel::setAutoWrap(bool enable) {
    if (m_autoWrap != enable) {
        m_autoWrap = enable;
        m_isTextLayoutDirty = true;
        requestRender("setAutoWrap");
    }
}

void MRLabel::setCharacterSpacing(float spacing) {
    if (m_characterSpacing != spacing) {
        m_characterSpacing = spacing;
        m_isTextLayoutDirty = true;
        requestRender("setCharacterSpacing");
    }
}

void MRLabel::setLineSpacing(float spacing) {
    if (m_lineSpacing != spacing) {
        m_lineSpacing = spacing;
        m_isTextLayoutDirty = true;
        requestRender("setLineSpacing");
    }
}

void MRLabel::setMaxLines(int maxLines) {
    if (m_maxLines != maxLines) {
        m_maxLines = maxLines;
        m_isTextLayoutDirty = true;
        requestRender("setMaxLines");
    }
}

Vector2 MRLabel::getTextExtents() const {
    return Vector2(m_textWidth, m_textHeight);
}

const std::wstring& MRLabel::getText() const {
    return m_text;
}

MRLabel::~MRLabel() {
    // 注销页引用（回收选页的引用计数来源）；m_font shared_ptr 在成员析构前有效
    if (m_font) {
        m_font->ClearPageUsage(this);
    }
}

void MRLabel::update(FrameStateSharedPtr frameState) {
    // 其他 MRLabel 可能在本帧为共享字体新建了图集页；页数变化只需重绑纹理
    //（Mesh 的 UV / 页号不变，不需要重新布局或重建 Mesh）。
    if (m_font && m_boundPageCount != static_cast<uint32_t>(m_font->GetPageCount())) {
        BindPageTextures();
    }

    // 页回收使字形记录整体失效：重新布局（重新请求被回收的字）
    if (m_font && m_layoutEpochSeen != 0 && m_font->GetGlyphLayoutEpoch() != m_layoutEpochSeen) {
        m_isTextLayoutDirty = true;
        m_isAlignDirty = true;
        m_waitingGlyphs.clear();
    }

    // 等待列表里有字形刚就绪 / 失败：只重建 Mesh（advance 不变，无需重新布局）
    if (m_font && !m_waitingGlyphs.empty() && m_font->GetGlyphReadyEpoch() != m_glyphReadyEpoch) {
        std::vector<int32_t> stillWaiting;
        for (const int32_t codepoint : m_waitingGlyphs) {
            const FontGlyph glyph = m_font->GetGlyph(codepoint, m_fontSize);
            if (glyph.state == GlyphState::Pending) {
                stillWaiting.push_back(codepoint);
            }
        }
        m_glyphReadyEpoch = m_font->GetGlyphReadyEpoch();
        if (stillWaiting.size() != m_waitingGlyphs.size()) {
            m_waitingGlyphs = std::move(stillWaiting);
            createTextMesh();
        }
    }

    if (m_isTextLayoutDirty || m_isAlignDirty) {
        if (m_font) {
            // 换字体前注销旧字体的页引用
            m_font->ClearPageUsage(this);
            m_pageUsageMask = 0;
        }
        m_font = fonts_internal::getFont(m_fontName);
        if (!m_font && !m_text.empty()) {
            LOG_E("MRLabel failed to resolve font '{}' for text length {}", m_fontName, m_text.size());
        }

        processTextLayout();

        // processTextLayout() 中的 GetGlyph 可能触发新建图集页，
        // 因此只在布局完成后绑定一次，确保使用的是最新页集合。
        if (m_font) {
            BindPageTextures();
        }

        applyAlignment();
        createTextMesh();
        m_isTextLayoutDirty = false;
        m_isAlignDirty = false;
    }

    // 先阴影后文字：自然收集顺序满足层序（阴影画在先绘制内容之上、自己文字之下）
    submitTextShadow(frameState);

    UIWidget::update(frameState);
}

void MRLabel::BindPageTextures() {
    if (!m_font) {
        return;
    }
    const int32_t pageCount = m_font->GetPageCount();
    for (int32_t i = 0; i < pageCount; ++i) {
        // 页 0 的槽位名是 texture，与既有 shader / 材质键保持一致
        const std::string name = i == 0 ? std::string("texture") : "texturePage" + std::to_string(i);
        const auto& page = m_font->GetPage(i);
        m_material->setTexture(name, page);
        m_shadowMaterial->setTexture(name, page);
    }
    // 页数只增不减（新建页 / 回收复用均不改页数），无需清理多余槽位
    m_boundPageCount = static_cast<uint32_t>(pageCount);
}

void MRLabel::submitTextShadow(FrameStateSharedPtr frameState) {
    if (!m_shadowEnabled || !frameState || !frameState->batchManager || m_text.empty()) {
        return;
    }
    if (auto meshFilter = getComponent<MeshFilter>()) {
        frameState->batchManager->addRenderable(
            m_shadowMaterial, meshFilter, getComponent<Transform>(), frameState->currentClip, false);
    }
}

void MRLabel::setTextShadowColor(const Vector4& color) {
    m_shadowEnabled = color.w > 0.0f;
    m_shadowMaterial->setVector("shadowColor", color);
    requestRender("setTextShadowColor");
}

void MRLabel::setTextShadowOffset(const Vector2& offset) {
    m_textShadowOffset = offset;
    // 对象空间 y-up，屏幕 y-down 偏移取反
    m_shadowMaterial->setVector("shadowOffset", Vector2(offset.x, -offset.y));
    requestRender("setTextShadowOffset");
}

void MRLabel::setTextShadowBlur(float blur) {
    m_shadowMaterial->setFloat("shadowBlur", std::max(blur, 0.0f));
    requestRender("setTextShadowBlur");
}

void MRLabel::setTextShadowSpread(float spread) {
    m_shadowMaterial->setFloat("shadowSpread", spread);
    requestRender("setTextShadowSpread");
}

void MRLabel::setOutlineColor(const Vector4& color) {
    m_material->setVector("outlineColor", color);
    requestRender("setOutlineColor");
}

void MRLabel::setOutlineWidth(float width) {
    m_material->setFloat("outlineWidth", std::max(width, 0.0f));
    requestRender("setOutlineWidth");
}

void MRLabel::setOutlineSoftness(float softness) {
    m_material->setFloat("outlineSoftness", std::max(softness, 0.0f));
    requestRender("setOutlineSoftness");
}

//核心布局处理函数
void MRLabel::processTextLayout() {
    if (!m_font || m_text.empty()) {
        m_lines.clear();
        m_textWidth = 0.0f;
        m_textHeight = 0.0f;
        return;
    }
    const auto& metrics = m_font->GetMetrics(m_fontSize);
    auto transform = getComponent<Transform>();
    Vector3 containerSize = transform->getSize(); // 默认大尺寸

    m_lines.clear();
    TextLine currentLine;
    float maxLineWidth = 0.0f;

    float currentX = 0.0f;
    float spaceAdvance = 0.0f;

    // 获取空格字符的advance
    const FontGlyph spaceGlyph = m_font->GetGlyph(L' ', m_fontSize);
    spaceAdvance = spaceGlyph.advance + m_characterSpacing;

    for (size_t i = 0; i < m_text.length(); ++i) {
        wchar_t c = m_text[i];
        const FontGlyph glyph = m_font->GetGlyph(c, m_fontSize);

        if (!glyph.generated) {
            // 对于不可渲染字符，使用空格宽度
            currentX += spaceAdvance;
            continue;
        }

        float glyphWidth = glyph.advance + m_characterSpacing;
        float potentialLineWidth = currentX + glyphWidth;

        // 检查自动换行
        if (m_autoWrap && !currentLine.characters.empty() &&
            potentialLineWidth > containerSize.x) {
            // 保存当前行
            currentLine.width = currentX - m_characterSpacing; // 减去最后一个字符的间距
            m_lines.push_back(currentLine);
            maxLineWidth = std::max(maxLineWidth, currentLine.width);

            // 开始新行
            currentLine.characters.clear();
            currentX = 0.0f;
        }

        // 添加到当前行
        currentLine.characters.push_back(c);
        currentX += glyphWidth;

        // 处理换行符
        if (c == L'\n') {
            currentLine.width = currentX - glyphWidth; // 不包含换行符的宽度
            m_lines.push_back(currentLine);
            maxLineWidth = std::max(maxLineWidth, currentLine.width);

            currentLine.characters.clear();
            currentX = 0.0f;
        }

        // 检查最大行数限制
        if (m_maxLines > 0 && m_lines.size() >= m_maxLines) {
            break;
        }
    }

    // 添加最后一行
    if (!currentLine.characters.empty()) {
        currentLine.width = currentX - m_characterSpacing;
        m_lines.push_back(currentLine);
        maxLineWidth = std::max(maxLineWidth, currentLine.width);
    }

    // 计算文本总尺寸
    m_textWidth = maxLineWidth;
    m_textHeight = m_lines.size() * metrics.lineHeight * m_lineSpacing;
}

//核心对齐应用函数（局部坐标系：左上角为 (0,0)，x 向右、y 向下，与 Transform 的 localPosition=左上角 一致）
void MRLabel::applyAlignment() {
    auto transform = getComponent<Transform>();
    if (!transform || m_lines.empty()) return;
    Vector3 size = transform->getSize();

    const auto& metrics = m_font->GetMetrics(m_fontSize);
    float lineHeight = metrics.lineHeight * m_lineSpacing;

    // 垂直对齐：第一行在容器内的 y 起始位置
    float verticalOffset = 0.0f;
    switch (m_verticalAlignment) {
        case VerticalAlignment::TOP:
            verticalOffset = 0.0f;
            break;
        case VerticalAlignment::CENTER:
            verticalOffset = (size.y - m_textHeight) * 0.5f;
            break;
        case VerticalAlignment::BOTTOM:
            verticalOffset = size.y - m_textHeight;
            break;
        default: break;
    }

    for (size_t i = 0; i < m_lines.size(); ++i) {
        auto& line = m_lines[i];

        switch (m_horizontalAlignment) {
            case HorizontalAlignment::LEFT:
                line.x_offset = 0.0f;
                break;
            case HorizontalAlignment::CENTER:
                line.x_offset = (size.x - line.width) * 0.5f;
                break;
            case HorizontalAlignment::RIGHT:
                line.x_offset = size.x - line.width;
                break;
            case HorizontalAlignment::JUSTIFY:
                if (i == m_lines.size() - 1 || m_lines.size() == 1) {
                    line.x_offset = 0.0f;
                } else {
                    line.x_offset = 0.0f;
                }
                break;
        }

        line.y_offset = verticalOffset + i * lineHeight;
    }
}

//核心网格生成函数
void MRLabel::createTextMesh() {
    auto transform = getComponent<Transform>();
    auto mesh = getComponent<MeshFilter>()->getMesh();
    mesh->clear();
    m_waitingGlyphs.clear();
    if (!m_font || m_lines.empty() || !transform) {
        // 空文本：注销页引用
        if (m_font && m_pageUsageMask != 0) {
            m_font->SetPageUsage(this, 0);
            m_pageUsageMask = 0;
        }
        return;
    }

    std::vector<Vector3> vertices;
    std::vector<Vector2> uvs;
    std::vector<int16_t> indices;

    const auto& metrics = m_font->GetMetrics(m_fontSize);
    uint32_t pageMask = 0;

    // 为每一行生成网格
    for (const auto& line : m_lines) {
        float currentX = line.x_offset;
        float baselineY = line.y_offset + metrics.ascent; // 基线位置

        for (wchar_t c : line.characters) {
            if (c == L'\n') continue; // 跳过换行符

            const FontGlyph glyph = m_font->GetGlyph(c, m_fontSize);
            if (!glyph.generated) continue;
            if (glyph.state == GlyphState::Pending) {
                // 工线程尚未产出：跳过并记入等待列表（几何已确定，
                // 不重新布局；就绪后由 update 扫描重建 Mesh）
                if (std::find(m_waitingGlyphs.begin(), m_waitingGlyphs.end(), static_cast<int32_t>(c)) == m_waitingGlyphs.end()) {
                    m_waitingGlyphs.push_back(static_cast<int32_t>(c));
                }
                continue;
            }
            if (glyph.state == GlyphState::Failed) continue;

            // 渲染字符四边形（a_position.z 携带页号）。Ready 只表示无需等待
            // 纹素：空格等不可见字形无单元，width = height = 0，只步进不出
            // quad，也不登记页引用
            if (glyph.width > 0.0f && glyph.height > 0.0f) {
                renderGlyphQuad(&glyph, currentX, baselineY, glyph.page, vertices, uvs, indices);
                pageMask |= 1u << glyph.page;
            }
            currentX += glyph.advance + m_characterSpacing;
        }
    }

    const Vector3 size = transform->getSize();
    const float halfW = size.x * 0.5f;
    const float halfH = size.y * 0.5f;
    for (auto& v : vertices) {
        v.x -= halfW;
        v.y = halfH - v.y;
    }

    m_originalVertices = vertices;

    mesh->setVertices(vertices);
    mesh->setUVs(uvs);
    mesh->setIndices(indices);

    if (m_font) {
        // 登记页引用（页回收选页依据）；掩码不变时哈希表写入也无害，先比较省一次
        if (pageMask != m_pageUsageMask) {
            m_font->SetPageUsage(this, pageMask);
            m_pageUsageMask = pageMask;
        }
        m_glyphReadyEpoch = m_font->GetGlyphReadyEpoch();
        m_layoutEpochSeen = m_font->GetGlyphLayoutEpoch();
    }
}
} // namespace morrow
