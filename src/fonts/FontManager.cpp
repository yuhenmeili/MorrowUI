#include <algorithm>
#include <cstdio>
#include <fstream>
#include <future>
#include <unordered_map>

#include "DynamicFont.h"
#include "GlyphWorker.h"
#include "morrow/Engine.h"
#include "FontManager.h"
#include "GlobalObject.h"
#include "morrow/utils/Log.h"

namespace morrow {
namespace {
// 引擎默认字体：仅中文字体（含 CJK 全字符集，约 8.4MB）。
constexpr const char* kDefaultFontName = "MorrowSansCN1.1-Regular.otf";
constexpr const char* kDefaultFontPath = "assets/fonts/MorrowSansCN1.1-Regular.otf";

std::shared_ptr<std::vector<unsigned char>> readFontFileBytes(const std::string& path) {
    FILE* file = fopen(path.c_str(), "rb");
    if (!file) {
        LOG_E("fail to preload font {}", path);
        return nullptr;
    }
    fseek(file, 0, SEEK_END);
    const long size = ftell(file);
    fseek(file, 0, SEEK_SET);
    if (size <= 0) {
        fclose(file);
        return nullptr;
    }
    auto bytes = std::make_shared<std::vector<unsigned char>>(static_cast<size_t>(size));
    const size_t read = fread(bytes->data(), 1, bytes->size(), file);
    fclose(file);
    if (read != bytes->size()) {
        return nullptr;
    }
    return bytes;
}
} // namespace

struct FontManager::Impl {
    // 字体集：每个 DynamicFont 对应一个字体文件并共享一组分页字形图集。
    std::unordered_map<std::string, DynamicFontSharedPtr> m_fontFamilies;
    // 按文件路径去重：同一路径（即使别名不同）复用同一份字体数据与图集。
    std::unordered_map<std::string, DynamicFontSharedPtr> m_fontsByPath;
    // 按字体 id 索引：工线程结果按 id 路由（id 不复用，迟到结果查不到即丢弃）。
    std::unordered_map<uint32_t, DynamicFontSharedPtr> m_fontsById;

    std::unique_ptr<GlyphWorker> m_worker;
    FontStatistics m_statsCache;

    bool m_defaultFontEnabled = true;
    bool m_preloadStarted = false;
    std::future<std::shared_ptr<std::vector<unsigned char>>> m_preloadFuture;

    DynamicFontSharedPtr createFont(const FontInfo& info) {
        // 图集为固定 1024² 分页（按需增页），不再接受初始尺寸配置
        auto font = std::make_shared<DynamicFont>();
        bool loaded = false;

        // 预读字节就绪时直接接管（零拷贝），避免二次读盘。
        if (m_preloadFuture.valid() && info.path == kDefaultFontPath) {
            auto bytes = m_preloadFuture.get();
            if (bytes && !bytes->empty()) {
                loaded = font->AdoptFontData(std::move(*bytes));
            }
        }
        if (!loaded) {
            loaded = font->LoadFromFile(info.path);
        }
        if (!loaded) {
            return nullptr;
        }
        font->SetAntialiasingQuality(2);
        font->SetCharacterSpacing(0.5f);
        font->SetAsyncGeneration(m_worker != nullptr);
        return font;
    }

    void addFonts(const std::vector<FontInfo>& fontsConfig) {
        for (const auto& info : fontsConfig) {
            if (!info.path.empty()) {
                if (m_fontFamilies.find(info.name) != m_fontFamilies.end()) {
                    LOG_W("font {} already exists, skip loading", info.name);
                    continue;
                }
                auto existing = m_fontsByPath.find(info.path);
                if (existing != m_fontsByPath.end()) {
                    // 同一路径已加载：按别名复用，避免重复读盘与双图集驻留。
                    m_fontFamilies[info.name] = existing->second;
                    LOG_I("font {} reuses already loaded font data of {}", info.name, info.path);
                    continue;
                }
                DynamicFontSharedPtr dynamicFont = createFont(info);
                if (!dynamicFont) {
                    LOG_E("load font {} error", info.path);
                    continue;
                }
                m_fontsById[dynamicFont->GetFontId()] = dynamicFont;
                m_fontFamilies[info.name] = std::move(dynamicFont);
                m_fontsByPath[info.path] = m_fontFamilies[info.name];
            } else {
                LOG_I("fontUrl is empty");
            }
        }
    }

    DynamicFontSharedPtr getFont(const std::string& fontName) {
        if (!fontName.empty()) {
            auto it = m_fontFamilies.find(fontName);
            if (it != m_fontFamilies.end()) {
                return it->second;
            }
        }

        if (m_fontFamilies.empty()) {
            return nullptr;
        }

        return m_fontFamilies.begin()->second;
    }
};

FontManager::FontManager() : m_impl(std::make_unique<Impl>()) {}

FontManager::~FontManager() {
    // 防御性关停：正常路径由 GlobalObject::destroyResources() 先行 shutdown
    shutdown();
}

void FontManager::setDefaultFontEnabled(bool enabled) {
    m_impl->m_defaultFontEnabled = enabled;
}

void FontManager::setGlyphWorkerThreads(int count) {
    if (m_impl->m_worker || count <= 0) {
        return; // 只配置一次；<=0 保持同步模式（不创建工线程）
    }
    m_impl->m_worker = std::make_unique<GlyphWorker>(count);
    LOG_I("glyph worker threads: {}", count);
}

void FontManager::setGlyphWakeCallback(std::function<void()> callback) {
    if (m_impl->m_worker) {
        m_impl->m_worker->SetWakeCallback(std::move(callback));
    }
}

void FontManager::applyAsyncResults() {
    // 帧首：解除上一帧的回收页隔离（同步 / 异步模式都要做）
    for (auto& entry : m_impl->m_fontsById) {
        entry.second->OnFrameBegin();
    }
    if (!m_impl->m_worker) {
        return;
    }
    std::vector<GlyphWorker::Result> results;
    m_impl->m_worker->CollectResults(results);
    if (results.empty()) {
        return;
    }
    // 有结果落盘的字体各递增一次就绪代次（Ready 与 Failed 都要通知，
    // Label 的等待列表据此扫描）
    std::vector<uint32_t> notified;
    for (const auto& result : results) {
        const auto it = m_impl->m_fontsById.find(result.fontId);
        if (it == m_impl->m_fontsById.end()) {
            continue; // 字体已销毁：迟到结果丢弃（id 不复用）
        }
        bool applied = false;
        if (result.success) {
            applied = it->second->ApplyGlyphResult(result.codepoint, result.bytes.data(), result.cellW, result.cellH, result.layoutEpoch);
        }
        if (!applied) {
            it->second->MarkGlyphFailed(result.codepoint);
        }
        if (std::find(notified.begin(), notified.end(), result.fontId) == notified.end()) {
            notified.push_back(result.fontId);
            it->second->NotifyGlyphsReady();
        }
    }
}

const FontStatistics& FontManager::GetStatistics() {
    auto& stats = m_impl->m_statsCache;
    stats = FontStatistics{};
    for (auto& entry : m_impl->m_fontsById) {
        entry.second->AccumulateStatistics(stats);
    }
    return stats;
}

void FontManager::dispatchPendingRequests() {
    if (!m_impl->m_worker) {
        return;
    }
    std::vector<GlyphWorker::Task> tasks;
    for (auto& entry : m_impl->m_fontFamilies) {
        const DynamicFontSharedPtr& font = entry.second;
        auto requests = font->CollectPendingRequests();
        if (requests.empty()) {
            continue;
        }
        const uint32_t fontId = font->GetFontId();
        const auto fontData = font->GetFontData();
        const bool glyphSdf = font->GetSdfMethod() == SdfMethod::GlyphSdf;
        tasks.reserve(tasks.size() + requests.size());
        for (const auto& request : requests) {
            tasks.push_back({fontId, request.codepoint, request.glyphIndex, request.cellW, request.cellH,
                             request.layoutEpoch, glyphSdf, fontData});
        }
    }
    if (!tasks.empty()) {
        m_impl->m_worker->Enqueue(std::move(tasks));
    }
}

void FontManager::shutdown() {
    if (m_impl->m_worker) {
        m_impl->m_worker->Shutdown();
    }
}

void FontManager::prewarmGlyphs(const std::string& fontName, const std::wstring& text, float fontSize) {
    const auto font = m_impl->getFont(fontName);
    if (!font) {
        return;
    }
    for (wchar_t c : text) {
        font->GetGlyph(static_cast<int32_t>(c), fontSize);
    }
    dispatchPendingRequests();
}

void FontManager::preloadDefaultFontAsync() {
    if (!m_impl->m_defaultFontEnabled || m_impl->m_preloadStarted) {
        return;
    }
    m_impl->m_preloadStarted = true;
    m_impl->m_preloadFuture = std::async(std::launch::async, [] {
        return readFontFileBytes(kDefaultFontPath);
    });
}

void FontManager::initialize() {
    if (!m_impl->m_defaultFontEnabled) {
        return;
    }
    FontInfo fontInfo = {
        .name = kDefaultFontName,
        .path = kDefaultFontPath
    };
    addFonts({fontInfo});
}

void FontManager::addFonts(const std::vector<FontInfo>& fontsConfig) {
    m_impl->addFonts(fontsConfig);
}

std::shared_ptr<DynamicFont> fonts_internal::getFont(const std::string& fontName) {
    auto* manager = GlobalObject::getInstance().getFontManager().get();
    return manager ? manager->m_impl->getFont(fontName) : nullptr;
}
}
