// 进程级静态持有 OffscreenRenderTarget 探针（提案 §6.2 第 1 步验收用例）。
//
// 场景：一个进程级（函数级 static）对象持有 OffscreenRenderTarget 且不在
// 引擎关停前 destroy —— 该对象的析构发生在引擎与设备拆除之后。
//
// 预期（实施方案 A 后）：进程退出码 0。
//   - 阶段 4 关停审计会如实报告 1 个 renderTarget + 1 个 texture2D 存活
//    （应用侧泄漏，审计职责所在）；
//   - 该对象随后析构，~OffscreenRenderTarget 经资源域出口发出删除命令，
//     设备已拆除 → 计数丢弃（pendingDeleteCount 增加），不再段错误。
// 迁移前表现：进程退出阶段 ~OffscreenRenderTarget 经 RENDERINGTHREAD 宏
// 解引用已销毁的设备 → 段错误（该释放点无防护）。

#include "morrow/Engine.h"
#include "OffscreenRenderTarget.h"

#include <cstdio>

using namespace morrow;

// 模拟"应用侧进程级缓存持有 GPU 资源所有者"的违规形态
struct StaticHolder {
    OffscreenRenderTarget rt;
    ~StaticHolder() { /* 不做任何销毁，让析构走资源域出口 */ }
};

static StaticHolder& holder() {
    static StaticHolder instance;
    return instance;
}

int main() {
    {
        EngineOptions options;
        options.maxFrames = 5;
        options.targetFPS = 0;
        EngineSharedPtr engine = std::make_shared<Engine>(options);
        holder().rt.create(64, 64); // 触碰 GPU 资源（创建 RT + 颜色纹理）
        engine->render();
        engine.reset(); // 引擎关停：阶段 4 审计将报告 RT/texture 违规，阶段 5 关闭资源域
    }
    // holder() 的 static 实例在 main 返回后（进程退出阶段）才析构，
    // ~OffscreenRenderTarget 的删除命令此时应被资源域计数丢弃，进程正常退出。
    std::printf("PROBE: static ORT survived engine shutdown; exiting\n");
    std::fflush(stdout);
    return 0;
}
