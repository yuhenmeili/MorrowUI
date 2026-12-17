#define STB_TRUETYPE_IMPLEMENTATION
#include "DynamicFont.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "FontUtils.h"
#include "GlyphWorker.h"
#include "morrow/FontStatistics.h"
#include "morrow/utils/Log.h"

namespace morrow {
namespace {
// 进程内字体 id：结果按 id 路由，不复用（DynamicFont 析构后迟到的结果按
// id 查不到字体而丢弃）。
std::atomic<uint32_t> g_nextFontId{1};
} // namespace

DynamicFont::DynamicFont(int32_t initialAtlasSize) {
    // 图集改为固定分页后 initialAtlasSize 不再生效（页尺寸 = FONT_PAGE_SIZE）。
    // 参数保留以兼容既有调用点；页在首个字形到来时才创建。
    (void)initialAtlasSize;
    m_fontId = g_nextFontId.fetch_add(1, std::memory_order_relaxed);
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

    m_fontData->resize(size);
    fread(m_fontData->data(), 1, size, file);
    fclose(file);

    m_sdfMethod = method;
    return InitializeFont();
}

bool DynamicFont::LoadFromMemory(const unsigned char* data, size_t size, SdfMethod method) {
    m_fontData->assign(data, data + size);
    m_sdfMethod = method;
    return InitializeFont();
}

bool DynamicFont::AdoptFontData(std::vector<unsigned char>&& data, SdfMethod method) {
    if (data.empty()) {
        return false;
    }
    m_fontData = std::make_shared<std::vector<unsigned char>>(std::move(data));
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
    if (it != cache.glyphs.end()) {
        ++m_glyphCacheHits;
    } else {
        // 请求新的字形：度量 + 装箱在主线程完成，光栅化交给工线程（或同步内联）
        ++m_glyphRequests;
        RequestGlyph(codepoint, cache);
        it = cache.glyphs.find(codepoint);
        if (it != cache.glyphs.end() && it->second.state == GlyphState::Pending && !m_asyncGeneration) {
            GeneratePendingInline();
        }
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
    if (!stbtt_InitFont(&m_fontInfo, m_fontData->data(), 0)) {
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

bool DynamicFont::RequestGlyph(int32_t codepoint, GlyphCache& cache) {
    FontGlyph glyph;
    glyph.codepoint = codepoint;
    const int glyphIndex = stbtt_FindGlyphIndex(&m_fontInfo, codepoint);
    // 获取字形度量（主线程，约 2µs/字）
    int advance = 0, lsb = 0, x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    stbtt_GetGlyphHMetrics(&m_fontInfo, glyphIndex, &advance, &lsb);
    stbtt_GetGlyphBitmapBox(&m_fontInfo, glyphIndex, cache.scale, cache.scale, &x0, &y0, &x1, &y1);
    glyph.advance = advance * cache.scale;
    if (x1 - x0 <= 0 || y1 - y0 <= 0) {
        // 空格等不可见字符：无纹理内容，直接就绪。不装箱、不写几何与 UV，
        // 记录里只留 advance，width = height = 0（FontGlyph 零默认值）——
        // createTextMesh 据此不出 quad
        glyph.generated = true;
        glyph.state = GlyphState::Ready;
        cache.glyphs[codepoint] = glyph;
        return true;
    }
    // 单元尺寸 = 字形框 ± SDF_SPREAD；bearing 用字形框原点（含 spread 偏移），
    // 光栅化语义与放置错位修复见 GlyphWorker::GenerateGlyphSdf 注释。
    const int sdfWidth = (x1 - x0) + SDF_SPREAD * 2;
    const int sdfHeight = (y1 - y0) + SDF_SPREAD * 2;
    const int sdfXoff = x0 - SDF_SPREAD;
    const int sdfYoff = y0 - SDF_SPREAD;
    glyph.bearingX = static_cast<float>(sdfXoff);
    glyph.bearingY = static_cast<float>(sdfYoff);
    glyph.width = static_cast<float>(sdfWidth);
    glyph.height = static_cast<float>(sdfHeight);
    // 装箱：从最新页往回扫描（回收刚发生时旧页可能仍有零散空间；TryPlace
    // 失败不污染游标，扫描无副作用），放不下就新建页，页满则回收引用最少的页。
    // 装箱只决定几何——新页 / 回收都不改变任何已有字形的 UV / 单元位置，
    // 不触发任何 Mesh 重建；页在首个字形到来时才创建。
    int32_t cellX = 0;
    int32_t cellY = 0;
    int32_t targetIndex = -1;
    for (int32_t i = static_cast<int32_t>(m_pages.size()) - 1; i >= 0; --i) {
        if (i == m_quarantinedPage) {
            continue; // 本帧隔离：不可装箱
        }
        if (m_pages[i]->TryPlace(sdfWidth, sdfHeight, cellX, cellY)) {
            targetIndex = i;
            break;
        }
    }
    if (targetIndex < 0) {
        if (EnsureNewPage()) {
            targetIndex = static_cast<int32_t>(m_pages.size()) - 1;
            if (!m_pages[targetIndex]->TryPlace(sdfWidth, sdfHeight, cellX, cellY)) {
                // TryPlace 已挡掉超过页尺寸的单元，此处防御
                LOG_E("glyph {} cell {}x{} does not fit a {}px atlas page",
                      codepoint, sdfWidth, sdfHeight, FONT_PAGE_SIZE);
                return false;
            }
        } else if (!RecyclePage()) {
            return false; // 页满且无可回收页
        } else {
            // 回收后重扫：回收页可能处于隔离（仍被引用），其余页可能仍有空间
            for (int32_t i = static_cast<int32_t>(m_pages.size()) - 1; i >= 0; --i) {
                if (i == m_quarantinedPage) {
                    continue;
                }
                if (m_pages[i]->TryPlace(sdfWidth, sdfHeight, cellX, cellY)) {
                    targetIndex = i;
                    break;
                }
            }
            if (targetIndex < 0) {
                // 隔离解除（下一帧帧首）后由下次布局重试；不落记录
                return false;
            }
        }
    }
    // 几何与 UV 此刻就已确定，后续不会再变；纹素内容待工线程产出
    glyph.page = targetIndex;
    glyph.cellX = cellX;
    glyph.cellY = cellY;
    glyph.texCoordX = static_cast<float>(cellX) / FONT_PAGE_SIZE;
    glyph.texCoordY = static_cast<float>(cellY) / FONT_PAGE_SIZE;
    glyph.texCoordWidth = static_cast<float>(sdfWidth) / FONT_PAGE_SIZE;
    glyph.texCoordHeight = static_cast<float>(sdfHeight) / FONT_PAGE_SIZE;
    glyph.generated = true;
    glyph.state = GlyphState::Pending;
    cache.glyphs[codepoint] = glyph;
    m_pendingRequests.push_back({codepoint, glyphIndex, sdfWidth, sdfHeight, m_layoutEpoch});
    m_pendingRequestPeak = std::max(m_pendingRequestPeak, static_cast<uint64_t>(m_pendingRequests.size()));
    return true;
}

void DynamicFont::GeneratePendingInline() {
    // 同步模式（fontGlyphThreads = 0）：在调用线程生成，行为等价于
    // "工线程产出 + 帧首套用"压缩到一步，用于调试 / 单核目标 / 截图自动化。
    if (m_pendingRequests.empty()) {
        return;
    }
    bool any = false;
    for (const auto& request : m_pendingRequests) {
        ++m_mainThreadGenerateCalls;
        std::vector<unsigned char> bytes;
        if (GenerateGlyphSdf(&m_fontInfo, m_glyphCache.scale, request.glyphIndex, request.cellW, request.cellH,
                             m_sdfMethod == SdfMethod::GlyphSdf, SDF_SPREAD, SDF_ONEDGE, SDF_PIXEL_DIST_SCALE, bytes) &&
            ApplyGlyphResult(request.codepoint, bytes.data(), request.cellW, request.cellH, request.layoutEpoch)) {
            any = true;
        } else {
            MarkGlyphFailed(request.codepoint);
        }
    }
    m_pendingRequests.clear();
    if (any) {
        NotifyGlyphsReady();
    }
}

std::vector<DynamicFont::GlyphRequest> DynamicFont::CollectPendingRequests() {
    std::vector<GlyphRequest> out;
    out.swap(m_pendingRequests);
    return out;
}

bool DynamicFont::ApplyGlyphResult(int32_t codepoint, const unsigned char* bytes, int32_t cellW, int32_t cellH, uint64_t layoutEpoch) {
    const auto it = m_glyphCache.glyphs.find(codepoint);
    if (it == m_glyphCache.glyphs.end()) {
        return false; // 字体侧无此请求（正常不会发生）
    }
    FontGlyph& glyph = it->second;
    if (glyph.state != GlyphState::Pending) {
        return false; // 已 Ready / Failed：重复结果，丢弃
    }
    if (layoutEpoch != m_layoutEpoch) {
        // 页已回收（布局代次过期）：结果丢弃，字形记录已随回收失效
        return false;
    }
    if (!bytes || cellW <= 0 || cellH <= 0) {
        return false;
    }
    if (glyph.page < 0 || glyph.page >= static_cast<int32_t>(m_pages.size())) {
        return false;
    }
    // 写入页镜像并扩大脏矩形；GPU 上传惰性发生在页纹理被材质绑定时
    //（FontPage::render），此处不触发任何 GL 调用。
    m_pages[static_cast<size_t>(glyph.page)]->WriteCell(glyph.cellX, glyph.cellY, cellW, cellH, bytes);
    glyph.state = GlyphState::Ready;
    ++m_glyphReadyTotal;
    return true;
}

void DynamicFont::MarkGlyphFailed(int32_t codepoint) {
    const auto it = m_glyphCache.glyphs.find(codepoint);
    if (it == m_glyphCache.glyphs.end() || it->second.state != GlyphState::Pending) {
        return;
    }
    it->second.state = GlyphState::Failed;
    ++m_glyphFailedTotal;
    // 只报一次错：state 已非 Pending，重复结果不再进入本分支
    LOG_E("glyph generation failed for codepoint {} (treated as invisible)", codepoint);
}

bool DynamicFont::EnsureNewPage() {
    if (static_cast<int32_t>(m_pages.size()) >= FONT_MAX_PAGES) {
        return false; // 页满：调用方走 RecyclePage
    }
    m_pages.push_back(std::make_shared<FontPage>(FONT_PAGE_SIZE));
    ++m_pagesCreated;
    return true;
}

bool DynamicFont::RecyclePage() {
    // 选页：存活 Label 引用数最小的页（并列取最早创建）；跳过仍隔离的页。
    // 常显文字的 Mesh 建成后长期不重建，按"最近使用帧号"会把热页误判为冷页，
    // 引用计数没有这个问题——没有存活 Label 引用的页优先回收，对画面无感。
    int32_t victim = -1;
    uint32_t victimRefs = 0;
    for (int32_t i = 0; i < static_cast<int32_t>(m_pages.size()); ++i) {
        if (i == m_quarantinedPage) {
            continue;
        }
        const uint32_t mask = 1u << i;
        uint32_t refs = 0;
        for (const auto& entry : m_pageUsage) {
            if (entry.second & mask) {
                ++refs;
            }
        }
        if (victim < 0 || refs < victimRefs) {
            victim = i;
            victimRefs = refs;
        }
    }
    if (victim < 0) {
        LOG_E("font atlas pages exhausted ({} pages x {}px per font, all quarantined)", FONT_MAX_PAGES, FONT_PAGE_SIZE);
        return false;
    }
    // 失效该页全部字形记录；Label 经布局代次感知并重新布局 / 重新请求这些字
    for (auto it = m_glyphCache.glyphs.begin(); it != m_glyphCache.glyphs.end();) {
        if (it->second.page == victim) {
            it = m_glyphCache.glyphs.erase(it);
        } else {
            ++it;
        }
    }
    m_pages[victim]->ResetPacking();
    // 零引用页立即复用；仍被引用的页隔离到下一帧帧首（Mesh 还引用旧单元，
    // 立即复用会显示一帧错误内容）
    m_quarantinedPage = victimRefs > 0 ? victim : -1;
    ++m_layoutEpoch;
    ++m_pagesRecycled;
    return true;
}

void DynamicFont::AccumulateStatistics(FontStatistics& out) const {
    out.glyphRequests += m_glyphRequests;
    out.glyphCacheHits += m_glyphCacheHits;
    out.glyphReadyTotal += m_glyphReadyTotal;
    out.glyphFailedTotal += m_glyphFailedTotal;
    out.mainThreadGenerateCalls += m_mainThreadGenerateCalls;
    out.pageCount += static_cast<uint32_t>(m_pages.size());
    out.pagesCreated += m_pagesCreated;
    out.pagesRecycled += m_pagesRecycled;
    out.pendingRequestPeak = std::max(out.pendingRequestPeak, m_pendingRequestPeak);
    for (const auto& page : m_pages) {
        out.uploadCount += page->GetUploadCount();
        out.uploadBytes += page->GetUploadBytes();
    }
}
} // morrow
