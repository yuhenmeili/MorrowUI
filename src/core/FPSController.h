//
// Created by lance on 24-4-11.
//

#ifndef MORROW_CORE_FPSCONTROLLER_H_
#define MORROW_CORE_FPSCONTROLLER_H_

#include <chrono>
#include <cstdint>
#include <memory>

namespace morrow
{

class FPSController
{
public:
    /// 目标帧率；<= 0 表示不限帧（sleep 直接返回，用于测真实吞吐）
    explicit FPSController(int32_t fps = 60);

    void sleep();

    void setFPS(int32_t fps);

private:
    int32_t m_fps = 60;
    std::chrono::duration<double> m_frameTime;
    std::chrono::steady_clock::time_point m_nextFrameTime{}; // 下一帧的目标起点
};

using FPSControllerPtr =  std::shared_ptr<FPSController>;

} // MORROWGUI

#endif //MORROW_CORE_FPSCONTROLLER_H_
