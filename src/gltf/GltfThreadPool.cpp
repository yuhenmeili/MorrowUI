//
// GltfThreadPool.cpp — bounded worker pool implementation.
//

#include "GltfThreadPool.h"

#include <exception>
#include <utility>

#include "morrow/utils/Log.h"
#include "ThreadName.h"

namespace morrow {

GltfThreadPool& GltfThreadPool::instance() {
    static GltfThreadPool pool;
    return pool;
}

GltfThreadPool::~GltfThreadPool() {
    joinAll();
}

void GltfThreadPool::submit(std::function<void()> task) {
    if (!task) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_tasks.push_back(std::move(task));
        if (m_threads.empty() && !m_joining) {
            startWorkersLocked();
        }
    }
    m_cv.notify_all();
}

void GltfThreadPool::joinAll() {
    std::vector<std::thread> workers;
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_doneCv.wait(lock, [this] { return m_tasks.empty() && m_active == 0; });
        m_stopping = true;
        m_joining = true;
        workers.swap(m_threads);
    }
    m_cv.notify_all();
    for (auto& worker : workers) {
        if (worker.joinable()) {
            worker.join();
        }
    }
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_stopping = false;
        m_joining = false;
        // join 期间若有新任务，重新拉起工线程继续处理。
        if (!m_tasks.empty() && m_threads.empty()) {
            startWorkersLocked();
            m_cv.notify_all();
        }
    }
}

void GltfThreadPool::startWorkersLocked() {
    m_stopping = false;
    for (size_t i = 0; i < kWorkerCount; ++i) {
        m_threads.emplace_back([this] { workerLoop(); });
    }
}

void GltfThreadPool::workerLoop() {
    SetCurrentThreadName("morrow-gltf");
    for (;;) {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_cv.wait(lock, [this] { return m_stopping || !m_tasks.empty(); });
            if (m_stopping && m_tasks.empty()) {
                return;
            }
            task = std::move(m_tasks.front());
            m_tasks.pop_front();
            ++m_active;
        }

        // 最后一道异常防护：任务自身应处理可预期错误；任何漏网异常都不能
        // 逃出 std::thread（否则进程 terminate）。
        try {
            task();
        } catch (const std::exception& e) {
            LOG_E("GltfThreadPool: worker task threw: {}", e.what());
        } catch (...) {
            LOG_E("GltfThreadPool: worker task threw an unknown exception");
        }

        {
            std::lock_guard<std::mutex> lock(m_mutex);
            --m_active;
            if (m_tasks.empty() && m_active == 0) {
                m_doneCv.notify_all();
            }
        }
    }
}

} // namespace morrow
