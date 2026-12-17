//
// ImageDemo.cpp — Image 组件能力展示
//
// 五张卡片集中展示 MRImage 的能力与渲染特性，一张卡片同时展示多个功能点：
//   1. 圆角阶梯 × 图片墙合批 — 15 张同纹理图片，圆角 0→56 阶梯 + alpha 呼吸
//      动画仍合并为 1 个 SSBO 批次（setRounding + 实例属性动画）
//   2. 纹理集与 UV 裁剪 — 图集按名取 region 并叠加圆角；setScissor 取源图
//      子区域实现放大镜（TextureAtlas + setScissor）
//   3. 程序化纹理与阴影 — CPU 生成 RGBA 直接上屏，Shadow 外圈柔光 / 偏移投影
//   4. 九宫格拉伸与空心 — bg_toast 切图（边框 8px）：静态拉伸 / 宽度动画 /
//      14×14 退化压缩 / 中心区关闭（setPatchMargins / setPatchDrawCenter）
//   5. 九宫格平铺 — TILE / TILE_FIT 横纵轴独立设置，双轴平铺（setPatchAxisMode）
//
// 批渲染统计 / 对象快照 / 帧数限制等调试能力已拆分至 DebugDemo。
//

#include <cmath>
#include <fstream>
#include <iterator>

#include "morrow/Engine.h"
#include "morrow/Texture.h"
#include "morrow/atlas/TextureAtlas.h"
#include "morrow/base/Shadow.h"
#include "morrow/base/Transform.h"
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

std::shared_ptr<MRColor> createCard(float x, float y, float width, float height) {
    auto card = MRColor::create();
    card->setColor(0.99f, 0.995f, 1.0f, 1.0f);
    card->setRounding(14.0f);
    card->getComponent<Transform>()->setPosition(x, y, -0.2f);
    card->getComponent<Transform>()->setSize(width, height);
    return card;
}

void addCardTitle(const Scene2DSharedPtr& scene, const std::wstring& title, const std::wstring& description, float x, float y, float width) {
    scene->addChild(createLabel(title, x + 24.0f, y + 14.0f, width - 48.0f, 36.0f, 23.0f));
    scene->addChild(createLabel(description, x + 24.0f, y + 50.0f, width - 48.0f, 30.0f, 16.0f));
}

/// 深色面板上的浅色标注（九宫格卡片用）
std::shared_ptr<MRLabel> createPatchCaption(const std::wstring& text, float x, float y, float width) {
    auto label = createLabel(text, x, y, width, 26.0f, 15.0f, HorizontalAlignment::CENTER);
    label->setFontColor(0.82f, 0.85f, 0.9f, 1.0f);
    return label;
}

std::shared_ptr<MRImage> createImage(const TextureSharedPtr& texture, float x, float y, float width, float height) {
    auto image = MRImage::create();
    image->setTexture(texture);
    auto transform = image->getComponent<Transform>();
    transform->setPosition(x, y, 0.0f);
    transform->setSize(width, height);
    return image;
}

// 模拟网络下载 / 打包资源：整文件读入内存，走 buffer 装配与解码路径
std::shared_ptr<std::vector<unsigned char>> readFileBytes(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file.is_open()) {
        LOG_E("readFileBytes: failed to open {}", path);
        return nullptr;
    }
    return std::make_shared<std::vector<unsigned char>>((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

// CPU 生成 256x256 程序化纹理：对角渐变 + 棋盘格 + 中心圆环
std::shared_ptr<Texture> createProceduralTexture() {
    constexpr int size = 256;
    std::vector<unsigned char> pixels(static_cast<size_t>(size * size * 4));
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const size_t index = (static_cast<size_t>(y) * size + x) * 4;
            const bool checker = ((x / 16) + (y / 16)) % 2 == 0;
            const float gradient = static_cast<float>(x + y) / (2 * size - 2);
            const int dx = x - size / 2;
            const int dy = y - size / 2;
            const float radius = std::sqrt(static_cast<float>(dx * dx + dy * dy));
            const bool ring = radius > 78.0f && radius < 92.0f;

            unsigned char r = static_cast<unsigned char>(40.0f + 180.0f * gradient);
            unsigned char g = static_cast<unsigned char>(60.0f + 150.0f * (1.0f - gradient));
            unsigned char b = checker ? 220 : 90;
            if (ring) {
                r = 255;
                g = 140;
                b = 20;
            }
            pixels[index + 0] = r;
            pixels[index + 1] = g;
            pixels[index + 2] = b;
            pixels[index + 3] = 255;
        }
    }
    auto data = std::shared_ptr<std::vector<unsigned char>>(
        new std::vector<unsigned char>(std::move(pixels)));
    auto texture = Texture::create();
    texture->setTextureData(data, size, size);
    return texture;
}

// CPU 生成 48x48 九宫格平铺演示纹理（边框 12px）：奶油底 + 青色圆点（24px
// 周期，平铺无缝），四角珊瑚/青/琥珀/紫纯色确认"四角不变形"——圆点重复
// 周期即平铺周期，一目了然
std::shared_ptr<Texture> createTilePatchTexture() {
    constexpr int size = 48;
    constexpr int inset = 12;
    std::vector<unsigned char> pixels(static_cast<size_t>(size * size * 4), 255);
    const unsigned char cornerColors[4][3] = {{238, 108, 99}, {56, 168, 158}, {243, 183, 71}, {132, 112, 202}};
    const unsigned char background[3] = {248, 246, 239};
    const unsigned char dot[3] = {64, 152, 166};
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const size_t index = (static_cast<size_t>(y) * size + x) * 4;
            const bool left = x < inset;
            const bool right = x >= size - inset;
            const bool top = y < inset;
            const bool bottom = y >= size - inset;
            pixels[index + 0] = background[0];
            pixels[index + 1] = background[1];
            pixels[index + 2] = background[2];
            if ((left || right) && (top || bottom)) {
                const int corner = (left ? 0 : 1) + (top ? 0 : 2);
                pixels[index + 0] = cornerColors[corner][0];
                pixels[index + 1] = cornerColors[corner][1];
                pixels[index + 2] = cornerColors[corner][2];
            } else {
                // 圆点格子：24px 周期对角圆点（半径 5），边缘与中心同格，平铺无缝
                const int cellX = x % 24;
                const int cellY = y % 24;
                const int dx = cellX < 12 ? cellX - 6 : cellX - 18;
                const int dy = cellY < 12 ? cellY - 6 : cellY - 18;
                if (dx * dx + dy * dy <= 25) {
                    pixels[index + 0] = dot[0];
                    pixels[index + 1] = dot[1];
                    pixels[index + 2] = dot[2];
                }
            }
        }
    }
    auto data = std::shared_ptr<std::vector<unsigned char>>(
        new std::vector<unsigned char>(std::move(pixels)));
    auto texture = Texture::create();
    texture->setTextureData(data, size, size);
    return texture;
}

}  // namespace

int main() {
    EngineOptions engineOptions;
    // 窗口加高到 1440：三行卡片（含两行九宫格）的排版空间
    engineOptions.windowInfo.height = 1440;
    EngineSharedPtr engine = std::make_shared<Engine>(engineOptions);

    auto scene = engine->getWindow()->scene2D();
    engine->getWindow()->setClearColor(0.92f, 0.95f, 0.98f, 1.0f);
    engine->addFonts({FontInfo{
        .name = "default",
        .path = "assets/fonts/MorrowSansCN1.1-Regular.otf",
    }});

    scene->addChild(createLabel(L"Image Showcase", 60.0f, 26.0f, 1800.0f, 54.0f, 36.0f));
    scene->addChild(createLabel(L"MRImage 能力展示：圆角 / 合批 / 图集 / 裁剪 / 阴影 / 程序化纹理 / 九宫格", 60.0f, 80.0f, 1800.0f, 36.0f, 20.0f));

    constexpr float top = 140.0f;
    constexpr float middle = 580.0f;
    constexpr float bottom = 1020.0f;
    constexpr float cardWidth = 880.0f;
    constexpr float cardHeight = 420.0f;
    constexpr float left = 60.0f;
    constexpr float right = 980.0f;

    const auto brickTexture = Texture::create();
    brickTexture->setImageUrl("assets/textures/brickwall.ktx2");
    const auto carTexture = Texture::create();
    carTexture->setImageUrl("assets/textures/car.png");
    const auto toastTexture = Texture::create();
    toastTexture->setImageUrl("assets/textures/bg_toast.png");
    // 图集整体走内存路径：.atlas 文本字节 + .basis 页编码字节一次性传入构造，
    // 与 URL 路径（TextureAtlas(fileUrl, imagesDir)）等价
    auto atlas = std::make_shared<TextureAtlas>(readFileBytes("assets/textures/frame_animation/atlas_speed.atlas"),
                                                readFileBytes("assets/textures/frame_animation/atlas_speed.basis"), false);

    // ---------------------------------------------------------------------
    // 1. 圆角阶梯 × 图片墙合批：15 张同纹理图片，一卡双功能点——
    //    每列圆角递增（shader 圆角，无需预处理贴图），alpha 呼吸动画不断批
    // ---------------------------------------------------------------------
    scene->addChild(createCard(left, top, cardWidth, cardHeight));
    addCardTitle(scene, L"圆角阶梯 × 图片墙合批", L"15 张同纹理图片：圆角 0→56 阶梯；alpha 呼吸仍合并为 1 个 SSBO 批次", left, top, cardWidth);
    std::vector<std::shared_ptr<MRImage>> wallImages;
    for (int index = 0; index < 15; ++index) {
        const int column = index % 5;
        const int row = index / 5;
        auto image = createImage(brickTexture, left + 50.0f + column * 164.0f, top + 110.0f + row * 100.0f, 144.0f, 88.0f);
        image->setRounding(static_cast<float>(column) * 14.0f);
        wallImages.push_back(image);
        scene->addChild(image);
    }
    scene->addChild(createLabel(L"每列圆角 0 / 14 / 28 / 42 / 56；alpha 是每实例属性，动画不影响合批", left + 50.0f, top + 390.0f, cardWidth - 100.0f, 28.0f, 16.0f));
    {
        // 呼吸动画：alpha 是 SSBO 每实例属性，动画不影响合批；
        // 循环由 Tween 架构保证（setLoop(-1) 无限循环）
        auto wallTween = Tween::create(0.0f, 1.0f, 2.0f);
        wallTween->setLoop(-1);
        wallTween->setEase(EaseType::Linear).onUpdate([wallImages](float value) {
            for (size_t i = 0; i < wallImages.size(); ++i) {
                const float phase = value + static_cast<float>(i) * 0.07f;
                const float alpha = 0.55f + 0.45f * std::sin(phase * 3.14159265f * 2.0f);
                wallImages[i]->getComponent<MeshRenderer>()->getMaterial()->setFloat("alpha", alpha);
            }
        });
        wallTween->play();
        TweenManager::getInstance().addTween(wallTween);
    }

    // ---------------------------------------------------------------------
    // 2. 纹理集与 UV 裁剪：图集按名取 region 并叠加圆角；
    //    setScissor 取源图子区域实现放大镜
    // ---------------------------------------------------------------------
    scene->addChild(createCard(right, top, cardWidth, cardHeight));
    addCardTitle(scene, L"纹理集与 UV 裁剪", L"左侧：TextureAtlas 按名取 region + 圆角递增；右侧：setScissor 子区域放大", right, top, cardWidth);
    const char* regionNames[] = {"O_HundredDigit_1.png", "O_SingleDigit_3.png", "O_TensDigit_6.png"};
    for (int index = 0; index < 3; ++index) {
        auto image = MRImage::create();
        image->setTexture(atlas, regionNames[index]);
        image->setRounding(static_cast<float>(index) * 14.0f);
        auto transform = image->getComponent<Transform>();
        transform->setPosition(right + 40.0f + index * 150.0f, top + 110.0f, 0.0f);
        transform->setSize(130.0f, 200.0f);
        scene->addChild(image);
    }
    scene->addChild(createLabel(L"图集 region + 圆角 0 / 14 / 28", right + 40.0f, top + 320.0f, 440.0f, 28.0f, 16.0f));

    scene->addChild(createImage(carTexture, right + 520.0f, top + 120.0f, 150.0f, 150.0f));
    auto zoomImage = createImage(carTexture, right + 700.0f, top + 105.0f, 165.0f, 165.0f);
    zoomImage->setRounding(16.0f);
    scene->addChild(zoomImage);
    scene->addChild(createLabel(L"原图", right + 520.0f, top + 278.0f, 150.0f, 28.0f, 16.0f, HorizontalAlignment::CENTER));
    scene->addChild(createLabel(L"setScissor 放大", right + 690.0f, top + 278.0f, 175.0f, 28.0f, 16.0f, HorizontalAlignment::CENTER));
    // setImageUrl 在首次渲染时才同步解码，加载完成前 getWidth()/getHeight() 为 0，
    // 直接计算 UV 会得到 NaN（采样变黑）。订阅 onLoaded，尺寸就绪后再应用裁剪。
    // 连接必须留在 main 作用域：Connection 析构即断开
    auto scissorConnection = carTexture->onLoaded().connect([carTexture, zoomImage]() {
        const float sourceWidth = static_cast<float>(carTexture->getWidth());
        const float sourceHeight = static_cast<float>(carTexture->getHeight());
        zoomImage->setScissor(sourceWidth * 0.30f, sourceHeight * 0.30f, sourceWidth * 0.25f, sourceHeight * 0.25f);
    });

    // ---------------------------------------------------------------------
    // 3. 程序化纹理与阴影：CPU 生成 RGBA 直接上屏；
    //    Shadow 组件柔光 / 偏移投影，圆角自动跟随属主
    // ---------------------------------------------------------------------
    scene->addChild(createCard(left, middle, cardWidth, cardHeight));
    addCardTitle(scene, L"程序化纹理与阴影", L"CPU 生成的 RGBA 经 setTextureData 直接上屏；Shadow 柔光 / 偏移投影", left, middle, cardWidth);
    {
        const auto proceduralTexture = createProceduralTexture();
        auto shadowColor = createImage(proceduralTexture, left + 60.0f, middle + 110.0f, 190.0f, 190.0f);
        shadowColor->setRounding(18.0f);
        {
            auto shadow = shadowColor->addComponent<Shadow>();
            shadow->setShadowBlur(24.0f);
            // rounding 不设置 → 自动跟随属主的 18px 圆角
        }
        scene->addChild(shadowColor);

        auto circleImage = createImage(proceduralTexture, left + 320.0f, middle + 110.0f, 190.0f, 190.0f);
        circleImage->setRounding(95.0f);
        {
            auto shadow = circleImage->addComponent<Shadow>();
            shadow->setShadowBlur(32.0f);
            shadow->setShadowSpread(4.0f);
        }
        scene->addChild(circleImage);

        auto offsetImage = createImage(proceduralTexture, left + 590.0f, middle + 110.0f, 190.0f, 190.0f);
        offsetImage->setRounding(24.0f);
        {
            auto shadow = offsetImage->addComponent<Shadow>();
            shadow->setShadowOffset(Vector2(12.0f, 12.0f));
            shadow->setShadowColor(Vector4(0.25f, 0.3f, 0.4f, 0.55f));
            shadow->setShadowBlur(16.0f);
        }
        scene->addChild(offsetImage);

        scene->addChild(createLabel(L"柔光 blur 24", left + 60.0f, middle + 310.0f, 190.0f, 28.0f, 16.0f, HorizontalAlignment::CENTER));
        scene->addChild(createLabel(L"blur 32 + spread 4", left + 320.0f, middle + 310.0f, 190.0f, 28.0f, 16.0f, HorizontalAlignment::CENTER));
        scene->addChild(createLabel(L"偏移 (12,12) 投影", left + 590.0f, middle + 310.0f, 190.0f, 28.0f, 16.0f, HorizontalAlignment::CENTER));
    }

    // ---------------------------------------------------------------------
    // 4. 九宫格拉伸与空心：bg_toast 切图（436×120，边框 8px）——
    //    描边与四角固定，宽度变化只更新 displaySize uniform，无几何重建。
    //    切图描边为浅色，底部垫深色 MRColor 面板保证边框可见
    // ---------------------------------------------------------------------
    scene->addChild(createCard(right, middle, cardWidth, cardHeight));
    addCardTitle(scene, L"九宫格拉伸 setPatchMargins", L"toast 切图边框 8px：四角与描边固定，尺寸动画零几何重建", right, middle, cardWidth);
    auto patchBackdrop = MRColor::create();
    patchBackdrop->setColor(0.14f, 0.15f, 0.18f, 1.0f);
    patchBackdrop->setRounding(10.0f);
    patchBackdrop->getComponent<Transform>()->setPosition(right + 24.0f, middle + 96.0f, -0.1f);
    patchBackdrop->getComponent<Transform>()->setSize(cardWidth - 48.0f, 306.0f);
    scene->addChild(patchBackdrop);

    auto patchStatic = createImage(toastTexture, right + 44.0f, middle + 120.0f, 330.0f, 92.0f);
    patchStatic->setPatchMargins(8.0f, 8.0f, 8.0f, 8.0f);
    scene->addChild(patchStatic);
    scene->addChild(createPatchCaption(L"静态拉伸 330×92", right + 44.0f, middle + 218.0f, 330.0f));

    auto patchHollow = createImage(toastTexture, right + 434.0f, middle + 120.0f, 330.0f, 92.0f);
    patchHollow->setPatchMargins(8.0f, 8.0f, 8.0f, 8.0f);
    patchHollow->setPatchDrawCenter(false);
    scene->addChild(patchHollow);
    scene->addChild(createPatchCaption(L"空心（中心区关闭）", right + 434.0f, middle + 218.0f, 330.0f));

    auto patchAnimated = createImage(toastTexture, right + 44.0f, middle + 268.0f, 160.0f, 92.0f);
    patchAnimated->setPatchMargins(8.0f, 8.0f, 8.0f, 8.0f);
    scene->addChild(patchAnimated);
    {
        // 宽度动画：尺寸变化只更新 displaySize uniform，无几何重建、无参数重算
        auto patchTween = Tween::create(160.0f, 380.0f, 2.0f);
        patchTween->setLoop(-1);
        patchTween->setEase(EaseType::InOutQuad).onUpdate([patchAnimated](float value) {
            patchAnimated->getComponent<Transform>()->setSize(value, 92.0f);
        });
        patchTween->play();
        TweenManager::getInstance().addTween(patchTween);
    }

    // 图集路径：.atlas 帧带 split 字段时 setTexture(atlas, name) 自动启用九宫格
    auto splitAtlas = std::make_shared<TextureAtlas>("assets/textures/nine_patch/bg_toast.atlas", "assets/textures/nine_patch/");
    auto patchAtlas = MRImage::create();
    patchAtlas->setTexture(splitAtlas, "toast");
    auto patchAtlasTransform = patchAtlas->getComponent<Transform>();
    patchAtlasTransform->setPosition(right + 434.0f, middle + 268.0f, 0.0f);
    patchAtlasTransform->setSize(260.0f, 92.0f);
    scene->addChild(patchAtlas);

    auto patchDegenerate = createImage(toastTexture, right + 724.0f, middle + 300.0f, 14.0f, 14.0f);
    patchDegenerate->setPatchMargins(8.0f, 8.0f, 8.0f, 8.0f);
    scene->addChild(patchDegenerate);
    scene->addChild(createPatchCaption(L"宽度动画 160→380", right + 44.0f, middle + 366.0f, 330.0f));
    scene->addChild(createPatchCaption(L"图集 split 自动启用", right + 434.0f, middle + 366.0f, 260.0f));
    scene->addChild(createPatchCaption(L"14×14 退化压缩", right + 700.0f, middle + 366.0f, 150.0f));

    // ---------------------------------------------------------------------
    // 5. 九宫格平铺：TILE / TILE_FIT 横纵轴独立设置；四角纯色确认不变形，
    //    圆点图案的重复周期即平铺周期；整数平铺按份数取整、不出现截断
    // ---------------------------------------------------------------------
    constexpr float tileRowHeight = 240.0f;
    scene->addChild(createCard(left, bottom, 1800.0f, tileRowHeight));
    addCardTitle(scene, L"九宫格平铺 setPatchAxisMode", L"边区与中心区按源尺寸重复平铺；TILE_FIT 份数取整不截断；横纵轴独立设置", left, bottom, 1800.0f);
    const auto tileTexture = createTilePatchTexture();
    struct TileCase {
        const wchar_t* label;
        NinePatchAxisMode horizontal;
        NinePatchAxisMode vertical;
        float width;
        float height;
    };
    const TileCase tileCases[] = {
        {L"横向 TILE", NinePatchAxisMode::TILE, NinePatchAxisMode::STRETCH, 85.0f, 45.0f},
        {L"纵向 TILE", NinePatchAxisMode::STRETCH, NinePatchAxisMode::TILE, 43.0f, 60.0f},
        {L"横向 TILE_FIT", NinePatchAxisMode::TILE_FIT, NinePatchAxisMode::STRETCH, 85.0f, 45.0f},
        {L"双轴 TILE", NinePatchAxisMode::TILE, NinePatchAxisMode::TILE, 85.0f, 60.0f},
        {L"双轴 TILE_FIT", NinePatchAxisMode::TILE_FIT, NinePatchAxisMode::TILE_FIT, 85.0f, 60.0f},
    };
    float tileX = left + 80.0f;
    for (const auto& tileCase : tileCases) {
        auto image = createImage(tileTexture, tileX, bottom + 104.0f, tileCase.width, tileCase.height);
        image->setPatchMargins(12.0f, 12.0f, 12.0f, 12.0f);
        image->setPatchAxisMode(tileCase.horizontal, tileCase.vertical);
        scene->addChild(image);
        scene->addChild(createLabel(tileCase.label, tileX - 30.0f, bottom + 180.0f, tileCase.width + 60.0f, 24.0f, 14.0f, HorizontalAlignment::CENTER));
        tileX += tileCase.width + 100.0f;
    }

    LOG_I("ImageDemo started");
    engine->render();
    return 0;
}
