//
// Created by lance on 2026/12/10.
//
// 字形生成工线程池（FONT_ATLAS_PAGING_ASYNC_PROPOSAL.md §4.6）：
//   - 主线程每帧末批量入队只读任务（度量与装箱已在主线程完成）；
//   - 工线程光栅化 coverage + EDT 编码，产出 SDF 字节推入完成队列，
//     并经唤醒回调触发 requestRender（按需渲染模式下补出帧）；
//   - 工线程不访问渲染设备 / 材质 / Mesh，在途任务只持字体字节的 shared_ptr，
//     不引用 DynamicFont 本体；关停顺序见 FontManager::shutdown。
//

#ifndef GLYPHWORKER_H
#define GLYPHWORKER_H

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

struct stbtt_fontinfo; // stb_truetype.h 不在此展开：本头只用到其指针

namespace morrow {

class DynamicFont;

namespace FontUtils { struct EdtWorkspace; }

// 光栅化 + EDT：产出与图集单元对应的 SDF 字节（cellW*cellH）。
// 纯 CPU、只读入参；工线程与 DynamicFont 同步模式共用。
// glyphSdf=false 走 BitmapEdt（coverage + EDT），否则 stbtt_GetGlyphSDF。
// ws 非空时 EDT 暂存走调用方自持的工作区（工线程栈上持有，见 4.1 R3）；
// 为空时走 FontUtils 内部的 thread_local 暂存（仅主线程同步路径）。
bool GenerateGlyphSdf(const stbtt_fontinfo* info, float scale, int glyphIndex,
                      int cellW, int cellH, bool glyphSdf,
                      int spread, int onedge, float pixelDistScale,
                      std::vector<unsigned char>& out,
                      FontUtils::EdtWorkspace* ws = nullptr);

class GlyphWorker {
public:
    struct Task {
        uint32_t fontId = 0;
        int32_t codepoint = 0;
        int32_t glyphIndex = 0;
        int32_t cellW = 0;
        int32_t cellH = 0;
        uint64_t layoutEpoch = 0; // 请求时的布局代次；过期结果被丢弃
        bool glyphSdf = false;    // SdfMethod::GlyphSdf
        // 字体字节：worker 侧 stbtt_fontinfo 依它初始化；shared_ptr 保证在途
        // 任务期间字体数据存活（DynamicFont 析构不影响在途任务）。
        std::shared_ptr<std::vector<unsigned char>> fontData;
    };

    struct Result {
        uint32_t fontId = 0;
        int32_t codepoint = 0;
        int32_t cellW = 0;
        int32_t cellH = 0;
        uint64_t layoutEpoch = 0;
        bool success = false;
        std::vector<unsigned char> bytes; // SDF 字节，失败时为空
    };

    /// threadCount <= 0 时不启动线程（同步模式由 DynamicFont 内联生成）。
    explicit GlyphWorker(int threadCount);

    ~GlyphWorker();

    GlyphWorker(const GlyphWorker&) = delete;
    GlyphWorker& operator=(const GlyphWorker&) = delete;

    /// 主线程帧末：批量入队，一次加锁一次通知。
    void Enqueue(std::vector<Task>&& tasks);

    /// 主线程帧首：一次加锁取走全部结果。
    void CollectResults(std::vector<Result>& out);

    /// 字形结果入队后的唤醒回调（requestRender）；可在任意工线程调用。
    void SetWakeCallback(std::function<void()> callback);

    /// 置停止标志 → 通知 → join。幂等；之后 Enqueue 不再接受任务。
    void Shutdown();

private:
    void WorkerLoop(int index);

    static Result ExecuteTask(const Task& task);

    std::vector<std::thread> m_threads;
    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::vector<Task> m_queue;
    std::vector<Result> m_results;
    std::function<void()> m_wakeCallback;
    bool m_stopping = false;
};

} // namespace morrow

#endif //GLYPHWORKER_H
