//
// GPUResourceDomain.h — GPU 资源域：设备层之外所有 GPU 删除命令的唯一出口。
//
// 方案 A 的核心组件（docs/road_map/GPU_RESOURCE_LIFECYCLE_PROPOSAL.md §3.2）：
// "设备在：转发设备；已关停：计数并丢弃" 的判断逻辑只写在这一处，
// 各资源类析构不再各自判空、不再静默跳过。
//
// 生存期设计：进程级（函数级 static）、不拥有任何 GPU 资源、不起线程，
// 因此任意析构顺序下安全；close() 由 ~Engine 阶段 5 在设备销毁后调用，
// 此后语义固定为"计数并丢弃"。
//

#ifndef MORROW_RENDERER_GPU_RESOURCE_DOMAIN_H_
#define MORROW_RENDERER_GPU_RESOURCE_DOMAIN_H_

#include <atomic>
#include <cstdint>

#include "morrow/ResourceHandle.h"

namespace morrow {
class GPUResourceDomain {
public:
    static GPUResourceDomain& current();

    // 与设备接口一一对应的删除出口。设备存活：转发设备（单线程直通 /
    // 多线程入队，命令流不变）；设备已拆除或 close() 之后：计数并丢弃。
    void deleteVBO(HwVBO handle);

    void deleteTexture2D(HwTexture2D handle);

    void deleteUBO(HwUBO handle);

    void deleteSSBO(HwSSBO handle);

    void deleteGPUProgram(HwGPUProgram handle);

    void deleteRenderTarget(HwRenderTarget handle);

    /// 设备关停后被丢弃的删除命令总数（诊断）
    uint32_t pendingDeleteCount() const {
        return m_pendingDeleteCount.load(std::memory_order_relaxed);
    }

    /// 设备销毁后调用（~Engine 阶段 5）；此后所有 delete 均为带计数的空操作。
    /// 幂等。
    void close();

private:
    GPUResourceDomain() = default;

    /// 设备存活 → 执行 f(device) 并返回 true；否则计数丢弃并返回 false
    template <typename F>
    bool dispatch(F&& f);

    void countDropped();

    std::atomic<uint32_t> m_pendingDeleteCount{0};
    std::atomic<bool> m_loggedFirstDrop{false};
    std::atomic<bool> m_closed{false};
};
} // namespace morrow

#endif //MORROW_RENDERER_GPU_RESOURCE_DOMAIN_H_