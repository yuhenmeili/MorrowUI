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
    engineOptions.multithread = false;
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
    richText->getComponent<Transform>()->setPosition(820.0f, 455.0f, 0.0f);
    richText->getComponent<Transform>()->setSize(900.0f, 300.0f);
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

    // 文字阴影（SDF 图集）：柔光与投影两种典型用法
    scene->addChild(createLabel(L"文字阴影（SDF 图集）", fontName, 120.0f, 650.0f, 620.0f, 40.0f, 26.0f));
    auto glowLabel = createLabel(L"Glow：黑色柔光，零偏移", fontName, 120.0f, 700.0f, 620.0f, 44.0f, 26.0f);
    glowLabel->setTextShadowColor(Vector4(0.0f, 0.0f, 0.0f, 0.7f));
    glowLabel->setTextShadowOffset(Vector2(0.0f, 0.0f));
    glowLabel->setTextShadowBlur(6.0f);
    scene->addChild(glowLabel);

    auto dropLabel = createLabel(L"Drop：偏移 (3, 3) 软投影", fontName, 120.0f, 755.0f, 620.0f, 44.0f, 26.0f);
    dropLabel->setTextShadowColor(Vector4(0.0f, 0.0f, 0.0f, 0.7f));
    dropLabel->setTextShadowOffset(Vector2(3.0f, 3.0f));
    dropLabel->setTextShadowBlur(4.0f);
    scene->addChild(dropLabel);

    // SDF 文字特效：描边 / 柔化 / 组合（font shader 逐实例参数，见 MRLabel 描边 API）
    scene->addChild(createLabel(L"文字特效（描边 / 柔化）", fontName, 120.0f, 820.0f, 620.0f, 40.0f, 26.0f));

    auto outlineLabel = createLabel(L"Outline：白字黑描边 3px", fontName, 120.0f, 865.0f, 620.0f, 44.0f, 26.0f);
    outlineLabel->setFontColor(Vector4(0.96f, 0.96f, 0.96f, 1.0f));
    outlineLabel->setOutlineColor(Vector4(0.05f, 0.07f, 0.10f, 1.0f));
    outlineLabel->setOutlineWidth(3.0f);
    scene->addChild(outlineLabel);

    auto colorOutlineLabel = createLabel(L"Outline：黄字深蓝描边 4px", fontName, 120.0f, 915.0f, 620.0f, 44.0f, 26.0f);
    colorOutlineLabel->setFontColor(Vector4(1.0f, 0.85f, 0.1f, 1.0f));
    colorOutlineLabel->setOutlineColor(Vector4(0.08f, 0.15f, 0.45f, 1.0f));
    colorOutlineLabel->setOutlineWidth(4.0f);
    scene->addChild(colorOutlineLabel);

    // 柔光 = 同色半透明描边 + 过渡带；外扩 + 过渡带受距离场表示范围限制
    //（约 8 × sdfScale 控件像素，26px 字号约 4.7px，shader 内自动收窄）
    auto softGlowLabel = createLabel(L"Soft glow：同色柔光（宽 3 / 柔化 1.5）", fontName, 120.0f, 965.0f, 620.0f, 44.0f, 26.0f);
    softGlowLabel->setFontColor(Vector4(1.0f, 0.4f, 0.1f, 1.0f));
    softGlowLabel->setOutlineColor(Vector4(1.0f, 0.4f, 0.1f, 0.55f));
    softGlowLabel->setOutlineWidth(3.0f);
    softGlowLabel->setOutlineSoftness(1.5f);
    scene->addChild(softGlowLabel);

    auto outlineShadowLabel = createLabel(L"Outline + Drop：描边与投影组合", fontName, 120.0f, 1015.0f, 620.0f, 44.0f, 26.0f);
    outlineShadowLabel->setOutlineColor(Vector4(0.0f, 0.0f, 0.0f, 1.0f));
    outlineShadowLabel->setOutlineWidth(3.0f);
    outlineShadowLabel->setTextShadowColor(Vector4(0.0f, 0.0f, 0.0f, 0.6f));
    outlineShadowLabel->setTextShadowOffset(Vector2(3.0f, 3.0f));
    outlineShadowLabel->setTextShadowBlur(4.0f);
    scene->addChild(outlineShadowLabel);

    LOG_I("TextDemo started: text input, rich text, label alignment and text effects");
    engine->render();
    return 0;
}
