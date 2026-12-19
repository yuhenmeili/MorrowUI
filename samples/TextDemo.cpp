#include "morrow/Engine.h"
#include "morrow/base/Transform.h"
#include "morrow/elements/MRColor.h"
#include "morrow/elements/MRLabel.h"
#include "morrow/elements/MRLineEdit.h"
#include "morrow/elements/MRRichTextLabel.h"
#include "morrow/elements/MRTextEdit.h"
//
// Created by 0060328 on 25-10-9.
//
using namespace morrow;

namespace {

std::shared_ptr<MRLabel> createLabel(const std::wstring& text, const std::string& fontName, float x, float y, float width, float height, float fontSize,
                                     HorizontalAlignment horizontal = HorizontalAlignment::LEFT, VerticalAlignment vertical = VerticalAlignment::CENTER) {
    auto label = std::make_shared<MRLabel>();
    label->setText(text, fontName);
    label->setFontSize(fontSize);
    label->setFontColor(0.12f, 0.16f, 0.22f, 1.0f);
    label->setAlign(horizontal, vertical);
    label->getComponent<Transform>()->setPosition(x, y, 0.0f);
    label->getComponent<Transform>()->setSize(width, height);
    return label;
}

void addAlignmentSample(const Scene2DSharedPtr& scene, const std::string& fontName, const std::wstring& text, float x, float y, HorizontalAlignment horizontal,
                        VerticalAlignment vertical) {
    constexpr float width = 280.0f;
    constexpr float height = 105.0f;

    auto background = MRColor::create();
    background->setColor(0.92f, 0.95f, 0.98f, 1.0f);
    background->setRounding(8.0f);
    background->getComponent<Transform>()->setPosition(x, y, -0.1f);
    background->getComponent<Transform>()->setSize(width, height);
    scene->addChild(background);

    auto label = createLabel(text, fontName, x, y, width, height, 20.0f, horizontal, vertical);
    scene->addChild(label);
}

}  // namespace

int main() {
    EngineOptions engineOptions;
    // engineOptions.multithread = false;
    EngineSharedPtr engine = std::make_shared<Engine>(engineOptions);

    auto scene = engine->getWindow()->scene2D();
    engine->getWindow()->setClearColor(1.0f, 1.0f, 1.0f, 1.0f);

    FontInfo fontInfo = {.name = "debug_morrow_20", .path = "assets/fonts/MorrowSansCN1.1-Regular.otf"};
    engine->addFonts({fontInfo});

    const std::string fontName = fontInfo.name;

    scene->addChild(createLabel(L"文本输入组件", fontName, 120.0f, 90.0f, 620.0f, 48.0f, 30.0f));

    auto multiLineEdit = MRTextEdit::create();
    multiLineEdit->getComponent<Transform>()->setPosition(120.0f, 160.0f, 0.0f);
    multiLineEdit->getComponent<Transform>()->setSize(620.0f, 260.0f);
    multiLineEdit->setFontName(fontName);
    multiLineEdit->setFontSize(24.0f);
    multiLineEdit->setPlaceholder(L"输入多行备注，按 Enter 换行");
    auto multiLineChangedConnection =
        multiLineEdit->events().onTextChanged.connect(
            [](MRTextEdit&, const std::wstring& text) {
                LOG_I("multi-line text length = {}", text.size());
            });
    scene->addChild(multiLineEdit);

    auto userNameEdit = MRLineEdit::create();
    userNameEdit->getComponent<Transform>()->setPosition(120.0f, 470.0f, 0.0f);
    userNameEdit->getComponent<Transform>()->setSize(620.0f, 58.0f);
    userNameEdit->setFontName(fontName);
    userNameEdit->setFontSize(23.0f);
    userNameEdit->setPlaceholder(L"用户名（单行，按 Enter 提交）");
    userNameEdit->setMaxLength(24);
    auto userNameSubmitConnection =
        userNameEdit->events().onSubmitted.connect(
            [](MRTextEdit&, const std::wstring& text) {
                LOG_I("user name submitted, length = {}", text.size());
            });
    scene->addChild(userNameEdit);

    auto passwordEdit = MRLineEdit::create();
    passwordEdit->getComponent<Transform>()->setPosition(120.0f, 550.0f, 0.0f);
    passwordEdit->getComponent<Transform>()->setSize(620.0f, 58.0f);
    passwordEdit->setFontName(fontName);
    passwordEdit->setFontSize(23.0f);
    passwordEdit->setPlaceholder(L"密码输入");
    passwordEdit->setPasswordMode(true);
    passwordEdit->setMaxLength(32);
    auto passwordSubmitConnection =
        passwordEdit->events().onSubmitted.connect(
            [](MRTextEdit&, const std::wstring& text) {
                LOG_I("password submitted, length = {}", text.size());
            });
    scene->addChild(passwordEdit);

    scene->addChild(createLabel(L"MRLabel 对齐与排版", fontName, 820.0f, 52.0f, 900.0f, 48.0f, 30.0f));
    scene->addChild(createLabel(L"同一固定区域内展示水平和垂直对齐组合", fontName, 820.0f, 92.0f, 900.0f, 34.0f, 18.0f));

    addAlignmentSample(scene, fontName, L"左上 LEFT / TOP", 820.0f, 135.0f, HorizontalAlignment::LEFT, VerticalAlignment::TOP);
    addAlignmentSample(scene, fontName, L"居上 CENTER / TOP", 1120.0f, 135.0f, HorizontalAlignment::CENTER, VerticalAlignment::TOP);
    addAlignmentSample(scene, fontName, L"右上 RIGHT / TOP", 1420.0f, 135.0f, HorizontalAlignment::RIGHT, VerticalAlignment::TOP);
    addAlignmentSample(scene, fontName, L"左下 LEFT / BOTTOM", 820.0f, 260.0f, HorizontalAlignment::LEFT, VerticalAlignment::BOTTOM);
    addAlignmentSample(scene, fontName, L"完全居中", 1120.0f, 260.0f, HorizontalAlignment::CENTER, VerticalAlignment::CENTER);
    addAlignmentSample(scene, fontName, L"右下 RIGHT / BOTTOM", 1420.0f, 260.0f, HorizontalAlignment::RIGHT, VerticalAlignment::BOTTOM);

    auto richText = MRRichTextLabel::create();
    richText->getComponent<Transform>()->setPosition(820.0f, 415.0f, 0.0f);
    richText->getComponent<Transform>()->setSize(900.0f, 210.0f);
    richText->setFontSize(30.0f);
    richText->setFontColor(0.12f, 0.16f, 0.22f, 1.0f);
    richText->setAutoWrap(true);
    richText->setLineSpacing(1.15f);
    richText->setText(
        L"[font_size=38][color=#1570EF]MRRichTextLabel[/color][/font_size][br]"
        L"支持普通文本、[color=#E5484D]混合颜色[/color]和"
        L"[font_size=42][color=#16A36A]不同字号[/color][/font_size]。[br]"
        L"标签可以[color=#7C3AED]嵌套 [font_size=36]组合[/font_size][/color]，"
        L"并根据组件宽度自动换行。",
        fontName);
    scene->addChild(richText);

    // ── 分隔线（MRColor）：隔开上区（文本输入 / 对齐排版 / 富文本）与
    //    下区（SDF 文字阴影 / SDF 描边柔光）五个功能区 ──
    auto separator = MRColor::create();
    separator->setColor(0.86f, 0.88f, 0.91f, 1.0f);
    separator->setRounding(1.0f);
    separator->getComponent<Transform>()->setPosition(120.0f, 622.0f, -0.1f);
    separator->getComponent<Transform>()->setSize(1600.0f, 2.0f);
    scene->addChild(separator);

    // ── SDF 文字阴影（setTextShadow*）：硬阴影 / 柔和阴影 / 发光 / 外扩 ──
    // 阴影剪影 = 字形外扩 spread，高斯衰减 ~1.3×blur；模糊范围受字形 quad
    // 限制（外扩余量约 8 × sdfScale 控件像素），本组用 32px 字号留足衰减空间
    scene->addChild(createLabel(L"SDF 文字阴影 setTextShadow*", fontName, 120.0f, 650.0f, 620.0f, 40.0f, 26.0f));

    auto hardShadowLabel = createLabel(L"硬阴影：偏移 (2,2)，blur 0", fontName, 120.0f, 700.0f, 620.0f, 46.0f, 32.0f);
    hardShadowLabel->setTextShadowColor(Vector4(0.0f, 0.0f, 0.0f, 0.75f));
    hardShadowLabel->setTextShadowOffset(Vector2(2.0f, 2.0f));
    hardShadowLabel->setTextShadowBlur(0.0f);
    scene->addChild(hardShadowLabel);

    auto softShadowLabel = createLabel(L"柔和阴影：偏移 (3,3)，blur 6", fontName, 120.0f, 754.0f, 620.0f, 46.0f, 32.0f);
    softShadowLabel->setTextShadowColor(Vector4(0.0f, 0.0f, 0.0f, 0.7f));
    softShadowLabel->setTextShadowOffset(Vector2(3.0f, 3.0f));
    softShadowLabel->setTextShadowBlur(6.0f);
    scene->addChild(softShadowLabel);

    // 发光 = 零偏移彩色阴影：深色字芯 + 亮色光晕
    auto glowShadowLabel = createLabel(L"发光：零偏移，blur 8", fontName, 120.0f, 808.0f, 620.0f, 46.0f, 32.0f);
    glowShadowLabel->setFontColor(Vector4(0.08f, 0.28f, 0.75f, 1.0f));
    glowShadowLabel->setTextShadowColor(Vector4(0.35f, 0.6f, 1.0f, 0.6f));
    glowShadowLabel->setTextShadowOffset(Vector2(0.0f, 0.0f));
    glowShadowLabel->setTextShadowBlur(8.0f);
    scene->addChild(glowShadowLabel);

    // 外扩 = 硬边剪影外扩（blur 0），一种"色块描边"效果
    auto spreadShadowLabel = createLabel(L"外扩：spread 3", fontName, 120.0f, 862.0f, 620.0f, 46.0f, 32.0f);
    spreadShadowLabel->setTextShadowColor(Vector4(0.85f, 0.25f, 0.2f, 0.9f));
    spreadShadowLabel->setTextShadowOffset(Vector2(0.0f, 0.0f));
    spreadShadowLabel->setTextShadowBlur(0.0f);
    spreadShadowLabel->setTextShadowSpread(3.0f);
    scene->addChild(spreadShadowLabel);

    // ── SDF 描边 / 柔光（setOutline* / setOutlineSoftness）：右区 4 列 × 3 行，
    //    与左列"SDF 文字阴影"标题同高（y=650），行距对齐左列节奏 ──
    // 描边外扩 + 过渡带受距离场表示范围限制（约 8 × sdfScale 控件像素，
    // 24px 字号约 4.4px），请求超出时 shader 自动收窄——"宽 6 收窄"即演示
    scene->addChild(createLabel(L"SDF 描边 setOutline* / 柔光 setOutlineSoftness", fontName, 820.0f, 650.0f, 900.0f, 40.0f, 26.0f));

    auto addEffectLabel = [&](const std::wstring& text, float x, float y) {
        auto label = createLabel(text, fontName, x, y, 220.0f, 44.0f, 24.0f);
        scene->addChild(label);
        return label;
    };
    const Vector4 kOrange = Vector4(1.0f, 0.4f, 0.1f, 1.0f);

    // 第 1 行：描边基础
    auto blackOutlineLabel = addEffectLabel(L"黑描边 3", 820.0f, 700.0f);
    blackOutlineLabel->setFontColor(Vector4(0.96f, 0.96f, 0.96f, 1.0f));
    blackOutlineLabel->setOutlineColor(Vector4(0.05f, 0.07f, 0.10f, 1.0f));
    blackOutlineLabel->setOutlineWidth(3.0f);

    auto blueOutlineLabel = addEffectLabel(L"蓝描边 4", 1045.0f, 700.0f);
    blueOutlineLabel->setFontColor(Vector4(1.0f, 0.85f, 0.1f, 1.0f));
    blueOutlineLabel->setOutlineColor(Vector4(0.08f, 0.15f, 0.45f, 1.0f));
    blueOutlineLabel->setOutlineWidth(4.0f);

    auto sameGlowLabel = addEffectLabel(L"同色柔光", 1270.0f, 700.0f);
    sameGlowLabel->setFontColor(kOrange);
    sameGlowLabel->setOutlineColor(Vector4(1.0f, 0.4f, 0.1f, 0.55f));
    sameGlowLabel->setOutlineWidth(3.0f);
    sameGlowLabel->setOutlineSoftness(1.5f);

    auto outlineShadowLabel = addEffectLabel(L"描边+阴影", 1495.0f, 700.0f);
    outlineShadowLabel->setOutlineColor(Vector4(0.0f, 0.0f, 0.0f, 1.0f));
    outlineShadowLabel->setOutlineWidth(3.0f);
    outlineShadowLabel->setTextShadowColor(Vector4(0.0f, 0.0f, 0.0f, 0.6f));
    outlineShadowLabel->setTextShadowOffset(Vector2(3.0f, 3.0f));
    outlineShadowLabel->setTextShadowBlur(4.0f);

    // 第 2 行：柔化梯度（0.5 = 贴边硬光 → 3 = 大过渡带漫射）与自动收窄
    auto crispGlowLabel = addEffectLabel(L"柔光 0.5", 820.0f, 754.0f);
    crispGlowLabel->setFontColor(kOrange);
    crispGlowLabel->setOutlineColor(Vector4(1.0f, 0.4f, 0.1f, 0.6f));
    crispGlowLabel->setOutlineWidth(2.5f);
    crispGlowLabel->setOutlineSoftness(0.5f);

    auto diffuseGlowLabel = addEffectLabel(L"柔光 3", 1045.0f, 754.0f);
    diffuseGlowLabel->setFontColor(kOrange);
    diffuseGlowLabel->setOutlineColor(Vector4(1.0f, 0.4f, 0.1f, 0.6f));
    diffuseGlowLabel->setOutlineWidth(2.5f);
    diffuseGlowLabel->setOutlineSoftness(3.0f);

    auto narrowWideLabel = addEffectLabel(L"宽 6 收窄", 1270.0f, 754.0f);
    narrowWideLabel->setFontColor(kOrange);
    narrowWideLabel->setOutlineColor(Vector4(1.0f, 0.4f, 0.1f, 0.6f));
    narrowWideLabel->setOutlineWidth(6.0f); // 超出场程，shader 自动收窄到约 3.9

    auto glowShadowComboLabel = addEffectLabel(L"柔光+阴影", 1495.0f, 754.0f);
    glowShadowComboLabel->setFontColor(kOrange);
    glowShadowComboLabel->setOutlineColor(Vector4(1.0f, 0.4f, 0.1f, 0.55f));
    glowShadowComboLabel->setOutlineWidth(2.5f);
    glowShadowComboLabel->setOutlineSoftness(1.5f);
    glowShadowComboLabel->setTextShadowColor(Vector4(0.0f, 0.0f, 0.0f, 0.55f));
    glowShadowComboLabel->setTextShadowOffset(Vector2(2.0f, 2.0f));
    glowShadowComboLabel->setTextShadowBlur(3.0f);

    // 第 3 行：组合玩法
    // 霓虹灯：深色字芯 + 亮青漫射光晕
    auto neonLabel = addEffectLabel(L"霓虹灯", 820.0f, 808.0f);
    neonLabel->setFontColor(Vector4(0.04f, 0.10f, 0.16f, 1.0f));
    neonLabel->setOutlineColor(Vector4(0.1f, 0.9f, 0.95f, 0.9f));
    neonLabel->setOutlineWidth(2.5f);
    neonLabel->setOutlineSoftness(2.0f);

    // 浮雕：浅灰描边 + 微投影
    auto embossLabel = addEffectLabel(L"浮雕", 1045.0f, 808.0f);
    embossLabel->setFontColor(Vector4(0.98f, 0.98f, 0.99f, 1.0f));
    embossLabel->setOutlineColor(Vector4(0.62f, 0.66f, 0.72f, 1.0f));
    embossLabel->setOutlineWidth(2.0f);
    embossLabel->setTextShadowColor(Vector4(0.0f, 0.0f, 0.0f, 0.35f));
    embossLabel->setTextShadowOffset(Vector2(1.0f, 1.0f));
    embossLabel->setTextShadowBlur(1.0f);

    // 烙印：深红字芯 + 暗红外溢
    auto brandLabel = addEffectLabel(L"烙印", 1270.0f, 808.0f);
    brandLabel->setFontColor(Vector4(0.55f, 0.08f, 0.05f, 1.0f));
    brandLabel->setOutlineColor(Vector4(0.32f, 0.02f, 0.02f, 0.7f));
    brandLabel->setOutlineWidth(3.0f);
    brandLabel->setOutlineSoftness(2.5f);

    // 三重组合：柔光描边 + 投影
    auto tripleLabel = addEffectLabel(L"三重组合", 1495.0f, 808.0f);
    tripleLabel->setFontColor(Vector4(0.98f, 0.99f, 1.0f, 1.0f));
    tripleLabel->setOutlineColor(Vector4(0.2f, 0.5f, 1.0f, 0.8f));
    tripleLabel->setOutlineWidth(2.5f);
    tripleLabel->setOutlineSoftness(2.0f);
    tripleLabel->setTextShadowColor(Vector4(0.0f, 0.0f, 0.0f, 0.5f));
    tripleLabel->setTextShadowOffset(Vector2(2.0f, 2.0f));
    tripleLabel->setTextShadowBlur(3.0f);

    LOG_I("TextDemo started: text input, rich text, label alignment, text shadows and outline effects");
    engine->render();
    return 0;
}
