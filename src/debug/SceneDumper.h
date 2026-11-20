#ifndef MORROW_SCENE_DUMPER_H
#define MORROW_SCENE_DUMPER_H

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "morrow/Window.h"

namespace morrow {
namespace sceneDump {

/// 本进程 pid（触发文件寻址 / 日志提示用）。
uint32_t processId();

/// 检查并消费外部触发文件（替代信号通道：不占用宿主信号、无 EINTR
/// 风险、可按 pid 寻址）。命中 directory/trigger（广播：该目录下所有
/// 启用 dump 的进程都响应）或 directory/trigger-<pid>（寻址：仅本进程）
/// 即删除该文件并返回 true，由 Engine 主循环在下一帧 dump（主线程空闲
/// 等待超时 1/60s，延迟上限约一帧）。每帧调用一次，开销一次 stat 量级；
/// 文件删除失败（非 not_found，如权限问题）会禁用轮询并打 LOG_E，
/// 防止每帧重 dump 刷盘。仅主线程调用。
bool consumeTriggerFile(const std::string& directory);

/// 线程安全置一次 dump 请求（Engine::requestSceneDump 用）。
void requestDump();

/// 消费一次 dump 请求（仅 Engine 主循环调用）。
bool consumeRequest();

/// 遍历各窗口 Scene2D 根下的 Widget 树，把每个 Widget 的类型/名称/显隐/
/// 变换/组件列表/控件详情写成 JSON 到 directory（文件名带时间戳+帧号，
/// 重名自动追加序号，不覆盖）。仅主线程调用（Widget/Component 为主线程
/// 可写对象）；dump 是一次性遍历写盘，不建立常驻场景快照。
bool writeSceneDump(const std::vector<std::shared_ptr<Window>>& windows,
                    uint64_t frame,
                    const std::string& directory);

} // namespace sceneDump
} // namespace morrow

#endif // MORROW_SCENE_DUMPER_H
