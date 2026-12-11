//
// 渲染设备启动配置：由 EngineOptions 携带，经 Platform::initialize →
// RenderingThread → RenderDeviceProxy → GLRenderDevice 一次性下发。
//
// 这些选项只在设备构造期消费一次，不构成运行时可变状态。
//

#ifndef MORROW_RENDERER_RENDERDEVICEOPTIONS_H_
#define MORROW_RENDERER_RENDERDEVICEOPTIONS_H_

#include <cstddef>
#include <cstdint>
#include <string>

namespace morrow {

struct RenderDeviceOptions {
    /// CommandBuffer 单槽容量（字节）。0 = 使用引擎默认（2MB）。
    /// 常驻内存 = 容量 × 环形槽位数（当前 3）。稳态帧命令量通常远小于
    /// 启动帧，量产可按关停日志的高水位汇总调小或调大。溢出时丢弃命令
    /// 并输出 LOG_E，不会越界写。
    size_t commandBufferCapacity = 0;

    /// shader 二进制缓存目录；空字符串 = 跟随平台默认
    /// （QNX: "/var/data/shaders"，桌面平台: 关闭）。
    /// 缓存键为内容哈希：驱动标识 + 完整预处理后源码 + formatVersion。
    /// 修改 shader 源码后哈希自动变化，旧缓存文件自然失效（无需手工重置），
    /// 新缓存以新文件名写入；残留旧文件可定期清理。
    std::string shaderBinaryCacheDir;

    /// 缓存格式版本：源码/驱动已由内容哈希覆盖；此值仅在引擎侧的
    /// 缓存文件布局或 shader 预处理逻辑变更时递增，用于强制全量失效。
    uint32_t shaderCacheFormatVersion = 1;

    /// SSBO 能力预设：-1 = 启动期查询（默认）；0 = 强制关闭；1 = 强制开启。
    /// 车型/SoC 固定时预设可消除启动期主线程↔渲染线程的一次同步往返。
    /// 预设为开启前必须确认目标 GPU 为 ES 3.1+ 且驱动支持 SSBO。
    int32_t ssboSupportPreset = -1;

    /// 帧深度：主线程最多可领先渲染线程的帧数（1~2，环形槽共 3）。
    /// 默认 1：持续交互（拖动列表、跟手动画）期间输入进入命令流后少等
    /// 一帧才上屏（不限帧 + 垂直同步时主线程远快于渲染线程，环总是满的，
    /// 领先 2 帧意味着约 2 帧的额外输入延迟）。环深对吞吐没有贡献
    /// （渲染线程受垂直同步限制），2 留给"帧耗时极不均匀"的平滑场景。
    /// 越界值按 1 处理。
    int32_t maxFramesAhead = 1;
};

} // namespace morrow

#endif // MORROW_RENDERER_RENDERDEVICEOPTIONS_H_
