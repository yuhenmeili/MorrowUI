//
// Created by lance on 2026/12/10.
//

#include "GlyphWorker.h"

#include <cstring>
#include <exception>
#include <string>
#include <unordered_map>

#include "stb_truetype.h"
#include "DynamicFont.h"
#include "FontUtils.h"
#include "ThreadName.h"
#include "morrow/utils/Log.h"

namespace morrow {

bool GenerateGlyphSdf(const stbtt_fontinfo* info, float scale, int glyphIndex,
                      int cellW, int cellH, bool glyphSdf,
                      int spread, int onedge, float pixelDistScale,
                      std::vector<unsigned char>& out,
                      FontUtils::EdtWorkspace* ws) {
    int width = 0;
    int height = 0;
    int xoff = 0;
    int yoff = 0;
    if (glyphSdf) {
        unsigned char* sdf = stbtt_GetGlyphSDF(info, scale, glyphIndex, spread, static_cast<unsigned char>(onedge), pixelDistScale, &width, &height, &xoff, &yoff);
        if (!sdf) {
            return false;
        }
        out.assign(sdf, sdf + static_cast<size_t>(width) * height);
        stbtt_FreeSDF(sdf, nullptr);
        return width == cellW && height == cellH;
    }
    // BitmapEdt：先按字形框尺寸光栅化（内容在框位图 (0,0)，经典语义），再拷入
    // 单元的 (spread, spread) 处保证四周 spread 完整——shift 不能当平移用，
    // 否则负距离场被裁剪、笔画顶缘渲染成"两头细中间粗"（详见 DynamicFont 注释）。
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    stbtt_GetGlyphBitmapBox(info, glyphIndex, scale, scale, &x0, &y0, &x1, &y1);
    const int boxWidth = x1 - x0;
    const int boxHeight = y1 - y0;
    if (boxWidth <= 0 || boxHeight <= 0) {
        return false;
    }
    if (cellW != boxWidth + spread * 2 || cellH != boxHeight + spread * 2) {
        return false; // 与主线程装箱时不一致的单元尺寸：任务过期，防御
    }
    std::vector<unsigned char> coverage(static_cast<size_t>(cellW) * cellH, 0);
    std::vector<unsigned char> glyphCoverage(static_cast<size_t>(boxWidth) * boxHeight);
    stbtt_MakeGlyphBitmap(info, glyphCoverage.data(), boxWidth, boxHeight, boxWidth, scale, scale, glyphIndex);
    for (int row = 0; row < boxHeight; ++row) {
        std::memcpy(coverage.data() + (static_cast<size_t>(row + spread) * cellW + spread),
                    glyphCoverage.data() + static_cast<size_t>(row) * boxWidth, static_cast<size_t>(boxWidth));
    }
    // encodeGlyphSdf：自动选择等价快路径（MORROW_SDF_FAST=0 回退参照实现；
    // MORROW_SDF_FAST_COMPARE=1 在线逐字节比对）；ws 非空走调用方自持工作区
    if (ws) {
        FontUtils::encodeGlyphSdf(coverage.data(), cellW, cellH, onedge, pixelDistScale, out, *ws);
    } else {
        FontUtils::encodeGlyphSdf(coverage.data(), cellW, cellH, onedge, pixelDistScale, out);
    }
    return true;
}

GlyphWorker::GlyphWorker(int threadCount) {
    for (int i = 0; i < threadCount; ++i) {
        m_threads.emplace_back([this, i] { WorkerLoop(i); });
    }
}

GlyphWorker::~GlyphWorker() {
    Shutdown();
}

void GlyphWorker::Enqueue(std::vector<Task>&& tasks) {
    if (tasks.empty()) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_stopping) {
            return;
        }
        if (m_queue.empty()) {
            m_queue = std::move(tasks);
        } else {
            m_queue.insert(m_queue.end(), std::make_move_iterator(tasks.begin()), std::make_move_iterator(tasks.end()));
        }
    }
    m_cv.notify_one();
}

void GlyphWorker::CollectResults(std::vector<Result>& out) {
    std::lock_guard<std::mutex> lock(m_mutex);
    out.swap(m_results);
}

void GlyphWorker::SetWakeCallback(std::function<void()> callback) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_wakeCallback = std::move(callback);
}

void GlyphWorker::Shutdown() {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_stopping) {
            return;
        }
        m_stopping = true;
        m_queue.clear();
    }
    m_cv.notify_all();
    for (auto& thread : m_threads) {
        if (thread.joinable()) {
            thread.join();
        }
    }
    m_threads.clear();
    // 在途结果随字体一起废弃（关停协议阶段 2：工线程先于字体管理器拆除）。
    std::lock_guard<std::mutex> lock(m_mutex);
    m_results.clear();
}

void GlyphWorker::WorkerLoop(int index) {
    const std::string threadName = "morrow-glyph" + std::to_string(index);
    SetCurrentThreadName(threadName.c_str());
    // 每线程一份 stbtt_fontinfo 缓存与 EDT 暂存工作区。
    // 缓存必须与字体字节的存活状态绑定：stbtt_fontinfo 内部保存 data 指针，
    // 字体卸载后若新字体复用了同一个 vector 地址，旧条目会指向已释放内存。
    // 因此缓存项只保留字体的 weak_ptr，并在命中时校验 owner 与 data 指针；
    // 失效条目重新 stbtt_InitFont，不额外持有整份字体字节。
    // 必须是 WorkerLoop 的栈上对象而非 thread_local：MinGW GCC 13.1（posix
    // 模型）在同线程多个带析构 thread_local 的退出析构上崩溃（堆损坏，
    // 评估文档 4.1 R3）。栈对象随本函数返回即析构，早于 libstdc++ 的线程
    // 退出 TLS 清理，完全不依赖工具链对 thread_local 析构的支持。
    struct CachedFont {
        std::weak_ptr<std::vector<unsigned char>> owner;
        const unsigned char* data = nullptr;
        stbtt_fontinfo info{};
    };
    std::unordered_map<const void*, CachedFont> fontCache;
    FontUtils::EdtWorkspace workspace;
    for (;;) {
        Task task;
        std::function<void()> wake;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_cv.wait(lock, [this] { return m_stopping || !m_queue.empty(); });
            if (m_stopping && m_queue.empty()) {
                return;
            }
            task = std::move(m_queue.back());
            m_queue.pop_back();
            wake = m_wakeCallback;
        }
        Result result;
        result.fontId = task.fontId;
        result.codepoint = task.codepoint;
        result.cellW = task.cellW;
        result.cellH = task.cellH;
        result.layoutEpoch = task.layoutEpoch;
        try {
            if (task.fontData && !task.fontData->empty()) {
                const void* const cacheKey = task.fontData.get();
                stbtt_fontinfo* cachedInfo = nullptr;
                if (const auto it = fontCache.find(cacheKey); it != fontCache.end()) {
                    const auto owner = it->second.owner.lock();
                    if (owner && owner.get() == task.fontData.get() && it->second.data == task.fontData->data()) {
                        cachedInfo = &it->second.info;
                    }
                }
                if (!cachedInfo) {
                    // 字体已卸载（weak_ptr 失效）或同一 vector 的数据已重分配：
                    // 丢弃所有失效项后再按当前字体重建本条缓存。
                    for (auto it = fontCache.begin(); it != fontCache.end();) {
                        if (it->second.owner.expired())
                            it = fontCache.erase(it);
                        else
                            ++it;
                    }
                    stbtt_fontinfo info {};
                    if (!stbtt_InitFont(&info, task.fontData->data(), 0)) {
                        LOG_E("GlyphWorker: stbtt_InitFont failed for font {}", task.fontId);
                    } else {
                        CachedFont& entry = fontCache[cacheKey];
                        entry.owner = task.fontData;
                        entry.data = task.fontData->data();
                        entry.info = info;
                        cachedInfo = &entry.info;
                    }
                }
                if (cachedInfo) {
                    const float scale = stbtt_ScaleForMappingEmToPixels(cachedInfo, DynamicFont::REFERENCE_FONT_SIZE);
                    if (GenerateGlyphSdf(cachedInfo, scale, task.glyphIndex, task.cellW, task.cellH, task.glyphSdf,
                                         DynamicFont::SDF_SPREAD, DynamicFont::SDF_ONEDGE, DynamicFont::SDF_PIXEL_DIST_SCALE,
                                         result.bytes, &workspace)) {
                        result.success = true;
                    }
                }
            }
        } catch (const std::exception& e) {
            // 单个任务失败不得拖垮线程：按 Failed 处理（只报一次错，见 MarkGlyphFailed）
            LOG_E("GlyphWorker: task for U+{:X} threw: {}", task.codepoint, e.what());
            result.bytes.clear();
        } catch (...) {
            LOG_E("GlyphWorker: task for U+{:X} threw an unknown exception", task.codepoint);
            result.bytes.clear();
        }
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_results.push_back(std::move(result));
        }
        if (wake) {
            wake(); // requestRender：按需渲染模式下字形就绪补出帧
        }
    }
}

} // namespace morrow
