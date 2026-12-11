#define STB_TRUETYPE_IMPLEMENTATION
#include "DynamicFont.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "FontUtils.h"
#include "morrow/utils/Log.h"

namespace morrow {
DynamicFont::DynamicFont(int32_t initialAtlasSize) {
    // 图集改为固定分页后 initialAtlasSize 不再生效（页尺寸 = FONT_PAGE_SIZE）。
    // 参数保留以兼容既有调用点；页在首个字形到来时才创建。
    (void)initialAtlasSize;
}

DynamicFont::~DynamicFont() {
}

bool DynamicFont::LoadFromFile(const std::string& filename, SdfMethod method) {
    FILE* file = fopen(filename.c_str(), "rb");
    if (!file) {
        LOG_E("fail to load font {}", filename);
        return false;
    }
    fseek(file, 0, SEEK_END);
    size_t size = ftell(file);
    fseek(file, 0, SEEK_SET);

    m_fontData.resize(size);
    fread(m_fontData.data(), 1, size, file);
    fclose(file);

    m_sdfMethod = method;
    return InitializeFont();
}

bool DynamicFont::LoadFromMemory(const unsigned char* data, size_t size, SdfMethod method) {
    m_fontData.assign(data, data + size);
    m_sdfMethod = method;
    return InitializeFont();
}

bool DynamicFont::AdoptFontData(std::vector<unsigned char>&& data, SdfMethod method) {
    if (data.empty()) {
        return false;
    }
    m_fontData = std::move(data);
    m_sdfMethod = method;
    return InitializeFont();
}

SdfMethod DynamicFont::GetSdfMethod() const {
    return m_sdfMethod;
}
float DynamicFont::GetScaleForFontSize(float fontSize) {
    return std::max(fontSize, 1.0f) / REFERENCE_FONT_SIZE;
}

DynamicFont::GlyphCache& DynamicFont::GetGlyphCache() {
    if (m_glyphCache.scale == 1.0f) {
        // 惰性初始化：统一按参考字号建立度量
        m_glyphCache.scale = stbtt_ScaleForMappingEmToPixels(&m_fontInfo, REFERENCE_FONT_SIZE);
        InitializeMetrics(m_glyphCache);
    }
    return m_glyphCache;
}

FontGlyph DynamicFont::GetGlyph(int32_t codepoint, float fontSize) {
    auto& cache = GetGlyphCache();
    auto it = cache.glyphs.find(codepoint);
    if (it == cache.glyphs.end()) {
        // 生成新的字形
        GenerateGlyphToAtlas(codepoint, cache);
        it = cache.glyphs.find(codepoint);
    }
    // 缓存保存参考字号的字形；返回按目标字号缩放的副本（纹理坐标不缩放）
    FontGlyph result = it != cache.glyphs.end() ? it->second : FontGlyph{codepoint};
    const float scale = GetScaleForFontSize(fontSize);
    result.advance *= scale;
    result.bearingX *= scale;
    result.bearingY *= scale;
    result.width *= scale;
    result.height *= scale;
    return result;
}

FontMetrics DynamicFont::GetMetrics(float fontSize) {
    const float scale = GetScaleForFontSize(fontSize);
    FontMetrics metrics = GetGlyphCache().metrics;
    metrics.ascent *= scale;
    metrics.descent *= scale;
    metrics.lineGap *= scale;
    metrics.lineHeight *= scale;
    return metrics;
}

void DynamicFont::SetAntialiasingQuality(int32_t quality) {
    m_aaQuality = quality;
}

void DynamicFont::SetCharacterSpacing(float spacing) {
    m_charSpacing = spacing;
}

float DynamicFont::GetCharacterSpacing() const {
    return m_charSpacing; }

void DynamicFont::SetLineSpacing(float spacing) {
    m_lineSpacing = spacing;
}

bool DynamicFont::InitializeFont() {
    if (!stbtt_InitFont(&m_fontInfo, m_fontData.data(), 0)) {
        LOG_E("stbtt_InitFont fail");
        return false;
    }
    return true;
}

void DynamicFont::InitializeMetrics(GlyphCache& cache) {
    int ascent, descent, lineGap;
    stbtt_GetFontVMetrics(&m_fontInfo, &ascent, &descent, &lineGap);

    cache.metrics.ascent = ascent * cache.scale;
    cache.metrics.descent = descent * cache.scale;
    cache.metrics.lineGap = lineGap * cache.scale;
    cache.metrics.lineHeight = (ascent - descent + lineGap) * cache.scale;
}

bool DynamicFont::GenerateGlyphToAtlas(int32_t codepoint, GlyphCache& cache) {
    FontGlyph glyph;
    glyph.codepoint = codepoint;
    int glyphIndex = stbtt_FindGlyphIndex(&m_fontInfo, codepoint);
    // 获取字形度量
    int advance, lsb, x0, y0, x1, y1;
    stbtt_GetGlyphHMetrics(&m_fontInfo, glyphIndex, &advance, &lsb);
    stbtt_GetGlyphBitmapBox(&m_fontInfo, glyphIndex, cache.scale, cache.scale, &x0, &y0, &x1, &y1);
    glyph.advance = advance * cache.scale;
    if (x1 - x0 <= 0 || y1 - y0 <= 0) {
        // 空格等不可见字符
        glyph.generated = true;
        cache.glyphs[codepoint] = glyph;
        return true;
    }
    // 光栅化为 SDF（有向距离场）：GlyphSdf 方式由 stbtt 对矢量轮廓逐像素求距，
    // BitmapEdt 方式按"字形框 ± SDF_SPREAD"先光栅化 coverage 位图（MakeGlyphBitmap
    // 路径对任意字体已验证正确），再做 EDT 距离变换编码。两者输出同一种编码
    // （onedge=128、16 单位/px、内部为正），shader 常量共用。位图原点
    // （xoff/yoff，y-down 相对基线）与 stb SDF 语义一致，placement 语义由
    // bearingX/bearingY/width/height 承载（消费方不变）。
    int sdfWidth = 0;
    int sdfHeight = 0;
    int sdfXoff = 0;
    int sdfYoff = 0;
    std::vector<unsigned char> bitmap;
    if (m_sdfMethod == SdfMethod::GlyphSdf) {
        unsigned char* sdf = stbtt_GetGlyphSDF(&m_fontInfo, cache.scale, glyphIndex, SDF_SPREAD, SDF_ONEDGE, SDF_PIXEL_DIST_SCALE, &sdfWidth, &sdfHeight, &sdfXoff, &sdfYoff);
        if (!sdf) {
            return false;
        }
        bitmap.assign(sdf, sdf + static_cast<size_t>(sdfWidth) * sdfHeight);
        stbtt_FreeSDF(sdf, nullptr);
        // stb 返回的 xoff/yoff = 字形框 - padding，内容绘制在单元的
        // (SDF_SPREAD, SDF_SPREAD) 处：象限放在 (sdfXoff, sdfYoff) 时墨迹正好
        // 落在字形框位置，bearing 语义与修复后的 BitmapEdt 路径一致。
        // （历史版本曾在此处回退一个 padding 以对齐 BitmapEdt 的内容错位，
        // 该错位已修复，补偿须同步移除，否则两路径相差 8px。）
    } else {
        sdfWidth = (x1 - x0) + SDF_SPREAD * 2;
        sdfHeight = (y1 - y0) + SDF_SPREAD * 2;
        sdfXoff = x0 - SDF_SPREAD;
        sdfYoff = y0 - SDF_SPREAD;
        // stbtt_MakeGlyphBitmapSubpixel 的位图原点 = floor(字形框 + shift)（内部
        // 用 GetGlyphBitmapBoxSubpixel 抵消 shift），shift 只提供亚像素相位、不能
        // 把内容平移进带 spread 的单元——若把 shift 当平移用，内容会落在单元
        // (0,0)：字形上/左侧的负距离场被裁到单元边界，顶到字形框上/左缘的笔画
        // （T 的横画等）重建时缺少外侧过渡，渲染成"两头细中间粗"的涂抹。
        // 因此先按字形框尺寸光栅化（内容在框位图 (0,0)，经典语义），再拷入
        // 单元的 (SDF_SPREAD, SDF_SPREAD) 处，保证四周 spread 完整。
        const int boxWidth = x1 - x0;
        const int boxHeight = y1 - y0;
        std::vector<unsigned char> glyphCoverage(static_cast<size_t>(boxWidth) * boxHeight);
        stbtt_MakeGlyphBitmap(&m_fontInfo, glyphCoverage.data(), boxWidth, boxHeight, boxWidth,
                              cache.scale, cache.scale, glyphIndex);
        std::vector<unsigned char> coverage(static_cast<size_t>(sdfWidth) * sdfHeight, 0);
        for (int row = 0; row < boxHeight; ++row) {
            memcpy(coverage.data() + (static_cast<size_t>(row + SDF_SPREAD) * sdfWidth + SDF_SPREAD),
                   glyphCoverage.data() + static_cast<size_t>(row) * boxWidth, boxWidth);
        }
        FontUtils::encodeSdfFromCoverage(coverage.data(), sdfWidth, sdfHeight,
                              SDF_ONEDGE, SDF_PIXEL_DIST_SCALE, bitmap);
    }
    glyph.bearingX = static_cast<float>(sdfXoff);
    glyph.bearingY = static_cast<float>(sdfYoff);
    glyph.width = static_cast<float>(sdfWidth);
    glyph.height = static_cast<float>(sdfHeight);
    // 装箱：当前页放不下就新建页（分页，不再扩容重建）。新页不改变任何已有
    // 字形的 UV / 单元位置，不触发任何 Mesh 重建；页在首个字形到来时才创建。
    int32_t cellX = 0;
    int32_t cellY = 0;
    if (m_pages.empty() || !m_pages.back()->TryPlace(sdfWidth, sdfHeight, cellX, cellY)) {
        if (!EnsureNewPage()) {
            return false;
        }
        if (!m_pages.back()->TryPlace(sdfWidth, sdfHeight, cellX, cellY)) {
            // TryPlace 已挡掉超过页尺寸的单元，此处防御
            LOG_E("glyph {} cell {}x{} does not fit a {}px atlas page",
                  codepoint, sdfWidth, sdfHeight, FONT_PAGE_SIZE);
            return false;
        }
    }
    auto& page = m_pages.back();
    // 写入页镜像并扩大脏矩形；GPU 上传惰性发生在页纹理被材质绑定时
    //（FontPage::render），写入路径不触发任何 GL 调用。
    page->WriteCell(cellX, cellY, sdfWidth, sdfHeight, bitmap.data());
    // 设置纹理坐标 (归一化，分母恒为 FONT_PAGE_SIZE)
    glyph.page = static_cast<int32_t>(m_pages.size()) - 1;
    glyph.cellX = cellX;
    glyph.cellY = cellY;
    glyph.texCoordX = static_cast<float>(cellX) / FONT_PAGE_SIZE;
    glyph.texCoordY = static_cast<float>(cellY) / FONT_PAGE_SIZE;
    glyph.texCoordWidth = static_cast<float>(sdfWidth) / FONT_PAGE_SIZE;
    glyph.texCoordHeight = static_cast<float>(sdfHeight) / FONT_PAGE_SIZE;
    glyph.generated = true;
    cache.glyphs[codepoint] = glyph;
    return true;
}

bool DynamicFont::EnsureNewPage() {
    if (static_cast<int32_t>(m_pages.size()) >= FONT_MAX_PAGES) {
        // 页回收（按存活 Label 引用计数选页）在后续阶段落地；在此之前超限即失败，
        // 按不可见字形处理（8 页 ≈ 2400 个汉字，仪表类 UI 远达不到）。
        LOG_E("font atlas pages exhausted ({} pages x {}px per font)", FONT_MAX_PAGES, FONT_PAGE_SIZE);
        return false;
    }
    m_pages.push_back(std::make_shared<FontPage>(FONT_PAGE_SIZE));
    return true;
}
} // morrow
