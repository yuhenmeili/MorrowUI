//
// Created by 0060328 on 25-10-9.
//

#ifndef DYNAMICFONT_H
#define DYNAMICFONT_H


#include <vector>
#include <unordered_map>
#include <string>
#include <memory>
#include <cstdint>

// 使用stb_truetype作为TrueType解析器
// #define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

#include "FontGlyph.h"
#include "FontPage.h"

namespace morrow {

class DynamicFont {
public:
    // SDF 图集统一按参考字号光栅化一次，任意目标字号通过缩放渲染
    // （d/AA 带宽在 shader 内乘 fontSize / REFERENCE_FONT_SIZE）。
    static constexpr float REFERENCE_FONT_SIZE = 44.0f;

    // ── 图集分页（FONT_ATLAS_PAGING_ASYNC_PROPOSAL.md §4.2/§4.5）──
    // 页尺寸：1024² 单通道 R8（1 MiB/页）。shader 只吃归一化 UV，不感知页尺寸；
    // 常驻字形数长期超过约 2000 时把 FONT_PAGE_SIZE 改为 2048（仅此一处常量）。
    static constexpr int32_t FONT_PAGE_SIZE = 1024;
    // 页上限：与 font.frag / font_shadow.frag 的采样器个数严格一致，
    // 且 ≤ GLStateCache::kMaxTextureUnits。超限的字形在页回收落地前直接失败。
    static constexpr int32_t FONT_MAX_PAGES = 8;

    explicit DynamicFont(int32_t initialAtlasSize = 0);

    ~DynamicFont();

    // 从文件加载字体资源。字号在 GetGlyph/GetMetrics 时按需指定（仅影响缩放）。
    // method 选择 SDF 生成方式（默认 BitmapEdt），仅影响之后新生成的字形。
    bool LoadFromFile(const std::string& filename, SdfMethod method = SdfMethod::BitmapEdt);

    // 从内存加载字体（拷贝一份）
    bool LoadFromMemory(const unsigned char* data, size_t size, SdfMethod method = SdfMethod::BitmapEdt);

    // 接管外部已读入的字体文件字节（零拷贝，配合后台线程预读使用）
    bool AdoptFontData(std::vector<unsigned char>&& data, SdfMethod method = SdfMethod::BitmapEdt);

    // 当前 SDF 生成方式
    SdfMethod GetSdfMethod() const;

    // 获取字符字形信息（如果不存在则动态生成）。
    // 返回值已按目标字号缩放（纹理坐标除外——始终指向图集原始单元格）。
    FontGlyph GetGlyph(int32_t codepoint, float fontSize);

    // 获取字体度量（已按目标字号缩放）
    FontMetrics GetMetrics(float fontSize);

    // 图集页访问：页按需创建（首个字形到来才建页，仅分配 1 MiB 显存），
    // 页数只增不减；MRLabel 依此绑定多采样器并在页数变化时重绑。
    int32_t GetPageCount() const { return static_cast<int32_t>(m_pages.size()); }

    const std::shared_ptr<FontPage>& GetPage(int32_t index) const { return m_pages[static_cast<size_t>(index)]; }

    // 设置抗锯齿质量 (0-3)。SDF 光栅化下不再参与渲染，仅为兼容保留。
    void SetAntialiasingQuality(int32_t quality);

    // 设置字符间距
    void SetCharacterSpacing(float spacing);

    float GetCharacterSpacing() const;

    // 设置行间距
    void SetLineSpacing(float spacing);

private:
    struct GlyphCache {
        float scale = 1.0f;  // 参考字号的 em->px 缩放
        FontMetrics metrics;
        std::unordered_map<int32_t, FontGlyph> glyphs;
    };

    static float GetScaleForFontSize(float fontSize);

    GlyphCache& GetGlyphCache();

    bool InitializeFont();
    // 初始化参考字号的字体度量
    void InitializeMetrics(GlyphCache& cache);

    // 生成字符到图集页（装箱 + 写入页镜像）
    bool GenerateGlyphToAtlas(int32_t codepoint, GlyphCache& cache);

    // 新建一页（超过 FONT_MAX_PAGES 时失败；页回收落地前无淘汰）
    bool EnsureNewPage();

private:
    stbtt_fontinfo m_fontInfo;
    std::vector<unsigned char> m_fontData;
    // ── 图集分页 ──
    // 页按需追加；新页不改变任何已有字形的 UV / 单元位置，不重建任何 Mesh。
    std::vector<std::shared_ptr<FontPage>> m_pages;

    // 字符缓存（单一参考字号）
    GlyphCache m_glyphCache;

    // 渲染设置
    int32_t m_aaQuality = 1; // 抗锯齿质量（SDF 光栅化下不再使用，保留 API 兼容）
    float m_charSpacing = 0.0f; // 字符间距
    float m_lineSpacing = 0.0f; // 行间距
    SdfMethod m_sdfMethod = SdfMethod::BitmapEdt; // SDF 生成方式

    // ── SDF 图集参数（必须与 font.frag / font_shadow.frag 内的常量一致）──
    // d_px = (sample - SDF_EDGE_NORM) * SDF_PX_PER_UNIT
    // 场覆盖字形框 ± SDF_SPREAD px（外 128/16 = 8px，内 127/16 ≈ 7.9px），
    // 匹配通用 UI 推荐配置（参考字号 44px + spread 8px）。
    static constexpr int SDF_SPREAD = 8;
    static constexpr unsigned char SDF_ONEDGE = 128;
    static constexpr float SDF_PIXEL_DIST_SCALE = 16.0f;
    static constexpr float SDF_EDGE_NORM = 128.0f / 255.0f;
    static constexpr float SDF_PX_PER_UNIT = 255.0f / 16.0f;
};

using DynamicFontSharedPtr = std::shared_ptr<DynamicFont>;
} // morrow

#endif //DYNAMICFONT_H
