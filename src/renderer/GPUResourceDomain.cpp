//
// GPUResourceDomain.cpp — GPU 资源域实现
//

#include "GPUResourceDomain.h"

#include "GlobalObject.h"
#include "RenderDeviceProxy.h"
#include "morrow/utils/Log.h"

namespace morrow {
GPUResourceDomain& GPUResourceDomain::current() {
    static GPUResourceDomain domain;
    return domain;
}

template <typename F>
bool GPUResourceDomain::dispatch(F&& f) {
    if (!m_closed.load(std::memory_order_acquire)) {
        const auto renderingThread = GlobalObject::getInstance().getRenderingThread();
        if (renderingThread) {
            const auto& device = renderingThread->getDevice();
            if (device) {
                f(device.get());
                return true;
            }
        }
    }
    countDropped();
    return false;
}

void GPUResourceDomain::countDropped() {
    // 违规可见化（对照 3190a71 防护的"静默化"缺陷）：丢弃不再无声，首次丢弃
    // 即告警；总数经 pendingDeleteCount() 在关停路径输出。
    const bool firstDrop = !m_loggedFirstDrop.exchange(true, std::memory_order_relaxed);
    if (firstDrop) {
        LOG_W("GPUResourceDomain: device is down, dropping GPU delete commands " "(resource outlived the engine; count via pendingDeleteCount())");
    }
    m_pendingDeleteCount.fetch_add(1, std::memory_order_relaxed);
}

void GPUResourceDomain::deleteVBO(HwVBO handle) {
    if (!handle.isValid())
        return;
    dispatch([handle](RenderDeviceProxy* device) {
        device->deleteVBO(handle);
    });
}

void GPUResourceDomain::deleteTexture2D(HwTexture2D handle) {
    if (!handle.isValid())
        return;
    dispatch([handle](RenderDeviceProxy* device) {
        device->deleteTexture2D(handle);
    });
}

void GPUResourceDomain::deleteUBO(HwUBO handle) {
    if (!handle.isValid())
        return;
    dispatch([handle](RenderDeviceProxy* device) {
        device->deleteUBO(handle);
    });
}

void GPUResourceDomain::deleteSSBO(HwSSBO handle) {
    if (!handle.isValid())
        return;
    dispatch([handle](RenderDeviceProxy* device) {
        device->deleteSSBO(handle);
    });
}

void GPUResourceDomain::deleteGPUProgram(HwGPUProgram handle) {
    if (!handle.isValid())
        return;
    dispatch([handle](RenderDeviceProxy* device) {
        device->deletGPUProgram(handle);
    });
}

void GPUResourceDomain::deleteRenderTarget(HwRenderTarget handle) {
    if (!handle.isValid())
        return;
    dispatch([handle](RenderDeviceProxy* device) {
        device->deleteRenderTarget(handle);
    });
}

void GPUResourceDomain::close() {
    m_closed.store(true, std::memory_order_release);
}
} // namespace morrow