//
// ThreadName — 实现（评估文档 4.4-7：全仓此前无任何线程命名）
//

#include "ThreadName.h"

#include "morrow/utils/Log.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <pthread.h>
#endif

namespace morrow {

void SetCurrentThreadName(const char* name) {
    if (!name || !*name) {
        return;
    }
#if defined(_WIN32)
    wchar_t wide[64];
    const int converted = MultiByteToWideChar(CP_UTF8, 0, name, -1, wide, 64);
    if (converted <= 0) {
        LOG_W("SetThreadDescription: convert name '{}' failed", name);
        return;
    }
    // 用 SUCCEEDED 而非 == S_OK：实测部分环境返回 0x10000000（非标准值）
    // 但名字已生效（GetThreadDescription 可取回）
    if (!SUCCEEDED(SetThreadDescription(GetCurrentThread(), wide))) {
        LOG_W("SetThreadDescription({}) failed", name);
    }
#else
    if (pthread_setname_np(pthread_self(), name) != 0) {
        LOG_W("pthread_setname_np({}) failed", name);
    }
#endif
}

} // namespace morrow
