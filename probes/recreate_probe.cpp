// 同进程重建探针（提案附录 A 的验收用例，决策点 1 = 明确禁止）。
//
// 连续两轮：创建引擎 → 放一张 MRImage（触发缺省白纹理）→ 渲染 10 帧 →
// 末帧截图 → 正常析构。
//
// 预期（实施方案 A 后）：
//   第 1 轮：渲染、析构、退出正常；
//   第 2 轮：构造抛 std::runtime_error（确定性报错，替代原 Engine.cpp:60 的
//            段错误）——本探针捕获后以退出码 0 结束。
// 迁移前表现：第 2 轮构造段错误（进程 139/0xC0000005）。

#include "morrow/Engine.h"
#include "morrow/base/Transform.h"
#include "morrow/elements/MRImage.h"

#include <cstdio>
#include <stdexcept>
using namespace morrow;

static void runRound(int round, uint32_t frames) {
    EngineOptions options;
    options.maxFrames = frames;
    options.targetFPS = 0;
    EngineSharedPtr engine = std::make_shared<Engine>(options);
    auto scene = engine->getWindow()->scene2D();
    auto image = MRImage::create();
    image->getComponent<Transform>()->setSize(200.0f, 200.0f);
    scene->addChild(image);
    // 注意：事件槽不得捕获 engine（会形成引用环，引擎不再析构，问题被掩盖）。
    // frameState 与 conn 放进块作用域：EventConnection 内部保留 lambda 拷贝
    //（捕获 frameState，frameState 又持 BatchManager，其帧内 RenderItem 持
    // 材质/纹理强引用）——连接对象活多久，这条链就活多久。任何活得比引擎
    // 久的引用都会使其 GPU 资源删除被资源域计数丢弃，关停审计会如实报告。
    {
        auto frameState = engine->getFrameState();
        auto conn = engine->events().onBeforePresent.connect(
            [raw = engine.get(), frameState, frames] {
                if (frameState->frameNumber == frames)
                    raw->dumpFrameBuffer(0, 0, frameState->framebufferWidth,
                                         frameState->framebufferHeight);
            });
        engine->render();
    }
    // 引擎析构前释放对引擎对象的全部外部强引用（UI 树引用 scene / image）。
    image.reset();
    scene.reset();
    engine.reset();
}

int main() {
    runRound(1, 10);

    try {
        runRound(2, 10);
    } catch (const std::runtime_error& e) {
        std::printf("PROBE: round 2 rejected as expected: %s\n", e.what());
        std::fflush(stdout);
        return 0; // 决策点 1 = 禁止：确定性报错即验收通过
    }
    std::printf("PROBE: round 2 unexpectedly succeeded\n");
    std::fflush(stdout);
    return 1;
}
