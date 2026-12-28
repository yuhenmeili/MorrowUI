// 动态 HMI 合批压测 Demo：混合控件网格 + 按需显隐 / 持续状态变化。
// 只依赖公共 API，便于在历史提交上回放做性能对比。
//
// 运行示例：
//   StressDemo --scenario showhide --frames 300 --warmup 60 --cols 20 --rows 30 --threads 1
// 输出最后一行 STRESS_JSON 为可机读的汇总指标。

#include "morrow/Engine.h"
#include "morrow/BatchStatistics.h"
#include "morrow/Texture.h"
#include "morrow/base/Scene2D.h"
#include "morrow/base/Transform.h"
#include "morrow/base/UIWidget.h"
#include "morrow/elements/MRButton.h"
#include "morrow/elements/MRColor.h"
#include "morrow/elements/MRImage.h"
#include "morrow/elements/MRProgressBar.h"
#include "morrow/scene3d/FrameState.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using namespace morrow;

namespace {

using Clock = std::chrono::steady_clock;

enum class Kind { Color, Image, Bar, Button };

struct Item {
    std::shared_ptr<UIWidget> widget;
    std::shared_ptr<Transform> transform;
    std::shared_ptr<MRColor> color;
    std::shared_ptr<MRImage> image;
    std::shared_ptr<MRProgressBar> bar;
    std::shared_ptr<MRButton> button;
    Kind kind = Kind::Color;
    float baseX = 0.0f;
    float baseY = 0.0f;
    bool visible = true;
};

struct Options {
    std::string scenario = "mixed";
    int cols = 20;
    int rows = 30;
    int measureFrames = 300;
    int warmupFrames = 60;
    bool multithread = true;
};

Options parseOptions(int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        const char* arg = argv[i];
        auto nextInt = [&](int& target) {
            if (i + 1 < argc) {
                target = std::atoi(argv[++i]);
            }
        };
        if (std::strcmp(arg, "--scenario") == 0 && i + 1 < argc) {
            options.scenario = argv[++i];
        } else if (std::strcmp(arg, "--cols") == 0) {
            nextInt(options.cols);
        } else if (std::strcmp(arg, "--rows") == 0) {
            nextInt(options.rows);
        } else if (std::strcmp(arg, "--frames") == 0) {
            nextInt(options.measureFrames);
        } else if (std::strcmp(arg, "--warmup") == 0) {
            nextInt(options.warmupFrames);
        } else if (std::strcmp(arg, "--threads") == 0) {
            int value = 1;
            nextInt(value);
            options.multithread = value != 0;
        }
    }
    options.cols = std::max(1, options.cols);
    options.rows = std::max(1, options.rows);
    options.measureFrames = std::max(1, options.measureFrames);
    options.warmupFrames = std::max(0, options.warmupFrames);
    return options;
}

double percentile(std::vector<double> values, double p) {
    if (values.empty()) {
        return 0.0;
    }
    std::sort(values.begin(), values.end());
    const size_t index = static_cast<size_t>(std::min<double>(
        static_cast<double>(values.size() - 1), std::floor(p * static_cast<double>(values.size() - 1))));
    return values[index];
}

}  // namespace

int main(int argc, char** argv) {
    const Options options = parseOptions(argc, argv);
    const bool showHide = options.scenario == "showhide" || options.scenario == "mixed";
    const bool motion = options.scenario == "motion" || options.scenario == "mixed";

    EngineOptions engineOptions;
    engineOptions.multithread = options.multithread;
    engineOptions.maxFrames = static_cast<uint32_t>(options.warmupFrames + options.measureFrames);
    engineOptions.enableRequestRender = false;
    engineOptions.targetFPS = 0;
    engineOptions.sceneDumpTriggerEnabled = false;
    engineOptions.windowInfo.name = "stress";
    engineOptions.windowInfo.width = 1920;
    engineOptions.windowInfo.height = 1080;
    engineOptions.windowInfo.samples = 1;

    auto engine = std::make_shared<Engine>(engineOptions);
    auto scene = engine->getWindow()->scene2D();

    // 共享一张程序化纹理（所有 MRImage 共用，保证同材质状态可合批）
    constexpr int kTexSize = 64;
    auto texPixels = std::make_shared<std::vector<unsigned char>>(kTexSize * kTexSize * 4);
    for (int y = 0; y < kTexSize; ++y) {
        for (int x = 0; x < kTexSize; ++x) {
            const size_t p = (static_cast<size_t>(y) * kTexSize + x) * 4;
            const bool checker = ((x / 8) + (y / 8)) % 2 == 0;
            (*texPixels)[p + 0] = checker ? 220 : 120;
            (*texPixels)[p + 1] = checker ? 230 : 170;
            (*texPixels)[p + 2] = checker ? 250 : 220;
            (*texPixels)[p + 3] = 255;
        }
    }
    auto texture = Texture::create();
    texture->setTextureData(texPixels, kTexSize, kTexSize);

    const int cols = options.cols;
    const int rows = options.rows;
    const float margin = 24.0f;
    const float availW = 1920.0f - margin * 2.0f;
    const float availH = 1080.0f - margin * 2.0f;
    const float cellW = availW / static_cast<float>(cols);
    const float cellH = availH / static_cast<float>(rows);
    const float widgetW = std::max(8.0f, cellW * 0.80f);
    const float widgetH = std::max(8.0f, cellH * 0.66f);

    std::vector<Item> items;
    items.reserve(static_cast<size_t>(cols) * static_cast<size_t>(rows));

    constexpr int kBlockSize = 4;  // 同类型连续 4 个形成可合批段；显隐变化改变段内成员与段边界
    for (int row = 0; row < rows; ++row) {
        for (int col = 0; col < cols; ++col) {
            const Kind kind = static_cast<Kind>((row + col / kBlockSize) % 4);
            Item item;
            item.kind = kind;
            item.baseX = margin + static_cast<float>(col) * cellW + (cellW - widgetW) * 0.5f;
            item.baseY = margin + static_cast<float>(row) * cellH + (cellH - widgetH) * 0.5f;
            const float hue = static_cast<float>((row * 3 + col) % 11) / 11.0f;
            switch (kind) {
                case Kind::Color:
                    item.color = MRColor::create();
                    item.color->setRounding(6.0f);
                    item.color->setColor(Vector4(0.25f + 0.6f * hue, 0.35f, 0.85f - 0.5f * hue, 1.0f));
                    item.widget = item.color;
                    break;
                case Kind::Image:
                    item.image = MRImage::create();
                    item.image->setTexture(texture);
                    item.image->setRounding(4.0f);
                    item.widget = item.image;
                    break;
                case Kind::Bar:
                    item.bar = MRProgressBar::create();
                    item.bar->setTrackColor(Vector4(0.20f, 0.22f, 0.26f, 1.0f));
                    item.bar->setFillColor(Vector4(0.20f + 0.5f * hue, 0.55f, 0.95f - 0.4f * hue, 1.0f));
                    item.bar->setProgress(0.25f + 0.6f * hue);
                    item.widget = item.bar;
                    break;
                case Kind::Button:
                    item.button = MRButton::create();
                    item.button->setBackgroundColor(Vector4(0.18f + 0.55f * hue, 0.34f, 0.80f - 0.45f * hue, 1.0f));
                    item.button->setCornerRadius(5.0f);
                    item.widget = item.button;
                    break;
            }
            item.transform = item.widget->getComponent<Transform>();
            item.transform->setPosition(item.baseX, item.baseY, 0.0f);
            item.transform->setSize(widgetW, widgetH);
            scene->addChild(item.widget);
            items.push_back(std::move(item));
        }
    }

    std::vector<double> mainMs;
    std::vector<double> wallMs;
    mainMs.reserve(static_cast<size_t>(options.measureFrames));
    wallMs.reserve(static_cast<size_t>(options.measureFrames));
    uint64_t totalItems = 0;
    uint64_t totalBatches = 0;
    uint64_t totalSsboBatches = 0;
    uint64_t totalStandardBatches = 0;
    uint64_t totalDrawCalls = 0;
    uint64_t rebuildFrames = 0;
    uint64_t hitFrames = 0;
    Clock::time_point frameStart{};
    Clock::time_point lastPresent{};
    bool haveLastPresent = false;
    bool recording = false;

    auto applyDynamicState = [&](uint64_t frame) {
        const float phase = static_cast<float>(frame) * 0.07f;
        for (size_t i = 0; i < items.size(); ++i) {
            Item& item = items[i];
            if (showHide) {
                const bool wantVisible = ((i * 31u + frame * 7u) % 100u) < 70u;
                if (wantVisible != item.visible) {
                    item.visible = wantVisible;
                    item.widget->setVisible(wantVisible);
                    if (!wantVisible) {
                        continue;
                    }
                }
                if (!item.visible) {
                    continue;
                }
            }
            if (!motion) {
                continue;
            }
            if ((i % 2u) == 0u) {
                const float p = phase + static_cast<float>(i) * 0.37f;
                item.transform->setPosition(item.baseX + std::sin(p) * 2.5f, item.baseY + std::cos(p * 0.7f) * 2.0f, 0.0f);
            }
            if ((i % 5u) == 0u) {
                const float t = 0.5f + 0.5f * std::sin(phase + static_cast<float>(i) * 0.13f);
                switch (item.kind) {
                    case Kind::Color:
                        item.color->setColor(Vector4(0.2f + 0.6f * t, 0.5f, 1.0f - 0.5f * t, 1.0f));
                        break;
                    case Kind::Image:
                        item.widget->setAlpha(0.72f + 0.28f * t);
                        break;
                    case Kind::Bar:
                        item.bar->setProgress(0.1f + 0.85f * t);
                        break;
                    case Kind::Button:
                        item.button->setBackgroundColor(Vector4(0.25f + 0.5f * t, 0.35f, 0.85f - 0.4f * t, 1.0f));
                        break;
                }
            }
        }
    };

    auto onBegin = engine->events().onFrameBegin.connect([&]() {
        const auto frameState = engine->getFrameState();
        const uint64_t frame = frameState->frameNumber;
        applyDynamicState(frame);
        frameStart = Clock::now();
        recording = frame >= static_cast<uint64_t>(options.warmupFrames);
    });

    auto onBeforePresent = engine->events().onBeforePresent.connect([&]() {
        const Clock::time_point now = Clock::now();
        if (haveLastPresent && recording) {
            wallMs.push_back(std::chrono::duration_cast<std::chrono::duration<double, std::milli>>(now - lastPresent).count());
        }
        lastPresent = now;
        haveLastPresent = true;
        if (!recording) {
            return;
        }
        mainMs.push_back(std::chrono::duration_cast<std::chrono::duration<double, std::milli>>(now - frameStart).count());
        const auto frameState = engine->getFrameState();
        const auto& stats = *frameState->batchStatistics;
        totalItems += stats.renderItemCount;
        totalBatches += stats.batchCount;
        totalSsboBatches += stats.ssboBatchCount;
        totalStandardBatches += stats.standardBatchCount;
        totalDrawCalls += frameState->drawCallCount;
        if (stats.cacheMissCount > 0) {
            ++rebuildFrames;
        } else {
            ++hitFrames;
        }
    });

    engine->render();

    double sumMain = 0.0;
    for (double value : mainMs) {
        sumMain += value;
    }
    double sumWall = 0.0;
    for (double value : wallMs) {
        sumWall += value;
    }
    const double count = static_cast<double>(std::max<size_t>(1, mainMs.size()));
    const double wallCount = static_cast<double>(std::max<size_t>(1, wallMs.size()));

    std::printf(
        "STRESS_JSON {\"scenario\":\"%s\",\"threads\":%d,\"cols\":%d,\"rows\":%d,\"widgets\":%zu,"
        "\"warmup\":%d,\"frames\":%zu,"
        "\"avgMs\":%.4f,\"p50Ms\":%.4f,\"p95Ms\":%.4f,\"minMs\":%.4f,\"maxMs\":%.4f,"
        "\"avgWallMs\":%.4f,"
        "\"avgItems\":%.2f,\"avgBatches\":%.2f,\"avgSsboBatches\":%.2f,\"avgStandardBatches\":%.2f,"
        "\"avgDrawCalls\":%.2f,\"rebuildFrames\":%llu,\"hitFrames\":%llu}\n",
        options.scenario.c_str(), options.multithread ? 1 : 0, cols, rows, items.size(),
        options.warmupFrames, mainMs.size(),
        sumMain / count,
        percentile(mainMs, 0.50),
        percentile(mainMs, 0.95),
        percentile(mainMs, 0.0),
        percentile(mainMs, 1.0),
        sumWall / wallCount,
        static_cast<double>(totalItems) / count,
        static_cast<double>(totalBatches) / count,
        static_cast<double>(totalSsboBatches) / count,
        static_cast<double>(totalStandardBatches) / count,
        static_cast<double>(totalDrawCalls) / count,
        static_cast<unsigned long long>(rebuildFrames),
        static_cast<unsigned long long>(hitFrames));
    std::fflush(stdout);
    return 0;
}
