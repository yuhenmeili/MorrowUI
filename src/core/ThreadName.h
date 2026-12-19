//
// ThreadName — 当前线程调试命名（内部能力，不进公共 API）。
//
// 车机上用 slay / hogs / tracing 定位时区分服务线程；QNX 自适应分区
// 按线程设优先级也依赖可辨识的线程名（评估文档 4.4-7）。
//

#ifndef MORROW_CORE_THREADNAME_H_
#define MORROW_CORE_THREADNAME_H_

namespace morrow {

/// 为"调用线程"设置调试名（须在目标线程内部调用）。
/// Windows 走 SetThreadDescription（Win10 1607+），QNX / Linux 走
/// pthread_setname_np；不支持或失败时尽力而为，不影响运行。
/// 建议长度 ≤ 15 字符（Linux pthread 限制含 NUL 共 16 字节）。
void SetCurrentThreadName(const char* name);

} // namespace morrow

#endif // MORROW_CORE_THREADNAME_H_
