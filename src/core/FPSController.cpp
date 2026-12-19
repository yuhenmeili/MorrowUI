//
// Created by lance on 24-4-11.
//

#include <thread>
#include "FPSController.h"

#ifdef _WIN32
// Windows 的 sleep_for 按系统时钟节拍（约 15.6 ms）向上取整：60 FPS 的 16.7 ms
// 预算会被睡成 16~31 ms（实测均值约 25 ms，不到 40 FPS）；目标 120 / 160 则
// 都落在 16 ms 上下。改用高精度等待定时器（CREATE_WAITABLE_TIMER_HIGH_RESOLUTION，
// Win10 1803+）。只声明用到的几个 kernel32 函数，不引入 windows.h。
extern "C" {
__declspec(dllimport) void* __stdcall CreateWaitableTimerExW(void* attributes, const wchar_t* name, unsigned long flags,
                                                             unsigned long desiredAccess);
__declspec(dllimport) int __stdcall SetWaitableTimer(void* timer, const long long* dueTime, long period, void* completionRoutine,
                                                     void* argument, int resume);
__declspec(dllimport) unsigned long __stdcall WaitForSingleObject(void* handle, unsigned long milliseconds);
}

namespace {
constexpr unsigned long kTimerAllAccess = 0x001F0003;    // TIMER_ALL_ACCESS
constexpr unsigned long kHighResolutionTimer = 0x0002;   // CREATE_WAITABLE_TIMER_HIGH_RESOLUTION

/// 进程内共用的高精度定时器（手动复位）；系统不支持该标志时为空
void* highResTimer() {
    static void* timer = CreateWaitableTimerExW(nullptr, nullptr, kHighResolutionTimer, kTimerAllAccess);
    return timer;
}

/// 相对等待 seconds 秒；返回 false 表示定时器不可用，调用方回退到 sleep_for
bool waitFor(std::chrono::duration<double> seconds) {
    void* timer = highResTimer();
    if (!timer) {
        return false;
    }
    // 到期时间为负的 100ns 单位表示相对现在
    const long long dueTime = -static_cast<long long>(seconds.count() * 10000000.0 + 0.5);
    if (!SetWaitableTimer(timer, &dueTime, 0, nullptr, nullptr, 0)) {
        return false;
    }
    WaitForSingleObject(timer, 0xFFFFFFFFu); // INFINITE
    return true;
}
} // namespace
#endif

namespace morrow
{

FPSController::FPSController(int32_t fps)
{
    m_fps = fps;
    if (fps > 0) {
        m_frameTime = std::chrono::duration<double>(1.0 / fps);
    }
    m_nextFrameTime = std::chrono::steady_clock::now();
}

void FPSController::sleep()
{
    const auto now = std::chrono::steady_clock::now();
    if (m_fps <= 0) {
        m_nextFrameTime = now;
        return;
    }

    // 下一帧的目标起点按固定节拍推进，而不是"现在 + 剩余时间"：等待总会晚醒
    // 一点，逐帧累加下来长期帧率就低于目标（60 → 58.7）；按节拍推进则本帧多睡
    // 的由下一帧少睡补回，长期平均帧率等于目标值。落后超过一帧（卡顿 / 断点 /
    // 首帧）时重新对齐，不追帧
    auto target = m_nextFrameTime + std::chrono::duration_cast<std::chrono::steady_clock::duration>(m_frameTime);
    if (target < now - m_frameTime) {
        target = now;
    }
    if (now < target) {
#ifdef _WIN32
        const bool waited = waitFor(target - now);
#else
        constexpr bool waited = false;
#endif
        if (!waited) {
            std::this_thread::sleep_for(target - now);
        }
    }
    m_nextFrameTime = target;
}

void FPSController::setFPS(int32_t fps)
{
    m_fps = fps;
    if (fps > 0) {
        m_frameTime = std::chrono::duration<double>(1.0 / fps);
    }
}
} // MORROWGUI
