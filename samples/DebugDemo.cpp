//
// DebugDemo.cpp — 引擎调试能力演示
//
// 集中演示 Engine 的调试 / 观测设施：
//   1. --report-json               批渲染统计 JSON 输出 + 合批验收断言
//   2. --frames N                  限制渲染帧数（自动化 / 截图测试）
//   3. --request-render            按需渲染模式（无脏事件不重绘）
//   4. F3                          运行期切换调试 overlay（FPS / 批次 / draw call）
//   5. 场景 dump（src/debug/SceneDumper，输出 JSON 到 --scene-dump-dir）：
//      --scene-dump-dir PATH       dump 输出目录
//      触发文件轮询默认开启（每帧检查 <dir>/trigger 与 <dir>/trigger-<pid>，
//      touch 即触发；启动日志会打印本进程 pid 文件路径），现场免重启抓现场
//      --scene-dump-frame N        第 N 帧末自动 dump 一次（headless 验证）
//      Dump 按钮                   点击 → Engine::writeSceneDump()
//
// 场景本身刻意保持简单（10 张同纹理图片 + 2 个阴影组件），
// 使批渲染统计有确定预期值，可作为合批回归的验收基准；
// --report-json 验收模式不创建 Dump 按钮，保持基准值不变。
//

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>

#include "morrow/BatchStatistics.h"
#include "morrow/Engine.h"
#include "morrow/Texture.h"
#include "morrow/base/Shadow.h"
#include "morrow/base/Transform.h"
#include "morrow/elements/MRButton.h"
#include "morrow/elements/MRColor.h"
#include "morrow/elements/MRImage.h"
#include "morrow/utils/Log.h"

using namespace morrow;
using namespace morrow::Math;

int main(int argc, char** argv) {
    uint32_t maxFrames = 0;
    bool reportJson = false;
    bool enableRequestRender = false;
    bool showOverlay = false;
    bool multithread = false;
    uint32_t sceneDumpFrame = 0;
    std::string sceneDumpDir;
    for (int index = 1; index < argc; ++index) {
        if (std::strcmp(argv[index], "--report-json") == 0) {
            reportJson = true;
        } else if (std::strcmp(argv[index], "--request-render") == 0) {
            enableRequestRender = true;
        } else if (std::strcmp(argv[index], "--overlay") == 0) {
            showOverlay = true;
        } else if (std::strcmp(argv[index], "--multithread") == 0) {
            multithread = true;
        } else if (std::strcmp(argv[index], "--frames") == 0 && index + 1 < argc) {
            maxFrames = static_cast<uint32_t>(std::strtoul(argv[++index], nullptr, 10));
        } else if (std::strcmp(argv[index], "--scene-dump-dir") == 0 && index + 1 < argc) {
            sceneDumpDir = argv[++index];
        } else if (std::strcmp(argv[index], "--scene-dump-frame") == 0 && index + 1 < argc) {
            sceneDumpFrame = static_cast<uint32_t>(std::strtoul(argv[++index], nullptr, 10));
        } else if (std::strcmp(argv[index], "--help") == 0) {
            std::cout << "DebugDemo [options]\n"
                         "  --report-json                    print batch statistics JSON and assert batch acceptance\n"
                         "  --frames N                       stop after N frames\n"
                         "  --request-render                 on-demand rendering mode\n"
                         "  --multithread                    render on the dedicated render thread (default off)\n"
                         "  --overlay                        start with the debug overlay visible (F3 toggles)\n"
                         "  --scene-dump-dir PATH            scene dump JSON output directory\n"
                         "  --scene-dump-frame N             write a scene dump after frame N (headless verification)\n";
            return 0;
        }
    }
    if (reportJson && maxFrames == 0) {
        maxFrames = 5;
    }

    EngineOptions engineOptions;
    engineOptions.multithread = multithread;
    engineOptions.enableRequestRender = enableRequestRender;
    engineOptions.maxFrames = maxFrames;
    engineOptions.debugOverlayVisible = showOverlay;
    engineOptions.sceneDumpDirectory = sceneDumpDir;
    EngineSharedPtr engine = std::make_shared<Engine>(engineOptions);

    auto scene = engine->getWindow()->scene2D();
    engine->getWindow()->setClearColor(1.0f, 1.0f, 1.0f, 1.0f);

    // 事件连接保活到 render() 结束（Connection 是 RAII，临时对象析构即断开）
    Observable<BaseButton&>::Connection dumpButtonConnection;
    Observable<>::Connection sceneDumpFrameConnection;

    // ---------------------------------------------------------------------
    // 验收基准场景：10 张共享同一纹理的图片 + 2 个带阴影的组件。
    // 预期（桌面 GL，SSBO 可用，实测校准）：renderItems=14, batches=5,
    // ssboBatches=1, standardBatches=4, drawCalls=5 ——
    // 10 张图片合并为 1 个 SSBO 批次；两个阴影材质各自成批（SDF 阴影走
    // 普通通道，renderItems 含阴影项）。
    // ---------------------------------------------------------------------
    const auto textAtlas = Texture::create(ImageType::IMAGE);
    textAtlas->setImageUrl("assets/textures/img.bmp");

    for (int index = 0; index < 10; index++) {
        auto image = MRImage::create();
        auto transform = image->getComponent<Transform>();
        transform->setPosition(index * 100, 100, 0);
        transform->setSize(100.0f, 100.0f + std::abs(std::sin(index) * 100.0f));
        image->getComponent<MeshRenderer>()->getMaterial()->setTexture("texture", textAtlas);
        scene->addChild(image);
    }

    auto colorBlock = MRColor::create();
    colorBlock->setColor(Vector4(1.0f, 0.0f, 0.0f, 1.0f));
    colorBlock->getComponent<Transform>()->setPosition(300, 600, 0);
    colorBlock->getComponent<Transform>()->setSize(100, 100);
    {
        auto shadow = colorBlock->addComponent<Shadow>();
        shadow->setShadowOffset(Vector2(5.0f, 5.0f));
        shadow->setShadowColor(Vector4(0.0f, 0.0f, 0.0f, 0.5f));
    }
    scene->addChild(colorBlock);

    auto shadowedImage = MRImage::create();
    shadowedImage->setTexture(textAtlas);
    shadowedImage->getComponent<Transform>()->setPosition(600, 600, 0);
    shadowedImage->getComponent<Transform>()->setSize(100, 100);
    {
        auto shadow = shadowedImage->addComponent<Shadow>();
        shadow->setShadowOffset(Vector2(5.0f, 5.0f));
        shadow->setShadowColor(Vector4(0.0f, 0.0f, 0.0f, 0.5f));
    }
    scene->addChild(shadowedImage);

    // Dump 按钮（Windows 主要触发方式）：点击 → Engine::writeSceneDump()。
    // --report-json 验收模式不加按钮，保持合批统计基准场景不变。
    if (!reportJson) {
        auto dumpButton = MRButton::create();
        dumpButton->setText(L"Dump", "default");
        dumpButton->setTextFontSize(19.0f);
        dumpButton->setTextColor(0.1f, 0.12f, 0.16f, 1.0f);
        dumpButton->setBackgroundColor(0.9f, 0.92f, 0.95f, 1.0f);
        dumpButton->setHoverColor(Vector4(0.82f, 0.88f, 0.94f, 1.0f));
        dumpButton->setPressedColor(Vector4(0.72f, 0.82f, 0.92f, 1.0f));
        dumpButton->setCornerRadius(8.0f);
        dumpButton->getComponent<Transform>()->setPosition(16, 16, 0.0f);
        dumpButton->getComponent<Transform>()->setSize(96, 40);
        dumpButtonConnection = dumpButton->events().onClicked.connect([engine](BaseButton&) {
            if (!engine->writeSceneDump()) {
                LOG_E("scene dump failed (configure --scene-dump-dir)");
            }
        });
        scene->addChild(dumpButton);
    }

    LOG_I("DebugDemo started — press F3 to toggle the debug overlay");
    if (enableRequestRender) {
        LOG_I("request-render mode is ON: frames render only when dirty events arrive");
    }
    if (!sceneDumpDir.empty()) {
        LOG_I("scene dump directory: {} (click the Dump button to trigger; "
              "or touch the trigger file — see the engine log for the path)",
              sceneDumpDir);
    } else {
        LOG_I("scene dump: click the Dump button to trigger; output goes to "
              "the default directory (see engine log, or pass --scene-dump-dir)");
    }

    // headless 验证通道：第 N 帧末自动 dump 一次（配 --frames 用）
    if (sceneDumpFrame > 0) {
        auto renderedFrames = std::make_shared<uint32_t>(0);
        sceneDumpFrameConnection = engine->events().onFrameEnd.connect(
            [engine, renderedFrames, sceneDumpFrame]() {
                ++(*renderedFrames);
                if (*renderedFrames == sceneDumpFrame &&
                    !engine->writeSceneDump()) {
                    LOG_E("scene dump at frame {} failed (configure --scene-dump-dir)", sceneDumpFrame);
                }
            });
    }
    engine->render();

    if (reportJson) {
        const auto frameState = engine->getFrameState();
        const auto& stats = *frameState->batchStatistics;
        std::cout << "{"
                  << "\"renderItems\":" << stats.renderItemCount << ","
                  << "\"batches\":" << stats.batchCount << ","
                  << "\"ssboBatches\":" << stats.ssboBatchCount << ","
                  << "\"standardBatches\":" << stats.standardBatchCount << ","
                  << "\"batchDrawCalls\":" << stats.batchDrawCallCount << ","
                  << "\"drawCalls\":" << frameState->drawCallCount << ","
                  << "\"cacheHits\":" << stats.cacheHitCount << ","
                  << "\"cacheMisses\":" << stats.cacheMissCount << ","
                  << "\"ssboSupported\":" << (frameState->isSSBOSupport ? "true" : "false") << "}" << std::endl;

        if (frameState->isSSBOSupport &&
            (stats.renderItemCount != 14 || stats.batchCount != 5 || stats.ssboBatchCount != 1 || stats.standardBatchCount != 4 || frameState->drawCallCount != 5)) {
            std::cerr << "DebugDemo batch acceptance failed" << std::endl;
            return 2;
        }
    }
    return 0;
}
