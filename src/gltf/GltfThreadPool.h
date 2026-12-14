//
// GltfThreadPool — bounded worker pool for asynchronous glTF parsing.
//
// 固定 2 条工线程，任务按 FIFO 处理；解析与用户回调均在 worker 内执行。
// joinAll() 等待队列与在途任务全部完成后停止并 join 工作线程，join 期间
// 新提交的任务会在 join 结束后自动拉起新的工作线程继续处理。
//

#ifndef MORROW_GUI_GLTFTHREADPOOL_H
#define MORROW_GUI_GLTFTHREADPOOL_H

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace morrow {

class GltfThreadPool {
public:
    static constexpr size_t kWorkerCount = 2;

    static GltfThreadPool& instance();

    /// 提交一个任务（可从任意线程调用）。空任务直接忽略。
    void submit(std::function<void()> task);

    /// 等待所有已提交任务执行完（含排队任务），然后停止并 join 工线程。
    /// 幂等；可在 join 期间继续 submit，任务会排队并在 join 完成后继续执行。
    void joinAll();

private:
    GltfThreadPool() = default;
    ~GltfThreadPool();

    GltfThreadPool(const GltfThreadPool&) = delete;
    GltfThreadPool& operator=(const GltfThreadPool&) = delete;

    void startWorkersLocked();
    void workerLoop();

    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::condition_variable m_doneCv;
    std::deque<std::function<void()>> m_tasks;
    std::vector<std::thread> m_threads;
    size_t m_active = 0;
    bool m_stopping = false;
    bool m_joining = false;
};

} // namespace morrow

#endif // MORROW_GUI_GLTFTHREADPOOL_H
