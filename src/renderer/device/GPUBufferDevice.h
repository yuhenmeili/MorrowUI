//
// GPUBufferDevice.h — GPU 缓冲区设备接口
//
// 职责：VBO / UBO / SSBO 的创建、更新、绑定、绘制，以及 GPU Fence 资源回收。
// 这是从 RenderDevice 拆分出的子接口，可按需单独依赖。
//

#ifndef MORROW_RENDERER_GPUBUFFERDEVICE_H_
#define MORROW_RENDERER_GPUBUFFERDEVICE_H_

#include <cstdint>
#include <memory>

#include "GpuTypes.h"

namespace morrow {

class GPUBufferDevice {
public:
    virtual ~GPUBufferDevice() = default;

    //---------------------------------------------------VBO---------------------------------------------------
    virtual HwVBO createVBO() = 0;

    virtual void updateVBO(HwGPUProgram program, HwVBO vbo, VBODataSharedPtr vboData) = 0;

    virtual void deleteVBO(HwVBO vbo) = 0;

    virtual void drawVBO(HwVBO vbo, int32_t instanceCount) = 0;

    /// 共享单位四边形 + 硬件实例化绘制（实例数据由实例 arena 绑定区间提供）
    virtual void drawInstancedUnitQuad(int32_t instanceCount) = 0;

    //---------------------------------------------------UBO---------------------------------------------------
    virtual HwUBO createUBO() = 0;

    virtual void updateUBO(HwUBO ubo, std::shared_ptr<UBOData> uboData) = 0;

    virtual void bindUBO(HwGPUProgram program, HwUBO ubo, const std::string& blockName, uint32_t bindingPoint) = 0;

    /// 删除 UBO（设备接口原先缺失，UBO 只能随设备销毁兜底回收；现由资源域
    /// 出口在所有者析构时正常删除）
    virtual void deleteUBO(HwUBO ubo) = 0;

    //---------------------------------------------------实例 arena（SSBO）---------------------------------------------------
    /// 把本提交的整块实例 staging 写入设备持有的实例 arena 当前环形分段。
    /// 设备内部维护一个持久映射 SSBO（3 段 + 每段 fence），缓冲生命周期与
    /// 逻辑批次解耦，批次只负责携带自己在 arena 内的区间。
    virtual void updateSSBOArena(std::shared_ptr<SSBOData> ssboData) = 0;

    /// 绑定实例 arena 当前分段内的子区间（offset/size 相对分段起点）。
    /// 每次 SSBO 批绘制前调用；不重新上传数据。
    virtual void bindSSBOArenaRange(uint32_t bindingPoint, uint32_t offset, uint32_t size) = 0;

    /// 结束一次 arena 提交：为当前分段插入 fence，并推进到下一分段。
    virtual void endSSBOArenaSubmission() = 0;

    /// 关停阶段 2（设备仍存活）：删除设备持有的实例 arena 缓冲与 fence。
    virtual void releaseSSBOArena() = 0;

    /// 实例 arena 子区间偏移对齐（GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT），
    /// 启动期能力查询阶段缓存。
    virtual uint32_t getSSBOOffsetAlignment() const = 0;

    //---------------------------------------------------GPU Fence（用于资源回收）---------------------------------------------------
    /// 在 GPU 命令流中插入 fence，返回不透明句柄（GL 下为 GLsync）。
    virtual void* insertFence() {
        return nullptr;
    }

    /// 等待 fence 完成，timeoutNs 为 0 表示非阻塞。返回 true 表示已完成可安全回收。
    virtual bool waitFence(void* fence, uint64_t timeoutNs) {
        return false;
    }

    virtual void deleteFence(void* fence) {
    }
};

}  // namespace morrow

#endif  // MORROW_RENDERER_GPUBUFFERDEVICE_H_
