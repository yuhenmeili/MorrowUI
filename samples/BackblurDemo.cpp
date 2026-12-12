//
// BackblurDemo — Kawase 共享背景模糊链演示
//（docs/road_map/KAWASE_BACKDROP_BLUR_PROPOSAL.md §6 S1/S2/S3 验收场景；刷新
// 解耦的验收见 docs/road_map/BACKDROP_BLUR_VIDEO_DECOUPLING_PROPOSAL.md §6）。
//
//   1. 全屏卡片墙（displayLayer = -5，边界以下）：彩色圆角卡片 + 文字，
//      其中一行做 alpha 呼吸动画 → 模糊背景持续变化，验证链每帧更新；
//   2. 三级半径毛玻璃面板（displayLayer = 0）：轻 8（L0'）/ 中 24 ×2（L1'）/
//      重 56（L2'）+ 半径动画面板（S3 双层混合插值，层级 0↔2 往返）+
//      裁剪容器内面板（S3 clipRect 专项，溢出部分被剪掉）；
//   3. 前景清晰条（displayLayer = 3，边界以上）：压在玻璃上保持锐利；
//   4. 运行中开/关切换与档位循环；
//   5. 动态纹理用例（面板 A 下方，layer -5）：同一 Texture、同一 buffer
//      指针逐帧原地换内容，复现视频/相机帧提交路径——落在玻璃影响区内的
//      纹理内容修订必须驱动链重算，否则玻璃下画面冻结。
//
// 刷新解耦的专项模式：
//   --dynamic-outside  动态纹理移到无玻璃覆盖处：视频换帧不再触发链
//   --panel-slide      玻璃面板在静态内容上滑动：移出已算区域后整屏刷新一次
//                      （只放一块玻璃，刷新区域确定）
//   --avm-layout       按 AVM 设计稿布局（两段视频上压 5 个小按钮 + 设置面板）
//
// --screenshot [--frames N]：第 N 帧渲染完成后、上屏前把默认帧缓冲存为
// /data/log/framebuffer<uuid>.png（Engine::dumpFrameBuffer）。
//
// --fps N：渲染循环的目标帧率（0 = 不限帧；不指定时用引擎缺省）。配合长
// --frames --report-json 测帧节奏：帧间隔（相邻两帧起点之间，含限帧等待与
// swap 等待）的平均 / p95 / 最大值，以及 CPU 侧帧耗时（更新 + 提交，不含等待）；
// 超过 60 帧才统计，跳过启动期。
//
// 验收断言（--report-json，drawCalls / backdropDrawCalls 取末帧，其余为累计）：
//   默认（呼吸 + 半径动画 + 动态纹理 → 每帧重算）：backdropQuads=6、
//     backdropDraws=9..10（链 5 pass × 1 区域 + 面片 5 组：L0/L1/L2 单层
//     各 1 + 动画双层组 1 + 裁剪组 1；动画恰落在整数层级时并入同层组少 1）；
//     LowCost 档链多一次降采样，为 10..11；chainFrames 每帧
//   --dynamic-only（仅动态纹理，wall/radius/裁剪滑动全停）：同默认
//   --dynamic-outside：backdropDraws=5（仅面片）；纹理每帧换内容而 chainFrames
//     只在启动期计入（稳态 clean）
//   --static（全部动画停 → 缓存命中）：backdropDraws=5，chainFrames 同上
//   --panel-slide（只放一块玻璃 B2，下滑 90px）：backdropQuads=1、backdropDraws=1、
//     fullScreenRefreshes == 1、chainFrames == 3（启动 2 + 整屏刷新 1）
//   --avm-layout：backdropQuads=6、regionPermille 约 450（多区域 + 分级余量；
//     LowCost 档余量 ×2 → 约 593）；--avm-no-panel 约 32 / 59
//   --quality off：backdropQuads=0、backdropDraws=0（退化路径，零成本）
//   各模式均可用 --quality standard|lowcost 分别验收
//
// F3 切换调试 overlay 可看到 "Blur:6q/10d"（--static 下为 6q/5d）统计。
//

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

#include "morrow/BatchStatistics.h"
#include "morrow/Engine.h"
#include "morrow/scene3d/FrameState.h"
#include "morrow/base/Transform.h"
#include "morrow/elements/MRButton.h"
#include "morrow/elements/MRColor.h"
#include "morrow/elements/MRImage.h"
#include "morrow/elements/MRLabel.h"
#include "morrow/helpers/Tween.h"

using namespace morrow;
using namespace morrow::Math;

namespace {

std::shared_ptr<MRLabel> createLabel(const std::wstring& text, float x, float y, float width, float height, float fontSize = 20.0f,
                                     HorizontalAlignment horizontal = HorizontalAlignment::LEFT) {
    auto label = std::make_shared<MRLabel>();
    label->setText(text, "default");
    label->setFontSize(fontSize);
    label->setFontColor(0.13f, 0.17f, 0.23f, 1.0f);
    label->setAlign(horizontal, VerticalAlignment::CENTER);
    label->getComponent<Transform>()->setPosition(x, y, 0.0f);
    label->getComponent<Transform>()->setSize(width, height);
    return label;
}

// 卡片墙底色：色相环绕的柔和色板
Vector4 cardColor(int index) {
    const float hues[6][3] = {
        {0.91f, 0.36f, 0.32f}, {0.95f, 0.60f, 0.28f}, {0.94f, 0.80f, 0.32f},
        {0.36f, 0.68f, 0.52f}, {0.32f, 0.52f, 0.82f}, {0.62f, 0.40f, 0.76f},
    };
    const auto& hue = hues[index % 6];
    return Vector4(hue[0], hue[1], hue[2], 1.0f);
}

// 毛玻璃面板：透明 MRColor 作属主（提供 MeshFilter/圆角供 tint 降级复用），
// BackdropBlur 组件按半径提交到对应采样层级
std::shared_ptr<MRColor> createGlassPanel(float x, float y, float width, float height, float rounding, const Vector4& tint, float blurRadius) {
    auto panel = MRColor::create();
    panel->setColor(0.0f, 0.0f, 0.0f, 0.0f); // 面板自身不绘制，模糊面片即背景
    panel->setRounding(rounding);
    panel->getComponent<Transform>()->setPosition(x, y, 0.0f);
    panel->getComponent<Transform>()->setSize(width, height);

    auto blur = panel->addComponent<BackdropBlur>();
    blur->setBlurRadius(blurRadius);
    blur->setTintColor(tint);
    // 圆角跟随属主（MRColor::setRounding 已写入材质）
    return panel;
}

// 动态纹理的逐帧换内容（模拟视频提交）：斜向条纹逐帧平移
void installDynamicTextureTween(const std::shared_ptr<std::vector<unsigned char>>& pixels, const TextureSharedPtr& texture, int size) {
    auto tween = Tween::create(0.0f, 1.0f, 1.6f);
    tween->setLoop(-1);
    tween->setEase(EaseType::Linear).onUpdate([pixels, texture, size](float value) {
        const auto phase = static_cast<int>(value * 16.0f);
        auto& buffer = *pixels;
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                const bool stripe = (((x + y + phase) >> 3) & 1) != 0;
                auto* px = &buffer[(static_cast<size_t>(y) * size + x) * 4];
                px[0] = static_cast<unsigned char>(stripe ? 235 : 30);
                px[1] = static_cast<unsigned char>(stripe ? 90 : 120);
                px[2] = static_cast<unsigned char>(stripe ? 40 : 200);
                px[3] = 255;
            }
        }
        texture->setTextureData(static_cast<void*>(buffer.data()), size, size, PixelDataFormat::RGBA);
    });
    tween->play();
    TweenManager::getInstance().addTween(tween);
}

// ---------------------------------------------------------------------
// AVM 设计稿布局（--avm-layout）：所有毛玻璃都直接压在视频上
//   · 左侧环视视频 503×872 @ (17, 88)：上面 5 个 L0 小按钮（关闭 / 展开 /
//     左下图标列 ×3）
//   · 右侧摄像头视频 1152×872 @ (744, 88)：上面一块 L1 设置面板 777×825
// 尺寸按 2000×1125 设计稿折算到 1920×1080。两段视频共用同一张逐帧换内容
// 的动态纹理（模拟两路 OES 流）。
// ---------------------------------------------------------------------
void buildAvmLayout(const Scene2DSharedPtr& scene, bool withPanel, const TextureSharedPtr& videoTexture) {
    const auto addVideo = [scene, videoTexture](float x, float y, float width, float height) {
        auto video = MRImage::create();
        video->setTexture(videoTexture);
        video->setDisplayLayer(-5);
        video->getComponent<Transform>()->setPosition(x, y, 0.0f);
        video->getComponent<Transform>()->setSize(width, height);
        scene->addChild(video);
    };
    addVideo(17.0f, 88.0f, 503.0f, 872.0f);
    addVideo(744.0f, 88.0f, 1152.0f, 872.0f);

    // L0 小按钮：关闭、展开、左下图标列（半径 8 → 轻模糊）
    const Vector4 buttonTint(0.08f, 0.08f, 0.09f, 0.55f);
    const auto addButton = [scene, buttonTint](float x, float y, const std::wstring& text) {
        auto button = createGlassPanel(x, y, 65.0f, 65.0f, 4.0f, buttonTint, 8.0f);
        auto icon = createLabel(text, 0.0f, 0.0f, 65.0f, 65.0f, 30.0f, HorizontalAlignment::CENTER);
        icon->setFontColor(1.0f, 1.0f, 1.0f, 0.96f);
        button->addChild(icon);
        scene->addChild(button);
    };
    addButton(35.0f, 106.0f, L"×");
    addButton(437.0f, 106.0f, L"⤢");
    addButton(35.0f, 710.0f, L"车");
    addButton(35.0f, 775.0f, L"声");
    addButton(35.0f, 840.0f, L"P");

    if (withPanel) {
        // L1 设置面板（半径 24 → 中模糊）
        auto panel = createGlassPanel(763.0f, 120.0f, 777.0f, 825.0f, 16.0f, Vector4(0.90f, 0.92f, 0.95f, 0.25f), 24.0f);
        auto title = createLabel(L"环视设置（AVM 设计稿布局：视频上压毛玻璃）", 48.0f, 36.0f, 680.0f, 44.0f, 24.0f);
        panel->addChild(title);
        auto hint = createLabel(L"左侧 5 个轻模糊小按钮 + 本面板各成一个刷新区域；\n关闭设置面板：--avm-no-panel", 48.0f, 96.0f, 680.0f, 90.0f, 18.0f);
        panel->addChild(hint);
        scene->addChild(panel);
    }
}

}  // namespace

int main(int argc, char** argv) {
    uint32_t maxFrames = 0;
    int32_t targetFps = -1;        // --fps：目标帧率，0 = 不限帧；未指定用引擎缺省
    bool reportJson = false;
    bool staticBackground = false;
    bool dynamicTextureOnly = false;
    bool dynamicOutside = false;  // 动态纹理放在所有玻璃的影响区之外
    bool panelSlide = false;      // 玻璃面板在静态内容上滑动
    bool avmLayout = false;       // AVM 设计稿布局
    bool avmNoPanel = false;      // AVM 布局但不放设置面板
    bool screenshot = false;      // 末帧导出帧缓冲
    BackdropBlurQuality quality = BackdropBlurQuality::Standard;
    bool showOverlay = false;
    for (int index = 1; index < argc; ++index) {
        if (std::strcmp(argv[index], "--report-json") == 0) {
            reportJson = true;
        } else if (std::strcmp(argv[index], "--static") == 0) {
            staticBackground = true;
        } else if (std::strcmp(argv[index], "--dynamic-only") == 0) {
            dynamicTextureOnly = true; // 仅动态纹理动画，其余背景动画全停
        } else if (std::strcmp(argv[index], "--dynamic-outside") == 0) {
            dynamicOutside = true;     // 动态纹理移出玻璃影响区，其余背景动画全停
        } else if (std::strcmp(argv[index], "--panel-slide") == 0) {
            panelSlide = true;         // 背景全静态，仅面板 B2 竖直下滑
        } else if (std::strcmp(argv[index], "--avm-layout") == 0) {
            avmLayout = true;
        } else if (std::strcmp(argv[index], "--avm-no-panel") == 0) {
            avmLayout = true;
            avmNoPanel = true;
        } else if (std::strcmp(argv[index], "--screenshot") == 0) {
            screenshot = true;
        } else if (std::strcmp(argv[index], "--no-blur") == 0) {
            quality = BackdropBlurQuality::Off; // 兼容别名：等价 --quality off
        } else if (std::strcmp(argv[index], "--quality") == 0 && index + 1 < argc) {
            const std::string value(argv[++index]);
            if (value == "off") {
                quality = BackdropBlurQuality::Off;
            } else if (value == "lowcost") {
                quality = BackdropBlurQuality::LowCost;
            } else {
                quality = BackdropBlurQuality::Standard;
            }
        } else if (std::strcmp(argv[index], "--overlay") == 0) {
            showOverlay = true;
        } else if (std::strcmp(argv[index], "--frames") == 0 && index + 1 < argc) {
            maxFrames = static_cast<uint32_t>(std::strtoul(argv[++index], nullptr, 10));
        } else if (std::strcmp(argv[index], "--fps") == 0 && index + 1 < argc) {
            targetFps = static_cast<int32_t>(std::strtol(argv[++index], nullptr, 10));
        } else if (std::strcmp(argv[index], "--help") == 0) {
            std::cout << "BackblurDemo [options]\n"
                         "  --report-json          print statistics JSON and assert acceptance\n"
                         "  --static               no animation at all (backdrop cache stays clean)\n"
                         "  --dynamic-only         only the dynamic-texture case animates (under glass)\n"
                         "  --dynamic-outside      dynamic texture moved outside every glass panel\n"
                         "  --panel-slide          static background, glass panel B2 slides down over it\n"
                         "  --avm-layout           AVM design layout: glass buttons + settings panel over video\n"
                         "  --avm-no-panel         AVM layout without the settings panel\n"
                         "  --screenshot           dump the last framebuffer as PNG in /data/log (needs --frames)\n"
                         "  --quality off|standard|lowcost   startup quality tier (default standard)\n"
                         "  --no-blur              alias of --quality off\n"
                         "  --overlay              start with the debug overlay visible (F3 toggles)\n"
                         "  --frames N             stop after N frames\n"
                         "  --fps N                target frame rate, 0 = uncapped (default: engine default)\n";
            return 0;
        }
    }
    if (reportJson && maxFrames == 0) {
        maxFrames = panelSlide ? 60 : 5; // 滑动模式需要足够的帧数越过已算区域
    }
    // wall 呼吸 / 半径动画 / 裁剪滑动仅在默认模式跑；其余专项模式让背景保持静止
    const bool animateBackground = !staticBackground && !dynamicTextureOnly && !dynamicOutside && !panelSlide && !avmLayout;
    // 动态纹理逐帧换内容：除全静态与面板滑动外的模式都开（含 AVM 布局的两段视频）
    const bool animateDynamicTexture = !staticBackground && !panelSlide;

    EngineOptions engineOptions;
    // engineOptions.multithread = false;
    engineOptions.maxFrames = maxFrames;
    engineOptions.debugOverlayVisible = showOverlay;
    engineOptions.backdropBlur = quality;
    if (targetFps >= 0) {
        engineOptions.targetFPS = targetFps; // 不限帧时测的是渲染 + 提交的真实吞吐
    }
    EngineSharedPtr engine = std::make_shared<Engine>(engineOptions);

    auto scene = engine->getWindow()->scene2D();
    engine->getWindow()->setClearColor(0.90f, 0.93f, 0.96f, 1.0f);
    engine->addFonts({FontInfo{
        .name = "default",
        .path = "assets/fonts/MorrowSansCN1.1-Regular.otf",
    }});

    // 逐帧采样帧间隔（相邻两帧起点之间；限帧时含节流等待，不限帧时即渲染 +
    // 提交的真实耗时）与 CPU 侧帧耗时（帧起点 → 上屏前：更新 + 提交，不含
    // swap 等待与节流）。--report-json 输出统计
    std::vector<double> frameMs;
    std::vector<double> cpuMs;
    double cpuStart = 0.0;
    using Clock = std::chrono::steady_clock;
    const auto sampledFrameState = engine->getFrameState();
    auto frameBeginConnection = engine->events().onFrameBegin.connect([&frameMs, &cpuStart, sampledFrameState]() {
        frameMs.push_back(sampledFrameState->deltaTime * 1000.0);
        cpuStart = std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
    });
    auto presentConnection = engine->events().onBeforePresent.connect([&cpuMs, &cpuStart]() {
        cpuMs.push_back((std::chrono::duration<double>(Clock::now().time_since_epoch()).count() - cpuStart) * 1000.0);
    });
    (void)frameBeginConnection;
    (void)presentConnection;
    // 面板滑动（帧起点驱动）与末帧截图（上屏前）的事件连接：Connection 析构即断开，
    // 须存活到 render() 返回
    Observable<>::Connection slideConnection;
    Observable<>::Connection screenshotConnection;
    // 两个按钮的 onClicked 同理：按钮在下方 else 块里创建，连接若留在块内，
    // 块结束即析构断开——按下会变色，回调却收不到
    Observable<BaseButton&>::Connection toggleConnection;
    Observable<BaseButton&>::Connection qualityConnection;

    // 动态纹理：同一 Texture、同一 buffer 指针逐帧原地换内容（AVM 视频 / 相机
    // 帧提交路径）。setTextureData 每次递增纹理内容修订号并请求渲染
    constexpr int kDynamicSize = 96;
    auto dynamicPixels = std::make_shared<std::vector<unsigned char>>(static_cast<size_t>(kDynamicSize) * kDynamicSize * 4, 0);
    auto dynamicTexture = Texture::create(ImageType::IMAGE);
    dynamicTexture->setTextureName("backblur_dynamic");
    dynamicTexture->setTextureData(static_cast<void*>(dynamicPixels->data()), kDynamicSize, kDynamicSize, PixelDataFormat::RGBA);

    if (avmLayout) {
        engine->getWindow()->setClearColor(0.06f, 0.06f, 0.07f, 1.0f);
        buildAvmLayout(scene, !avmNoPanel, dynamicTexture);
    } else {
        // -----------------------------------------------------------------
        // 1. 背景卡片墙（displayLayer = -5 → 分段边界以下，进入模糊源）
        // -----------------------------------------------------------------
        constexpr int kColumns = 6;
        constexpr int kRows = 3;
        constexpr float cardW = 280.0f;
        constexpr float cardH = 200.0f;
        constexpr float gap = 18.0f;
        constexpr float wallLeft = 42.0f;
        constexpr float wallTop = 130.0f;
        std::vector<std::shared_ptr<MRColor>> wallCards;
        for (int row = 0; row < kRows; ++row) {
            for (int column = 0; column < kColumns; ++column) {
                const int index = row * kColumns + column;
                const float x = wallLeft + column * (cardW + gap);
                const float y = wallTop + row * (cardH + gap);
                auto card = MRColor::create();
                card->setColor(cardColor(index));
                card->setRounding(16.0f);
                card->setDisplayLayer(-5);
                card->getComponent<Transform>()->setPosition(x, y, 0.0f);
                card->getComponent<Transform>()->setSize(cardW, cardH);
                scene->addChild(card);
                wallCards.push_back(card);

                auto label = createLabel(L"卡片 " + std::to_wstring(index + 1), x + 20.0f, y + 18.0f, cardW - 40.0f, 34.0f, 22.0f);
                label->setFontColor(1.0f, 1.0f, 1.0f, 0.95f);
                label->setDisplayLayer(-5);
                scene->addChild(label);
            }
        }
        if (animateBackground) {
            // 中间一行做 alpha 呼吸：模糊背景持续变化，验证链跟随更新
            //（呼吸只改每实例 alpha，不破坏卡片合批）
            auto wallTween = Tween::create(0.0f, 1.0f, 2.4f);
            wallTween->setLoop(-1);
            wallTween->setEase(EaseType::Linear).onUpdate([wallCards](float value) {
                const float alpha = 0.55f + 0.45f * std::sin(value * 3.14159265f * 2.0f);
                for (int column = 0; column < kColumns; ++column) {
                    const auto& card = wallCards[kColumns + column];
                    card->getComponent<MeshRenderer>()->getMaterial()->setFloat("alpha", alpha);
                }
            });
            wallTween->play();
            TweenManager::getInstance().addTween(wallTween);
        }

        scene->addChild(createLabel(L"BackblurDemo — Kawase 共享背景模糊（S1/S2）", 42.0f, 24.0f, 980.0f, 48.0f, 30.0f));
        scene->addChild(createLabel(L"卡片墙在边界以下；玻璃分三级半径（8/24/56 → L0/L1/L2）；按钮切换开关与档位", 42.0f, 76.0f, 1500.0f, 32.0f, 17.0f));

        // -----------------------------------------------------------------
        // 1b. 动态纹理用例（displayLayer = -5）：默认在面板 A 下方——除纹理
        //     内容修订号外无任何变化 → 链必须持续重算，否则玻璃下画面冻结
        //     （视频冻结回归用例）。--dynamic-outside 把它移到右下角：那里
        //     不被任何玻璃的影响区覆盖（左下角是裁剪面板），视频照常逐帧
        //     刷新，但链不再重算。
        // -----------------------------------------------------------------
        auto dynamicImage = MRImage::create();
        dynamicImage->setTexture(dynamicTexture);
        dynamicImage->setDisplayLayer(-5);
        dynamicImage->getComponent<Transform>()->setPosition(dynamicOutside ? 1700.0f : 330.0f, dynamicOutside ? 940.0f : 430.0f, 0.0f);
        dynamicImage->getComponent<Transform>()->setSize(180.0f, 130.0f);
        scene->addChild(dynamicImage);
        if (dynamicOutside) {
            scene->addChild(createLabel(L"动态纹理在所有玻璃之外（右下图）：\n逐帧换内容，链不重算", 1430.0f, 985.0f, 260.0f, 70.0f, 15.0f));
        }

        // -----------------------------------------------------------------
        // 2. 三级半径毛玻璃面板（displayLayer = 0，默认层即边界以上）
        //    --panel-slide 只保留 B2：单面片的刷新区域确定，不随其他面板的
        //    余量并块而变
        // -----------------------------------------------------------------
        if (!panelSlide) {
            auto panelA = createGlassPanel(260.0f, 320.0f, 560.0f, 420.0f, 28.0f, Vector4(0.97f, 0.98f, 1.0f, 0.45f), 8.0f);
            scene->addChild(panelA);
            {
                auto title = createLabel(L"轻模糊面板 A（半径 8 → L0'）", 32.0f, 26.0f, 500.0f, 42.0f, 24.0f);
                panelA->addChild(title);
                auto desc = createLabel(L"白色 tint · 圆角 28\n背后卡片与呼吸动画被实时模糊\n（与中/重面板对比模糊强度）", 32.0f, 84.0f, 480.0f, 120.0f, 18.0f);
                panelA->addChild(desc);
            }

            auto panelB = createGlassPanel(760.0f, 200.0f, 480.0f, 340.0f, 44.0f, Vector4(0.30f, 0.46f, 0.85f, 0.50f), 24.0f);
            scene->addChild(panelB);
            {
                auto title = createLabel(L"面板 B（半径 24 → L1'）", 32.0f, 26.0f, 400.0f, 42.0f, 24.0f);
                title->setFontColor(1.0f, 1.0f, 1.0f, 0.98f);
                panelB->addChild(title);
                auto desc = createLabel(L"中模糊（面板常用档）\n与下方 B2 同层级 → 同层\n全部面片合并 1 个 draw", 32.0f, 84.0f, 400.0f, 120.0f, 18.0f);
                desc->setFontColor(1.0f, 1.0f, 1.0f, 0.95f);
                panelB->addChild(desc);
            }
        }

        auto panelB2 = createGlassPanel(820.0f, 560.0f, 400.0f, 240.0f, 20.0f, Vector4(0.42f, 0.62f, 0.42f, 0.42f), 24.0f);
        scene->addChild(panelB2);
        {
            auto desc = createLabel(panelSlide ? L"B2：在静态卡片上向下滑动" : L"B2（同 L1'）", 28.0f, 20.0f, 340.0f, 40.0f, 20.0f);
            panelB2->addChild(desc);
        }

        if (!panelSlide) {
            auto pill = createGlassPanel(1330.0f, 620.0f, 500.0f, 120.0f, 60.0f, Vector4(0.16f, 0.18f, 0.24f, 0.42f), 56.0f);
            scene->addChild(pill);
            {
                auto text = createLabel(L"重模糊胶囊（半径 56 → L2'）", 36.0f, 38.0f, 420.0f, 44.0f, 22.0f);
                text->setFontColor(1.0f, 1.0f, 1.0f, 0.98f);
                pill->addChild(text);
            }

            // -------------------------------------------------------------
            // 2b. 半径动画面板（S3 双层混合插值）：层级 0 ↔ 2 往返，小数部分在
            //     相邻层级间插值——层级固定、链不变，只有采样混合因子动画
            // -------------------------------------------------------------
            auto animPanel = createGlassPanel(1330.0f, 140.0f, 510.0f, 390.0f, 26.0f, Vector4(0.98f, 0.94f, 0.86f, 0.40f), 24.0f);
            scene->addChild(animPanel);
            {
                auto title = createLabel(L"半径动画（双层混合插值）", 30.0f, 24.0f, 440.0f, 40.0f, 22.0f);
                animPanel->addChild(title);
                auto desc = createLabel(L"setBlurLevel 在 0 ↔ 2 间往返：\n模糊强度连续变化，\n链与层级结构保持不变", 30.0f, 76.0f, 440.0f, 110.0f, 17.0f);
                animPanel->addChild(desc);
            }
            {
                auto animBlur = animPanel->getComponent<BackdropBlur>();
                animBlur->setBlurLevel(animateBackground ? 0.2f : 1.4f);
                if (animateBackground) {
                    // 三角波 0→2→0（循环 0..1 的 Tween 映射为往返）
                    auto levelTween = Tween::create(0.0f, 1.0f, 3.2f);
                    levelTween->setLoop(-1);
                    levelTween->setEase(EaseType::Linear).onUpdate([animBlur](float value) {
                        const float triangle = value < 0.5f ? value * 2.0f : (1.0f - value) * 2.0f;
                        animBlur->setBlurLevel(triangle * static_cast<float>(2));
                    });
                    levelTween->play();
                    TweenManager::getInstance().addTween(levelTween);
                }
            }
        }

        if (panelSlide) {
            // B2（唯一的玻璃）在静态卡片上竖直下滑 90px：启动稳定后（第 11 帧）
            // 每帧 3px。链不动期间面片沿用已算区域（= 面片外扩渲染余量：Standard
            // 64px / LowCost 128px）；面片影响区（外扩 32 / 64px）滑出已算区域时
            // 整屏刷新一次，其后一直 clean。
            // 用帧号驱动而非 Tween，保证触发时机不依赖帧率
            const auto frameState = engine->getFrameState();
            slideConnection = engine->events().onFrameBegin.connect([panelB2, frameState]() {
                const uint64_t step = frameState->frameNumber >= 10 ? std::min<uint64_t>(30, frameState->frameNumber - 9) : 0;
                panelB2->getComponent<Transform>()->setPosition(820.0f, 560.0f + 3.0f * static_cast<float>(step), 0.0f);
            });
        }

        // -----------------------------------------------------------------
        // 2c. 裁剪容器内的模糊（S3 clipRect 专项）：容器 660px 宽，内部模糊
        //     面板 900px 宽溢出——面片按 currentClip 施加 scissor，仅容器
        //     内可见；横向缓动验证运行中裁剪。容器与 B2（x ≥ 820）错开、
        //     上沿压住卡片墙底行保证背后有内容可模糊。
        //     --panel-slide 不放：该模式只留一块玻璃，刷新区域不随其他面板
        //     并块而变
        // -----------------------------------------------------------------
        if (!panelSlide) {
            auto clipContainer = std::make_shared<UIWidget>(false);
            clipContainer->setClipChildren(true);
            clipContainer->getComponent<Transform>()->setPosition(60.0f, 700.0f, 0.0f);
            clipContainer->getComponent<Transform>()->setSize(660.0f, 330.0f);
            scene->addChild(clipContainer);

            auto clipPanel = createGlassPanel(30.0f, 16.0f, 900.0f, 300.0f, 22.0f, Vector4(0.95f, 0.97f, 1.0f, 0.40f), 24.0f);
            clipContainer->addChild(clipPanel);
            {
                auto text = createLabel(L"裁剪容器内的模糊：面板 900px 宽，容器 660px —— 溢出部分被剪掉", 50.0f, 120.0f, 780.0f, 36.0f, 19.0f);
                clipPanel->addChild(text);
            }
            if (animateBackground) {
                auto slideTween = Tween::create(0.0f, 1.0f, 4.0f);
                slideTween->setLoop(-1);
                slideTween->setEase(EaseType::Linear).onUpdate([clipPanel](float value) {
                    const float triangle = value < 0.5f ? value * 2.0f : (1.0f - value) * 2.0f;
                    clipPanel->getComponent<Transform>()->setPosition(30.0f + triangle * 80.0f, 16.0f, 0.0f);
                });
                slideTween->play();
                TweenManager::getInstance().addTween(slideTween);
            }
        }

        // -----------------------------------------------------------------
        // 3. 前景清晰条（displayLayer = 3，边界以上）：压在面板 A 上沿保持锐利
        // -----------------------------------------------------------------
        auto sharpBar = MRColor::create();
        sharpBar->setColor(0.10f, 0.12f, 0.16f, 0.88f);
        sharpBar->setRounding(12.0f);
        sharpBar->setDisplayLayer(3);
        sharpBar->getComponent<Transform>()->setPosition(180.0f, 250.0f, 0.0f);
        sharpBar->getComponent<Transform>()->setSize(760.0f, 60.0f);
        scene->addChild(sharpBar);
        {
            auto text = createLabel(L"边界以上的普通 UI：清晰压在玻璃之上（displayLayer = 3）", 24.0f, 14.0f, 700.0f, 32.0f, 18.0f);
            text->setFontColor(1.0f, 1.0f, 1.0f, 1.0f);
            sharpBar->addChild(text);
        }

        // -----------------------------------------------------------------
        // 4. 运行中开/关切换与档位循环
        // -----------------------------------------------------------------
        auto statusLabel = std::make_shared<MRLabel>();
        statusLabel->setText(L"[模糊：开启 · Standard]", "default");
        statusLabel->setFontSize(20.0f);
        statusLabel->setFontColor(0.10f, 0.40f, 0.16f, 1.0f);
        statusLabel->setAlign(HorizontalAlignment::CENTER, VerticalAlignment::CENTER);
        statusLabel->getComponent<Transform>()->setPosition(1020.0f, 826.0f, 0.0f);
        statusLabel->getComponent<Transform>()->setSize(240.0f, 36.0f);
        statusLabel->setDisplayLayer(3);

        auto toggleButton = MRButton::create();
        toggleButton->setText(L"切换背景模糊", "default");
        toggleButton->setTextFontSize(20.0f);
        toggleButton->setTextColor(1.0f, 1.0f, 1.0f, 1.0f);
        toggleButton->setBackgroundColor(Vector4(0.16f, 0.48f, 0.32f, 1.0f));
        toggleButton->setCornerRadius(14.0f);
        toggleButton->setDisplayLayer(3);
        toggleButton->getComponent<Transform>()->setPosition(1020.0f, 870.0f, 0.0f);
        toggleButton->getComponent<Transform>()->setSize(240.0f, 90.0f);
        // 状态文字独立于按钮（MRButton 内部 label 居中铺满，塞进按钮会叠印）
        scene->addChild(statusLabel);
        scene->addChild(toggleButton);

        // 回调存活到 render() 返回，块内的 shared_ptr / lambda 按值捕获
        const auto refreshStatus = [statusLabel, &engine]() {
            std::wstring text = engine->isBackdropBlurEnabled() ? L"[模糊：开启 · " : L"[模糊：关闭（tint 降级）· ";
            switch (engine->getBackdropBlurQuality()) {
                case BackdropBlurQuality::Off:
                    text += L"Off]";
                    break;
                case BackdropBlurQuality::LowCost:
                    text += L"LowCost]";
                    break;
                default:
                    text += L"Standard]";
                    break;
            }
            statusLabel->setText(text, "default");
        };

        toggleConnection = toggleButton->events().onClicked.connect([statusLabel, &engine](BaseButton&) {
            engine->setBackdropBlurEnabled(!engine->isBackdropBlurEnabled());
            statusLabel->setText(engine->isBackdropBlurEnabled() ? L"[模糊：开启 · 保留档位]" : L"[模糊：关闭（tint 降级）]", "default");
        });

        const auto qualityName = [](BackdropBlurQuality value) -> std::wstring {
            switch (value) {
                case BackdropBlurQuality::Off:
                    return L"Off";
                case BackdropBlurQuality::LowCost:
                    return L"LowCost";
                default:
                    return L"Standard";
            }
        };

        auto qualityLabel = std::make_shared<MRLabel>();
        qualityLabel->setText(L"档位：" + qualityName(engine->getBackdropBlurQuality()), "default"); // 跟随启动档位
        qualityLabel->setFontSize(20.0f);
        qualityLabel->setFontColor(0.10f, 0.30f, 0.50f, 1.0f);
        qualityLabel->setAlign(HorizontalAlignment::CENTER, VerticalAlignment::CENTER);
        qualityLabel->getComponent<Transform>()->setPosition(1290.0f, 826.0f, 0.0f);
        qualityLabel->getComponent<Transform>()->setSize(240.0f, 36.0f);
        qualityLabel->setDisplayLayer(3);

        auto qualityButton = MRButton::create();
        qualityButton->setText(L"循环切换档位", "default");
        qualityButton->setTextFontSize(20.0f);
        qualityButton->setTextColor(1.0f, 1.0f, 1.0f, 1.0f);
        qualityButton->setBackgroundColor(Vector4(0.20f, 0.36f, 0.62f, 1.0f));
        qualityButton->setCornerRadius(14.0f);
        qualityButton->setDisplayLayer(3);
        qualityButton->getComponent<Transform>()->setPosition(1290.0f, 870.0f, 0.0f);
        qualityButton->getComponent<Transform>()->setSize(240.0f, 90.0f);
        scene->addChild(qualityLabel);
        scene->addChild(qualityButton);

        qualityConnection = qualityButton->events().onClicked.connect([refreshStatus, qualityLabel, &engine, qualityName](BaseButton&) {
            switch (engine->getBackdropBlurQuality()) {
                case BackdropBlurQuality::Off:
                    engine->setBackdropBlurQuality(BackdropBlurQuality::Standard);
                    break;
                case BackdropBlurQuality::Standard:
                    engine->setBackdropBlurQuality(BackdropBlurQuality::LowCost);
                    break;
                case BackdropBlurQuality::LowCost:
                    engine->setBackdropBlurQuality(BackdropBlurQuality::Off);
                    break;
            }
            refreshStatus();
            qualityLabel->setText(L"档位：" + qualityName(engine->getBackdropBlurQuality()), "default");
        });

        refreshStatus();
    }

    if (animateDynamicTexture) {
        installDynamicTextureTween(dynamicPixels, dynamicTexture, kDynamicSize);
    }

    // 末帧导出帧缓冲（截图自动化）：onBeforePresent 在 endFrame（swap）之前
    // 通知，此时 frameNumber 已递增到本帧序号。文件为 /data/log/framebuffer<uuid>.png
    if (screenshot && maxFrames > 0) {
        const auto frameState = engine->getFrameState();
        screenshotConnection = engine->events().onBeforePresent.connect([engine, frameState, maxFrames]() {
            if (frameState->frameNumber == static_cast<uint64_t>(maxFrames)) {
                engine->dumpFrameBuffer(0, 0, frameState->framebufferWidth, frameState->framebufferHeight);
            }
        });
    }

    engine->resetBackdropBlurStats();
    LOG_I("BackblurDemo started (quality={}, static={}, dynamicOutside={}, panelSlide={}, avmLayout={}) — press F3 to toggle the debug overlay",
          static_cast<int>(quality), staticBackground, dynamicOutside, panelSlide, avmLayout);
    engine->render();

    if (reportJson) {
        const auto frameState = engine->getFrameState();
        const auto& batchStats = *frameState->batchStatistics;
        const BackdropBlurStats blurStats = engine->getBackdropBlurStats();
        // 帧间隔统计：跳过启动期（着色器编译 / 字体 / 纹理首传）
        constexpr size_t kWarmupFrames = 60;
        double avgMs = 0.0;
        double p95Ms = 0.0;
        double maxMs = 0.0;
        double cpuAvgMs = 0.0;
        const size_t sampleCount = std::min(frameMs.size(), cpuMs.size());
        if (sampleCount > kWarmupFrames) {
            std::vector<double> samples(frameMs.begin() + static_cast<std::ptrdiff_t>(kWarmupFrames),
                                        frameMs.begin() + static_cast<std::ptrdiff_t>(sampleCount));
            std::sort(samples.begin(), samples.end());
            for (const double sample : samples) {
                avgMs += sample;
            }
            avgMs /= static_cast<double>(samples.size());
            p95Ms = samples[static_cast<size_t>(static_cast<double>(samples.size() - 1) * 0.95)];
            maxMs = samples.back();
            for (size_t i = kWarmupFrames; i < sampleCount; ++i) {
                cpuAvgMs += cpuMs[i];
            }
            cpuAvgMs /= static_cast<double>(sampleCount - kWarmupFrames);
        }
        const uint64_t frames = frameState->frameNumber;
        const uint32_t quads = batchStats.backdropQuadCount;
        const uint32_t blurDraws = batchStats.backdropDrawCallCount;
        const uint64_t chainFrames = blurStats.chainFrames;
        const uint32_t permille = blurStats.lastRegionPermille;
        std::cout << "{"
                  << "\"frames\":" << frames << ","
                  << "\"renderItems\":" << batchStats.renderItemCount << ","
                  << "\"batches\":" << batchStats.batchCount << ","
                  << "\"ssboBatches\":" << batchStats.ssboBatchCount << ","
                  << "\"standardBatches\":" << batchStats.standardBatchCount << ","
                  << "\"batchDrawCalls\":" << batchStats.batchDrawCallCount << ","
                  << "\"drawCalls\":" << frameState->drawCallCount << ","
                  << "\"backdropQuads\":" << quads << ","
                  << "\"backdropDrawCalls\":" << blurDraws << ","
                  << "\"renderedFrames\":" << blurStats.renderedFrames << ","
                  << "\"chainFrames\":" << chainFrames << ","
                  << "\"fullScreenRefreshes\":" << blurStats.fullScreenRefreshes << ","
                  << "\"regionPermille\":" << permille << ","
                  << "\"textureRevisions\":" << dynamicTexture->getRevision() << ","
                  << "\"avgFrameMs\":" << std::fixed << std::setprecision(3) << avgMs << ","
                  << "\"p95FrameMs\":" << std::setprecision(3) << p95Ms << ","
                  << "\"maxFrameMs\":" << std::setprecision(3) << maxMs << ","
                  << "\"cpuMs\":" << std::setprecision(3) << cpuAvgMs << ","
                  << "\"measuredFps\":" << std::setprecision(1) << (avgMs > 0.0 ? 1000.0 / avgMs : 0.0) << "}" << std::endl;

        // 启动期（字体 / 网格首次就绪）可能带来少量额外重算，缓存类断言按
        // "稳态不再重算"判定：给启动留 2 帧余量
        constexpr uint64_t kStartupAllowance = 2;
        // 链 pass 数：Standard 档 backdrop RT（½）恰为 L0 分辨率，免降采样；
        // LowCost 档 L0 在 1/4，多一次降采样
        const bool lowCost = quality == BackdropBlurQuality::LowCost;
        const uint32_t maxChainDraws = lowCost ? 11u : 10u;
        int failures = 0;
        const auto expect = [&failures](bool ok, const char* what) {
            if (!ok) {
                std::cerr << "BackblurDemo acceptance failed: " << what << std::endl;
                ++failures;
            }
        };
        if (quality == BackdropBlurQuality::Off) {
            // 降级路径：模糊子系统零成本，全部 draw 均来自普通批次
            expect(quads == 0 && blurDraws == 0, "quality off must not draw the blur subsystem");
            expect(frameState->drawCallCount == batchStats.batchDrawCallCount, "quality off: every draw comes from plain batches");
        } else if (staticBackground) {
            // 静止背景：链不重算（稳态），屏幕直绘背景，只剩面片
            //（面片 5 组：L0 / L1(B+B2) / L2 / 动画面板(1.4 → 双层 1↔2) / 裁剪组）
            expect(quads == 6, "static: quads");
            expect(blurDraws == 5, "static: only quads are drawn");
            expect(chainFrames <= kStartupAllowance, "static: chain must stay clean");
        } else if (dynamicTextureOnly) {
            // 仅动态纹理逐帧换内容（在面板 A 下）：纹理内容修订号必须驱动链
            // 重算——漏掉该信号即视频冻结回归
            expect(quads == 6, "dynamic-only: quads");
            expect(blurDraws >= 9 && blurDraws <= maxChainDraws, "dynamic-only: chain + quads draws");
            expect(chainFrames == blurStats.renderedFrames, "dynamic-only: chain every frame");
        } else if (dynamicOutside) {
            // 视频在所有玻璃之外：纹理逐帧换内容，链却不重算（空间解耦生效）
            expect(quads == 6, "dynamic-outside: quads");
            expect(blurDraws == 5, "dynamic-outside: only quads are drawn");
            expect(chainFrames <= kStartupAllowance, "dynamic-outside: chain must stay clean");
            expect(dynamicTexture->getRevision() >= frames, "dynamic-outside: texture must keep updating");
        } else if (panelSlide) {
            // 面板滑出已算区域 → 恰好一次整屏刷新，其后 clean（稳态只剩面片）
            expect(quads == 1, "panel-slide: quads");
            expect(blurDraws == 1, "panel-slide: only the quad is drawn");
            expect(blurStats.fullScreenRefreshes == 1, "panel-slide: exactly one full-screen refresh");
            expect(chainFrames == blurStats.fullScreenRefreshes + kStartupAllowance, "panel-slide: clean after the full-screen refresh");
        } else if (avmLayout) {
            // 多区域 + 分级余量：小按钮各占约 1.6%，图标列并成一块；设置面板
            // 按 L1 外扩 64px（LowCost 档余量 ×2，面积随之变大）
            const uint32_t expectedQuads = avmNoPanel ? 5u : 6u;
            const uint32_t minPermille = avmNoPanel ? (lowCost ? 50u : 30u) : (lowCost ? 560u : 440u);
            const uint32_t maxPermille = avmNoPanel ? (lowCost ? 70u : 45u) : (lowCost ? 620u : 470u);
            expect(quads == expectedQuads, "avm-layout: quads");
            expect(permille >= minPermille && permille <= maxPermille, "avm-layout: refresh region area");
            expect(chainFrames == blurStats.renderedFrames, "avm-layout: chain every frame (video under glass)");
        } else {
            // 呼吸 + 半径动画 + 动态纹理：每帧重算；链 pass × 1 区域 + 面片 5 组
            //（动画面板落在整数层级时并入同层组，draws 少 1）
            expect(quads == 6, "default: quads");
            expect(blurDraws >= 9 && blurDraws <= maxChainDraws, "default: chain + quads draws");
            expect(chainFrames == blurStats.renderedFrames, "default: chain every frame");
        }
        return failures == 0 ? 0 : 2;
    }
    return 0;
}
