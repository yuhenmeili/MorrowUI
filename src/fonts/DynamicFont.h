//
// Created by 0060328 on 25-10-9.
//

#ifndef DYNAMICFONT_H
#define DYNAMICFONT_H


#include <atomic>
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

    // ── SDF 编码参数（必须与 font.frag / font_shadow.frag 内的常量一致）──
    // d_px = (sample - SDF_EDGE_NORM) * SDF_PX_PER_UNIT
    // 场覆盖字形框 ± SDF_SPREAD px（外 128/16 = 8px，内 127/16 ≈ 7.9px），
    // 匹配通用 UI 推荐配置（参考字号 44px + spread 8px）。
    static constexpr int SDF_SPREAD = 8;
    static constexpr int SDF_ONEDGE = 128;
    static constexpr float SDF_PIXEL_DIST_SCALE = 16.0f;
    static constexpr float SDF_EDGE_NORM = 128.0f / 255.0f;
    static constexpr float SDF_PX_PER_UNIT = 255.0f / 16.0f;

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

    // 获取字符字形信息（如果不存在则请求生成）。
    // 返回值已按目标字号缩放（纹理坐标除外——始终指向图集原始单元格）。
    // 异步模式下未就绪字形 state = Pending（几何与 UV 已确定，advance 不变），
    // 消费方按 state 决定是否绘制；就绪由 GetGlyphReadyEpoch 通知。
    FontGlyph GetGlyph(int32_t codepoint, float fontSize);

    // 获取字体度量（已按目标字号缩放）
    FontMetrics GetMetrics(float fontSize);

    // 图集页访问：页按需创建（首个字形到来才建页，仅分配 1 MiB 显存），
    // 页数只增不减；MRLabel 依此绑定多采样器并在页数变化时重绑。
    int32_t GetPageCount() const { return static_cast<int32_t>(m_pages.size()); }

    const std::shared_ptr<FontPage>& GetPage(int32_t index) const { return m_pages[static_cast<size_t>(index)]; }

    // ── 异步生成（GlyphWorker 协作，全部仅在主线程调用）──

    // 字形就绪批次代次：任一字形 Ready/Failed 落盘后递增。
    // Label 据此扫描自己的等待列表，只重建 Mesh、不重新布局。
    uint64_t GetGlyphReadyEpoch() const { return m_readyEpoch; }

    // 布局失效代次：页回收等使字形记录整体失效时递增（Label 需重新布局）。
    uint64_t GetGlyphLayoutEpoch() const { return m_layoutEpoch; }

    // 请求时的布局代次随任务带出，结果过期（页已回收）时被丢弃。
    struct GlyphRequest {
        int32_t codepoint = 0;
        int32_t glyphIndex = 0;
        int32_t cellW = 0;
        int32_t cellH = 0;
        uint64_t layoutEpoch = 0;
    };

    // 取走本帧积累的生成请求（帧末由 FontManager 派发给 GlyphWorker）。
    std::vector<GlyphRequest> CollectPendingRequests();

    // 工线程结果落盘：写页镜像、Pending → Ready。返回是否生效（无效 / 过期 /
    // 已失败的请求返回 false，结果按丢弃处理）。
    bool ApplyGlyphResult(int32_t codepoint, const unsigned char* bytes, int32_t cellW, int32_t cellH, uint64_t layoutEpoch);

    // 生成失败 / 过期：置 Failed（按不可见字形处理，只报一次错）。
    void MarkGlyphFailed(int32_t codepoint);

    // 有字形落盘（Ready 或 Failed）后调用：递增就绪代次。
    void NotifyGlyphsReady() { ++m_readyEpoch; }

    // 异步生成开关（FontManager 依 GlyphWorker 是否存在设置；false = 同步模式，
    // GetGlyph 内联生成，用于调试 / 单核目标 / 截图自动化）。
    void SetAsyncGeneration(bool async) { m_asyncGeneration = async; }

    // 进程内唯一字体 id（结果按 id 路由；不复用）。
    uint32_t GetFontId() const { return m_fontId; }

    // 字体字节（GlyphWorker 在途任务的存活保障）
    const std::shared_ptr<std::vector<unsigned char>>& GetFontData() const { return m_fontData; }

    // ── 页回收（FONT_ATLAS_PAGING_ASYNC_PROPOSAL.md §4.8）──
    // Label 布局时登记自己用到的页掩码；析构 / 换字体时注销。
    // 回收选存活 Label 引用数最小的页（并列取最早创建）：零引用页立即复用；
    // 仍被引用的页隔离到下一帧帧首（Mesh 还引用旧单元，立即复用会花字一帧）。
    void SetPageUsage(const void* owner, uint32_t pageMask) {
        if (pageMask != 0) {
            m_pageUsage[owner] = pageMask;
        } else {
            m_pageUsage.erase(owner);
        }
    }

    void ClearPageUsage(const void* owner) { m_pageUsage.erase(owner); }

    // 帧首：解除上一帧的回收页隔离（FontManager::applyAsyncResults 调用）。
    void OnFrameBegin() { m_quarantinedPage = -1; }

    // 累计统计汇总（主线程；Engine::getFontStatistics / 调试覆盖层消费）
    void AccumulateStatistics(struct FontStatistics& out) const;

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

    // 主线程：度量 + 装箱 + 登记请求（不光栅化）。空格等不可见字形直接 Ready。
    bool RequestGlyph(int32_t codepoint, GlyphCache& cache);

    // 同步模式：内联生成全部待处理请求（等于异步模式的工线程 + 帧首套用压缩到一步）。
    void GeneratePendingInline();

    // 新建一页（超过 FONT_MAX_PAGES 时先触发页回收）
    bool EnsureNewPage();

    // 回收一页：按存活 Label 引用计数选页，失效该页字形记录并递增布局代次。
    bool RecyclePage();

private:
    stbtt_fontinfo m_fontInfo;
    // 字体字节用 shared_ptr 持有：在途工线程任务只依赖它，不引用 DynamicFont。
    std::shared_ptr<std::vector<unsigned char>> m_fontData = std::make_shared<std::vector<unsigned char>>();
    // ── 图集分页 ──
    // 页按需追加；新页不改变任何已有字形的 UV / 单元位置，不重建任何 Mesh。
    std::vector<std::shared_ptr<FontPage>> m_pages;
    // 页引用登记（owner = MRLabel this；掩码位 = 该 Label 用到的页）
    std::unordered_map<const void*, uint32_t> m_pageUsage;
    // 本帧被回收且仍被引用的页：帧首隔离解除前不得再装箱（新单元内容会
    // 覆盖仍被引用的旧字形）。零引用页回收后此值为 -1（立即复用）。
    int32_t m_quarantinedPage = -1;

    // 字符缓存（单一参考字号）
    GlyphCache m_glyphCache;

    // ── 异步生成状态（仅主线程读写）──
    std::vector<GlyphRequest> m_pendingRequests;
    uint64_t m_readyEpoch = 1;
    uint64_t m_layoutEpoch = 1;
    bool m_asyncGeneration = false;
    uint32_t m_fontId = 0;

    // ── 统计计数（主线程；汇总见 AccumulateStatistics）──
    uint64_t m_glyphRequests = 0;
    uint64_t m_glyphCacheHits = 0;
    uint64_t m_glyphReadyTotal = 0;
    uint64_t m_glyphFailedTotal = 0;
    uint64_t m_mainThreadGenerateCalls = 0;
    uint64_t m_pagesCreated = 0;
    uint64_t m_pagesRecycled = 0;
    uint64_t m_pendingRequestPeak = 0;

    // 渲染设置
    int32_t m_aaQuality = 1; // 抗锯齿质量（SDF 光栅化下不再使用，保留 API 兼容）
    float m_charSpacing = 0.0f; // 字符间距
    float m_lineSpacing = 0.0f; // 行间距
    SdfMethod m_sdfMethod = SdfMethod::BitmapEdt; // SDF 生成方式
};

using DynamicFontSharedPtr = std::shared_ptr<DynamicFont>;
} // morrow

#endif //DYNAMICFONT_H
