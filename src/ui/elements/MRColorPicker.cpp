#include "morrow/elements/MRColorPicker.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwctype>
#include <functional>

#include "morrow/base/Interaction.h"
#include "morrow/base/TouchEvent.h"
#include "morrow/base/Transform.h"
#include "morrow/elements/MRButton.h"
#include "morrow/elements/MRColor.h"
#include "morrow/elements/MRLabel.h"
#include "morrow/elements/MRLineEdit.h"
#include "renderer/resource/ssbo/layouts/GradientSSBOLayout.h"

namespace morrow {
namespace {

// ------------------------------------------------------------------ 布局常量
constexpr float kPanelWidth = 600.0f;
constexpr float kPanelHeight = 304.0f;
constexpr float kPadding = 12.0f;
// 选色区 / 通道行起始 y：顶部一行放模式按钮
constexpr float kTop = 40.0f;
constexpr float kSvSize = 200.0f;
constexpr float kValueBarWidth = 16.0f;
constexpr float kValueBarGap = 8.0f;
constexpr float kRowX = 250.0f;
constexpr float kRowLabelWidth = 18.0f;
constexpr float kRowTrackX = kRowX + kRowLabelWidth + 4.0f;
constexpr float kRowTrackWidth = 206.0f;
constexpr float kRowTrackHeight = 18.0f;
constexpr float kRowEditX = 484.0f;
constexpr float kRowEditWidth = 60.0f;
constexpr float kRowHeight = 28.0f;
constexpr float kRowGap = 4.0f;
constexpr float kPreviewX = 560.0f;
constexpr float kPreviewWidth = 28.0f;
constexpr float kSwatchPitch = 36.0f;
constexpr float kSwatchWidth = 30.0f;
constexpr float kSwatchHeight = 20.0f;
constexpr size_t kMaxSwatches = 16;
// SV 选色区光标外径
constexpr float kCursorSize = 20.0f;
// 弹出面板与父容器边缘的最小间距
constexpr float kPopupMargin = 4.0f;

const Vector4 kTextColor(0.88f, 0.90f, 0.94f, 1.0f);
const Vector4 kMutedColor(0.62f, 0.66f, 0.73f, 1.0f);
const Vector4 kFieldColor(0.075f, 0.085f, 0.105f, 1.0f);
const Vector4 kFieldFocusedColor(0.10f, 0.13f, 0.18f, 1.0f);
const Vector4 kAccentColor(0.18f, 0.34f, 0.59f, 1.0f);
const Vector4 kAccentHoverColor(0.27f, 0.49f, 0.78f, 1.0f);
const Vector4 kButtonColor(0.16f, 0.19f, 0.24f, 1.0f);
const Vector4 kButtonHoverColor(0.24f, 0.29f, 0.36f, 1.0f);
const Vector4 kCursorDarkColor(0.08f, 0.09f, 0.11f, 1.0f);
const Vector4 kWhiteColor(1.0f, 1.0f, 1.0f, 1.0f);
const Vector4 kBlackColor(0.0f, 0.0f, 0.0f, 1.0f);

// ------------------------------------------------------------------ 颜色换算
struct HSV {
    float h = 0.0f;
    float s = 0.0f;
    float v = 0.0f;
};

Vector4 clampColor(const Vector4& color) {
    return Vector4(std::clamp(color.x, 0.0f, 1.0f), std::clamp(color.y, 0.0f, 1.0f), std::clamp(color.z, 0.0f, 1.0f), std::clamp(color.w, 0.0f, 1.0f));
}

/// 单通道：mix(1, clamp(p - 1, 0, 1), s) * v，p = abs(fract(h + offset) * 6 - 3)。
/// 与 gradient.frag 的 hsv2rgb 同一公式，保证滑块轨道与 C++ 颜色一致。
float rgbChannel(HSV hsv, float offset) {
    const float p = std::fmod(hsv.h + offset, 1.0f) * 6.0f - 3.0f;
    return hsv.v * (1.0f + (std::clamp(std::abs(p) - 1.0f, 0.0f, 1.0f) - 1.0f) * hsv.s);
}

Vector4 hsvToRgb(HSV hsv, float alpha) {
    hsv.h = hsv.h - std::floor(hsv.h);
    return Vector4(rgbChannel(hsv, 1.0f), rgbChannel(hsv, 2.0f / 3.0f), rgbChannel(hsv, 1.0f / 3.0f), alpha);
}

HSV rgbToHsv(const Vector4& color) {
    const float r = std::clamp(color.x, 0.0f, 1.0f);
    const float g = std::clamp(color.y, 0.0f, 1.0f);
    const float b = std::clamp(color.z, 0.0f, 1.0f);
    const float max = std::max({r, g, b});
    const float min = std::min({r, g, b});
    const float delta = max - min;
    HSV hsv;
    hsv.v = max;
    hsv.s = max > 0.0f ? delta / max : 0.0f;
    if (delta <= 0.0f)
        hsv.h = 0.0f;
    else if (max == r)
        hsv.h = std::fmod((g - b) / delta + 6.0f, 6.0f) / 6.0f;
    else if (max == g)
        hsv.h = ((b - r) / delta + 2.0f) / 6.0f;
    else
        hsv.h = ((r - g) / delta + 4.0f) / 6.0f;
    return hsv;
}

int toByte(float value) {
    return std::clamp(static_cast<int>(std::lround(value * 255.0f)), 0, 255);
}

/// 显示用十六进制：不透明时 "#RRGGBB"，否则 "#RRGGBBAA"。
std::wstring hexText(const Vector4& color) {
    char buffer[16];
    const int count = color.w >= 1.0f ? std::snprintf(buffer, sizeof(buffer), "#%02X%02X%02X", toByte(color.x), toByte(color.y), toByte(color.z))
                                      : std::snprintf(buffer, sizeof(buffer), "#%02X%02X%02X%02X", toByte(color.x), toByte(color.y), toByte(color.z), toByte(color.w));
    return std::wstring(buffer, buffer + std::max(count, 0));
}

int hexDigit(wchar_t character) {
    if (character >= L'0' && character <= L'9')
        return character - L'0';
    if (character >= L'a' && character <= L'f')
        return character - L'a' + 10;
    if (character >= L'A' && character <= L'F')
        return character - L'A' + 10;
    return -1;
}

/// 解析 "#RRGGBB[AA]"（# 可省略、大小写不限、首尾空白忽略）；6 位时 alpha 置 1。
bool parseHex(const std::wstring& text, Vector4& color) {
    size_t begin = 0;
    size_t end = text.size();
    while (begin < end && iswspace(text[begin]))
        ++begin;
    while (end > begin && iswspace(text[end - 1]))
        --end;
    if (begin < end && text[begin] == L'#')
        ++begin;
    const size_t length = end - begin;
    if (length != 6 && length != 8)
        return false;
    int values[4] = {255, 255, 255, 255};
    for (size_t index = 0; index < length; index += 2) {
        const int high = hexDigit(text[begin + index]);
        const int low = hexDigit(text[begin + index + 1]);
        if (high < 0 || low < 0)
            return false;
        values[index / 2] = high * 16 + low;
    }
    color = Vector4(values[0] / 255.0f, values[1] / 255.0f, values[2] / 255.0f, values[3] / 255.0f);
    return true;
}

/// 浮点分量 → 通道下标
float componentOf(const Vector4& color, size_t index) {
    switch (index) {
        case 0:
            return color.x;
        case 1:
            return color.y;
        case 2:
            return color.z;
        default:
            return color.w;
    }
}

Vector4 withComponent(const Vector4& color, size_t index, float value) {
    Vector4 result = color;
    switch (index) {
        case 0:
            result.x = value;
            break;
        case 1:
            result.y = value;
            break;
        case 2:
            result.z = value;
            break;
        default:
            result.w = value;
            break;
    }
    return result;
}

// ------------------------------------------------------------------ 控件
/// 渐变面片：gradient shader 的程序化渐变（线性/色相/SV/透明度棋盘/圆环）。
class Gradient : public UIWidget {
public:
    enum class Mode {
        Linear = 0,
        Hue = 1,
        SaturationValue = 2,
        Alpha = 3,
        Ring = 4,
    };

    static std::shared_ptr<Gradient> create() {
        return std::shared_ptr<Gradient>(new Gradient());
    }

    void setMode(Mode mode) {
        m_material->setFloat("mode", static_cast<float>(mode));
    }

    void setVertical(bool vertical) {
        m_material->setFloat("direction", vertical ? 1.0f : 0.0f);
    }

    void setParam(float param) {
        m_material->setFloat("param", param);
    }

    void setThickness(float thickness) {
        m_material->setFloat("thickness", thickness);
    }

    void setColor(const Vector4& color) {
        m_material->setVector("color0", color);
    }

    void setColors(const Vector4& from, const Vector4& to) {
        m_material->setVector("color0", from);
        m_material->setVector("color1", to);
    }

private:
    Gradient() : UIWidget(true) {
        setWidgetType("MRGradient");
        m_material->setShader("gradient");
        m_material->setSSBOLayout(std::make_shared<GradientSSBOLayout>());
        m_material->setFloat("rounding", 0.0f);
        m_material->setFloat("mode", 0.0f);
        m_material->setFloat("direction", 0.0f);
        m_material->setFloat("param", 0.0f);
        m_material->setFloat("thickness", 0.0f);
        m_material->setVector("color0", kBlackColor);
        m_material->setVector("color1", kWhiteColor);
        m_material->setVector("displaySize", getComponent<Transform>()->getSize());
        getComponent<Transform>()->addSizeChangeListener([this]() {
            m_material->setVector("displaySize", getComponent<Transform>()->getSize());
        });
    }
};

/// 渐变轨道滑块：Gradient 轨道 + 拇指，值域 0..1（水平：左 0 右 1；垂直：下 0 上 1）。
class GradientSlider : public UIWidget {
public:
    static std::shared_ptr<GradientSlider> create(bool vertical) {
        auto slider = std::shared_ptr<GradientSlider>(new GradientSlider(vertical));
        slider->addChild(slider->m_track);
        slider->addChild(slider->m_thumbOutline);
        slider->addChild(slider->m_thumb);
        return slider;
    }

    Gradient& track() {
        return *m_track;
    }

    /// 程序化回写值（不触发回调）。
    void setValue(float value) {
        m_value = std::clamp(value, 0.0f, 1.0f);
        layoutThumb();
    }

    float getValue() const {
        return m_value;
    }

    /// 值变化回调：dragging=true 为拖动中，false 为松手时的最终值。
    void setValueCallback(std::function<void(float, bool)> callback) {
        m_callback = std::move(callback);
    }

private:
    explicit GradientSlider(bool vertical) : UIWidget(false), m_vertical(vertical) {
        setWidgetType("MRGradientSlider");
        m_track = Gradient::create();
        m_track->setVertical(vertical);
        m_thumbOutline = MRColor::create();
        m_thumbOutline->setColor(kCursorDarkColor);
        m_thumbOutline->setRounding(3.0f);
        m_thumb = MRColor::create();
        m_thumb->setColor(kWhiteColor);
        m_thumb->setRounding(2.0f);
        // 拇指：水平滑块为竖条，垂直滑块为横条
        m_thumbSize = vertical ? Vector2(20.0f, 4.0f) : Vector2(8.0f, 20.0f);
        m_thumbOutline->getTransform()->setSize(m_thumbSize.x + 2.0f, m_thumbSize.y + 2.0f);
        m_thumb->getTransform()->setSize(m_thumbSize.x, m_thumbSize.y);
        getComponent<Transform>()->addSizeChangeListener([this]() { layoutThumb(); });
        // 拖拽依赖平台层指针捕获：出界后 MOVE/RELEASE 仍路由回本控件
        auto interaction = addComponent<Interaction>();
        interaction->setClickEnabled(false);
        interaction->setLongPressEnabled(false);
        m_touch = interaction->addEventListener(TOUCH_EVENT_TYPE_TOUCH, [this](TouchEvent& event) {
            m_dragging = true;
            updateFromPosition(event);
        });
        m_move = interaction->addEventListener(TOUCH_EVENT_TYPE_MOVE, [this](TouchEvent& event) {
            if (m_dragging)
                updateFromPosition(event);
        });
        m_release = interaction->addEventListener(TOUCH_EVENT_TYPE_RELEASE, [this](TouchEvent&) {
            if (!m_dragging)
                return;
            m_dragging = false;
            if (m_callback)
                m_callback(m_value, false);
        });
    }

    void updateFromPosition(const TouchEvent& event) {
        const Math::Rect bounds = m_track->getWorldSpaceAABB();
        float value = m_value;
        if (m_vertical) {
            const float height = bounds.Max.y - bounds.Min.y;
            if (height > 0.0f)
                value = (event.positionY - bounds.Min.y) / height;
        } else {
            const float width = bounds.Max.x - bounds.Min.x;
            if (width > 0.0f)
                value = (event.positionX - bounds.Min.x) / width;
        }
        m_value = std::clamp(value, 0.0f, 1.0f);
        layoutThumb();
        if (m_callback)
            m_callback(m_value, true);
    }

    void layoutThumb() {
        const Vector3 size = getComponent<Transform>()->getSize();
        m_track->getTransform()->setSize(size.x, size.y);
        float centerX = size.x * 0.5f;
        float centerY = size.y * 0.5f;
        if (m_vertical)
            centerY = (1.0f - m_value) * size.y;
        else
            centerX = m_value * size.x;
        m_thumbOutline->getTransform()->setPosition(centerX - m_thumbSize.x * 0.5f - 1.0f, centerY - m_thumbSize.y * 0.5f - 1.0f, 0.2f);
        m_thumb->getTransform()->setPosition(centerX - m_thumbSize.x * 0.5f, centerY - m_thumbSize.y * 0.5f, 0.2f);
    }

    bool m_vertical = false;
    bool m_dragging = false;
    float m_value = 0.0f;
    Vector2 m_thumbSize = Vector2(8.0f, 20.0f);
    std::function<void(float, bool)> m_callback;
    std::shared_ptr<Gradient> m_track;
    MRColorSharedPtr m_thumbOutline;
    MRColorSharedPtr m_thumb;
    EventConnection m_touch;
    EventConnection m_move;
    EventConnection m_release;
};

std::shared_ptr<MRLabel> makeLabel(const std::string& fontName, const std::wstring& text, float x, float y, float width, float height, const Vector4& color) {
    auto label = std::make_shared<MRLabel>();
    label->setText(text, fontName);
    label->setFontSize(13.0f);
    label->setFontColor(color);
    label->setAlign(HorizontalAlignment::LEFT, VerticalAlignment::CENTER);
    label->getTransform()->setPosition(x, y, 0.0f);
    label->getTransform()->setSize(width, height);
    return label;
}

std::shared_ptr<MRLineEdit> makeEdit(const std::string& fontName, float x, float y, float width, float height) {
    auto edit = MRLineEdit::create();
    edit->setFontName(fontName);
    edit->setFontSize(13.0f);
    edit->setTextColor(kTextColor);
    edit->setBackgroundColor(kFieldColor);
    edit->setFocusedBackgroundColor(kFieldFocusedColor);
    edit->getTransform()->setPosition(x, y, 0.0f);
    edit->getTransform()->setSize(width, height);
    return edit;
}

std::shared_ptr<MRButton> makeButton(const std::string& fontName, const std::wstring& text, float x, float y, float width, float height) {
    auto button = MRButton::create();
    button->setText(text, fontName);
    button->setTextFontSize(13.0f);
    button->setCornerRadius(3.0f);
    button->getTransform()->setPosition(x, y, 0.0f);
    button->getTransform()->setSize(width, height);
    return button;
}

void styleButton(const std::shared_ptr<MRButton>& button, bool active) {
    button->setTextColor(active ? kWhiteColor : kMutedColor);
    button->setBackgroundColor(active ? kAccentColor : kButtonColor);
    button->setHoverColor(active ? kAccentHoverColor : kButtonHoverColor);
    button->setPressedColor(kAccentColor);
}

}  // namespace

// ==================================================================== MRColorPicker
struct MRColorPicker::Impl {
    Impl(MRColorPicker& picker, const std::string& font) : owner(picker), fontName(font) {}

    struct Row {
        std::shared_ptr<MRLabel> label;
        std::shared_ptr<GradientSlider> slider;
        std::shared_ptr<MRLineEdit> edit;
        Observable<MRTextEdit&, const std::wstring&>::Connection submit;
    };

    MRColorPicker& owner;
    std::string fontName;
    Vector4 color = kWhiteColor;
    Vector4 previous = kWhiteColor;
    bool hsvMode = false;
    bool svDragging = false;
    std::vector<Vector4> presets;
    std::vector<Vector4> recent;

    std::shared_ptr<Gradient> saturationValue;
    std::shared_ptr<Gradient> cursorOutline;
    std::shared_ptr<Gradient> cursorRing;
    std::shared_ptr<GradientSlider> valueBar;
    std::vector<Row> rows;
    std::shared_ptr<MRButton> rgbButton;
    std::shared_ptr<MRButton> hsvButton;
    std::shared_ptr<MRLineEdit> hexEdit;
    std::shared_ptr<MRColor> previewNew;
    std::shared_ptr<MRColor> previewOld;
    std::vector<std::shared_ptr<MRColor>> presetSwatches;
    std::vector<std::shared_ptr<MRColor>> recentSwatches;
    std::vector<EventConnection> presetClicks;
    std::vector<EventConnection> recentClicks;
    Observable<BaseButton&>::Connection rgbClick;
    Observable<BaseButton&>::Connection hsvClick;
    Observable<MRTextEdit&, const std::wstring&>::Connection hexSubmit;
    EventConnection previewOldClick;
    EventConnection svTouch;
    EventConnection svMove;
    EventConnection svRelease;

    // ------------------------------------------------------------ 通道读写
    /// 通道显示范围：RGB 为 0..255；HSV 为 H 0..360、S/V 0..100；A 恒为 0..255。
    float channelMax(size_t index) const {
        if (hsvMode) {
            switch (index) {
                case 0:
                    return 360.0f;
                case 1:
                case 2:
                    return 100.0f;
                default:
                    break;
            }
        }
        return 255.0f;
    }

    float channelValue(size_t index) const {
        if (hsvMode && index < 3) {
            const HSV hsv = rgbToHsv(color);
            switch (index) {
                case 0:
                    return hsv.h * 360.0f;
                case 1:
                    return hsv.s * 100.0f;
                default:
                    return hsv.v * 100.0f;
            }
        }
        return componentOf(color, index) * 255.0f;
    }

    Vector4 withChannel(size_t index, float value) const {
        if (hsvMode && index < 3) {
            HSV hsv = rgbToHsv(color);
            switch (index) {
                case 0:
                    hsv.h = value / 360.0f;
                    break;
                case 1:
                    hsv.s = value / 100.0f;
                    break;
                default:
                    hsv.v = value / 100.0f;
                    break;
            }
            return hsvToRgb(hsv, color.w);
        }
        return withComponent(color, index, value / 255.0f);
    }

    const wchar_t* channelLabel(size_t index) const {
        static const wchar_t* rgb[4] = {L"R", L"G", L"B", L"A"};
        static const wchar_t* hsv[4] = {L"H", L"S", L"V", L"A"};
        return (hsvMode ? hsv : rgb)[index];
    }

    /// 通道行轨道渐变：R/G/B 为"该通道 0 → 1"，A 为透明度棋盘；
    /// H 为色相条，S 为同明度灰 → 纯色，V 为黑 → 同色相全明度。
    Gradient::Mode trackMode(size_t index) const {
        if (hsvMode)
            return index == 0 ? Gradient::Mode::Hue : Gradient::Mode::Linear;
        return index == 3 ? Gradient::Mode::Alpha : Gradient::Mode::Linear;
    }

    void trackColors(size_t index, Vector4& from, Vector4& to) const {
        const Vector4 opaque(color.x, color.y, color.z, 1.0f);
        if (hsvMode) {
            const HSV hsv = rgbToHsv(color);
            switch (index) {
                case 0:
                    from = kWhiteColor;
                    to = kWhiteColor;
                    break;
                case 1:
                    from = hsvToRgb(HSV{hsv.h, 0.0f, hsv.v}, 1.0f);
                    to = hsvToRgb(HSV{hsv.h, 1.0f, hsv.v}, 1.0f);
                    break;
                case 2:
                    from = kBlackColor;
                    to = hsvToRgb(HSV{hsv.h, hsv.s, 1.0f}, 1.0f);
                    break;
                default:
                    from = to = opaque;
                    break;
            }
            return;
        }
        from = to = opaque;
        from = withComponent(from, index, 0.0f);
        to = withComponent(to, index, 1.0f);
    }

    // ------------------------------------------------------------ 状态同步
    void syncControls() {
        const HSV hsv = rgbToHsv(color);
        // SV 选色区 + 光标（光标中心 = (s, 1 - v)）
        saturationValue->setColor(hsvToRgb(HSV{hsv.h, 1.0f, 1.0f}, 1.0f));
        const Vector3 svSize = saturationValue->getTransform()->getSize();
        const float cursorX = hsv.s * svSize.x - kCursorSize * 0.5f;
        const float cursorY = (1.0f - hsv.v) * svSize.y - kCursorSize * 0.5f;
        cursorOutline->getTransform()->setPosition(cursorX, cursorY, 0.2f);
        cursorRing->getTransform()->setPosition(cursorX, cursorY, 0.2f);
        valueBar->track().setColors(kBlackColor, hsvToRgb(HSV{hsv.h, hsv.s, 1.0f}, 1.0f));
        valueBar->setValue(hsv.v);

        for (size_t index = 0; index < rows.size(); ++index) {
            Row& row = rows[index];
            row.label->setText(channelLabel(index), fontName);
            Vector4 from;
            Vector4 to;
            trackColors(index, from, to);
            row.slider->track().setMode(trackMode(index));
            row.slider->track().setColors(from, to);
            row.slider->setValue(channelValue(index) / channelMax(index));
            row.edit->setText(std::to_wstring(static_cast<int>(std::lround(channelValue(index)))));
        }

        hexEdit->setText(hexText(color));
        previewNew->setColor(color);
        previewOld->setColor(previous);
        styleButton(rgbButton, !hsvMode);
        styleButton(hsvButton, hsvMode);
        for (size_t index = 0; index < presetSwatches.size(); ++index)
            presetSwatches[index]->setColor(index < presets.size() ? Vector4(presets[index].x, presets[index].y, presets[index].z, 1.0f) : kFieldColor);
        for (size_t index = 0; index < recentSwatches.size(); ++index) {
            const bool used = index < recent.size();
            recentSwatches[index]->setColor(used ? Vector4(recent[index].x, recent[index].y, recent[index].z, 1.0f) : kFieldColor);
            if (auto interaction = recentSwatches[index]->getComponent<Interaction>())
                interaction->setInteractionEnabled(used);
        }
    }

    /// 记录最近使用（按 8bit 量化去重置顶，上限 16）。
    void pushRecent(const Vector4& value) {
        const auto same = [&value](const Vector4& other) {
            return toByte(value.x) == toByte(other.x) && toByte(value.y) == toByte(other.y) && toByte(value.z) == toByte(other.z) && toByte(value.w) == toByte(other.w);
        };
        recent.erase(std::remove_if(recent.begin(), recent.end(), same), recent.end());
        recent.insert(recent.begin(), value);
        if (recent.size() > kMaxSwatches)
            recent.resize(kMaxSwatches);
    }

    /// 改色：同步控件 → 通知；committing 时记录最近使用。
    void change(const Vector4& next, bool committing) {
        color = clampColor(next);
        syncControls();
        owner.events().onColorChanged.notify(owner, color, committing);
        if (committing)
            pushRecent(color);
    }

    void updateSaturationValue(const TouchEvent& event) {
        const Math::Rect bounds = saturationValue->getWorldSpaceAABB();
        const float width = bounds.Max.x - bounds.Min.x;
        const float height = bounds.Max.y - bounds.Min.y;
        if (width <= 0.0f || height <= 0.0f)
            return;
        HSV hsv = rgbToHsv(color);
        hsv.s = std::clamp((event.positionX - bounds.Min.x) / width, 0.0f, 1.0f);
        hsv.v = std::clamp((bounds.Max.y - event.positionY) / height, 0.0f, 1.0f);
        change(hsvToRgb(hsv, color.w), false);
    }

    std::shared_ptr<MRColor> makeSwatch(float x, float y) {
        auto swatch = MRColor::create();
        swatch->setColor(kFieldColor);
        swatch->setRounding(3.0f);
        swatch->getTransform()->setPosition(x, y, 0.0f);
        swatch->getTransform()->setSize(kSwatchWidth, kSwatchHeight);
        swatch->addComponent<Interaction>()->setClickEnabled(false);
        owner.addChild(swatch);
        return swatch;
    }

    // ------------------------------------------------------------ 构建
    void build() {
        // SV 选色区：光标 = 深色宽环 + 白色窄环（任意底色上都可见）
        saturationValue = Gradient::create();
        saturationValue->setMode(Gradient::Mode::SaturationValue);
        saturationValue->getTransform()->setPosition(kPadding, kTop, 0.0f);
        saturationValue->getTransform()->setSize(kSvSize, kSvSize);
        cursorOutline = Gradient::create();
        cursorOutline->setMode(Gradient::Mode::Ring);
        cursorOutline->setParam(5.5f);
        cursorOutline->setThickness(5.0f);
        cursorOutline->setColor(kCursorDarkColor);
        cursorOutline->getTransform()->setSize(kCursorSize, kCursorSize);
        cursorRing = Gradient::create();
        cursorRing->setMode(Gradient::Mode::Ring);
        cursorRing->setParam(5.5f);
        cursorRing->setThickness(2.5f);
        cursorRing->setColor(kWhiteColor);
        cursorRing->getTransform()->setSize(kCursorSize, kCursorSize);
        saturationValue->addChild(cursorOutline);
        saturationValue->addChild(cursorRing);
        if (auto interaction = saturationValue->addComponent<Interaction>()) {
            interaction->setClickEnabled(false);
            interaction->setLongPressEnabled(false);
            svTouch = interaction->addEventListener(TOUCH_EVENT_TYPE_TOUCH, [this](TouchEvent& event) {
                svDragging = true;
                updateSaturationValue(event);
            });
            svMove = interaction->addEventListener(TOUCH_EVENT_TYPE_MOVE, [this](TouchEvent& event) {
                if (svDragging)
                    updateSaturationValue(event);
            });
            svRelease = interaction->addEventListener(TOUCH_EVENT_TYPE_RELEASE, [this](TouchEvent&) {
                if (!svDragging)
                    return;
                svDragging = false;
                change(color, true);
            });
        }
        owner.addChild(saturationValue);

        // 明度条（垂直）
        valueBar = GradientSlider::create(true);
        valueBar->getTransform()->setPosition(kPadding + kSvSize + kValueBarGap, kTop, 0.0f);
        valueBar->getTransform()->setSize(kValueBarWidth, kSvSize);
        valueBar->setValueCallback([this](float value, bool dragging) {
            HSV hsv = rgbToHsv(color);
            hsv.v = value;
            change(hsvToRgb(hsv, color.w), !dragging);
        });
        owner.addChild(valueBar);

        // 4 行通道：标签 + 渐变滑块 + 数值输入
        rows.reserve(4);
        for (size_t index = 0; index < 4; ++index) {
            const float rowY = kTop + static_cast<float>(index) * (kRowHeight + kRowGap);
            Row row;
            row.label = makeLabel(fontName, L"", kRowX, rowY, kRowLabelWidth, kRowHeight, kTextColor);
            owner.addChild(row.label);
            row.slider = GradientSlider::create(false);
            row.slider->getTransform()->setPosition(kRowTrackX, rowY + (kRowHeight - kRowTrackHeight) * 0.5f, 0.0f);
            row.slider->getTransform()->setSize(kRowTrackWidth, kRowTrackHeight);
            row.slider->setValueCallback([this, index](float value, bool dragging) { change(withChannel(index, value * channelMax(index)), !dragging); });
            owner.addChild(row.slider);
            row.edit = makeEdit(fontName, kRowEditX, rowY, kRowEditWidth, kRowHeight);
            owner.addChild(row.edit);
            row.submit = row.edit->events().onSubmitted.connect([this, index](MRTextEdit&, const std::wstring& text) {
                const std::string narrow(text.begin(), text.end());
                char* end = nullptr;
                const float value = std::strtof(narrow.c_str(), &end);
                if (narrow.empty() || end != narrow.c_str() + narrow.size()) {
                    syncControls();
                    return;
                }
                change(withChannel(index, std::clamp(value, 0.0f, channelMax(index))), true);
            });
            rows.push_back(std::move(row));
        }

        // 模式按钮
        rgbButton = makeButton(fontName, L"RGB", kPanelWidth - kPadding - 56.0f * 2.0f - 4.0f, 8.0f, 56.0f, 24.0f);
        hsvButton = makeButton(fontName, L"HSV", kPanelWidth - kPadding - 56.0f, 8.0f, 56.0f, 24.0f);
        rgbClick = rgbButton->events().onClicked.connect([this](BaseButton&) {
            hsvMode = false;
            syncControls();
        });
        hsvClick = hsvButton->events().onClicked.connect([this](BaseButton&) {
            hsvMode = true;
            syncControls();
        });
        owner.addChild(rgbButton);
        owner.addChild(hsvButton);

        // 十六进制输入
        owner.addChild(makeLabel(fontName, L"HEX", kRowX, 174.0f, 40.0f, 24.0f, kTextColor));
        hexEdit = makeEdit(fontName, kRowX + 42.0f, 172.0f, kRowEditX + kRowEditWidth - kRowX - 42.0f, 26.0f);
        hexSubmit = hexEdit->events().onSubmitted.connect([this](MRTextEdit&, const std::wstring& text) {
            Vector4 parsed;
            if (parseHex(text, parsed))
                change(parsed, true);
            else
                syncControls();
        });
        owner.addChild(hexEdit);

        // 新旧颜色预览：点旧颜色即恢复
        previewNew = MRColor::create();
        previewNew->setRounding(3.0f);
        previewNew->getTransform()->setPosition(kPreviewX, kTop, 0.0f);
        previewNew->getTransform()->setSize(kPreviewWidth, 60.0f);
        owner.addChild(previewNew);
        previewOld = MRColor::create();
        previewOld->setRounding(3.0f);
        previewOld->getTransform()->setPosition(kPreviewX, kTop + 64.0f, 0.0f);
        previewOld->getTransform()->setSize(kPreviewWidth, 60.0f);
        if (auto interaction = previewOld->addComponent<Interaction>()) {
            interaction->setClickEnabled(false);
            previewOldClick = interaction->addEventListener(TOUCH_EVENT_TYPE_RELEASE, [this](TouchEvent&) { change(previous, true); });
        }
        owner.addChild(previewOld);

        // 预设色板（第一行）+ 最近使用（第二行）
        for (size_t index = 0; index < kMaxSwatches; ++index) {
            const float x = kPadding + static_cast<float>(index) * kSwatchPitch;
            presetSwatches.push_back(makeSwatch(x, 248.0f));
            recentSwatches.push_back(makeSwatch(x, 274.0f));
            presetClicks.push_back(presetSwatches.back()->getComponent<Interaction>()->addEventListener(
                TOUCH_EVENT_TYPE_RELEASE, [this, index](TouchEvent&) {
                    if (index >= presets.size())
                        return;
                    // 点选预设保持当前 alpha
                    Vector4 next = presets[index];
                    next.w = color.w;
                    change(next, true);
                }));
            recentClicks.push_back(recentSwatches.back()->getComponent<Interaction>()->addEventListener(
                TOUCH_EVENT_TYPE_RELEASE, [this, index](TouchEvent&) {
                    if (index < recent.size())
                        change(recent[index], true);
                }));
        }
    }
};

MRColorPicker::MRColorPicker(const std::string& fontName) : UIWidget(false), m_impl(std::make_unique<Impl>(*this, fontName)) {
    setWidgetType("MRColorPicker");
    getTransform()->setSize(kPanelWidth, kPanelHeight);
}

MRColorPicker::~MRColorPicker() = default;

std::shared_ptr<MRColorPicker> MRColorPicker::create(const std::string& fontName) {
    auto picker = std::shared_ptr<MRColorPicker>(new MRColorPicker(fontName));
    picker->m_impl->build();
    picker->m_impl->syncControls();
    return picker;
}

Vector2 MRColorPicker::panelSize() {
    return Vector2(kPanelWidth, kPanelHeight);
}

void MRColorPicker::setColor(const Vector4& color) {
    m_impl->color = clampColor(color);
    m_impl->syncControls();
}

const Vector4& MRColorPicker::getColor() const {
    return m_impl->color;
}

void MRColorPicker::setPreviousColor(const Vector4& color) {
    m_impl->previous = clampColor(color);
    m_impl->syncControls();
}

const Vector4& MRColorPicker::getPreviousColor() const {
    return m_impl->previous;
}

void MRColorPicker::setPresets(const std::vector<Vector4>& presets) {
    m_impl->presets = presets;
    if (m_impl->presets.size() > kMaxSwatches)
        m_impl->presets.resize(kMaxSwatches);
    m_impl->syncControls();
}

void MRColorPicker::setRecentColors(const std::vector<Vector4>& recent) {
    m_impl->recent = recent;
    if (m_impl->recent.size() > kMaxSwatches)
        m_impl->recent.resize(kMaxSwatches);
    m_impl->syncControls();
}

const std::vector<Vector4>& MRColorPicker::getRecentColors() const {
    return m_impl->recent;
}

MRColorPicker::Events& MRColorPicker::events() {
    return m_events;
}

// ==================================================================== MRColorPickerPopup
MRColorPickerPopup::MRColorPickerPopup(const std::string& fontName) : MRPopup("MRColorPickerPopup") {
    m_picker = MRColorPicker::create(fontName);
    if (m_background) {
        m_background->setColor(Vector4(0.11f, 0.12f, 0.15f, 1.0f));
        m_background->setRounding(6.0f);
        m_background->getTransform()->setSize(kPanelWidth, kPanelHeight);
    }
}

std::shared_ptr<MRColorPickerPopup> MRColorPickerPopup::create(const std::string& fontName) {
    auto popup = std::shared_ptr<MRColorPickerPopup>(new MRColorPickerPopup(fontName));
    popup->initializePopup();
    popup->addChild(popup->m_picker);
    // 自身铺满父容器：面板外的按下即关闭（面板内的空白处落在子控件之间，同样回到自身，需按位置排除）
    if (auto interaction = popup->addComponent<Interaction>()) {
        interaction->setClickEnabled(false);
        popup->m_outsideTouch = interaction->addEventListener(TOUCH_EVENT_TYPE_TOUCH, [weak = std::weak_ptr<MRColorPickerPopup>(popup)](TouchEvent& event) {
            const auto self = weak.lock();
            if (!self || !self->m_picker)
                return;
            const Math::Rect panel = self->m_picker->getWorldSpaceAABB();
            if (!panel.Contains(event.positionX, event.positionY))
                self->hide();
        });
    }
    return popup;
}

const std::shared_ptr<MRColorPicker>& MRColorPickerPopup::picker() const {
    return m_picker;
}

void MRColorPickerPopup::fillParent() {
    const auto parent = m_parent ? std::dynamic_pointer_cast<UIWidget>(m_parent) : nullptr;
    if (!parent)
        return;
    const Vector3 parentSize = parent->getTransform()->getSize();
    if (parentSize.x <= 0.0f || parentSize.y <= 0.0f)
        return;
    auto transform = getTransform();
    if (transform->getSize() != parentSize)
        transform->setSize(parentSize.x, parentSize.y);
    transform->setPosition(0.0f, 0.0f, 0.0f);
}

void MRColorPickerPopup::popup(float x, float y) {
    if (!m_parent)
        return;
    fillParent();
    const auto parent = std::dynamic_pointer_cast<UIWidget>(m_parent);
    const Vector3 parentSize = parent ? parent->getTransform()->getSize() : Vector3();
    const float panelX = parentSize.x > 0.0f ? std::clamp(x, kPopupMargin, std::max(kPopupMargin, parentSize.x - kPanelWidth - kPopupMargin)) : x;
    const float panelY = parentSize.y > 0.0f ? std::clamp(y, kPopupMargin, std::max(kPopupMargin, parentSize.y - kPanelHeight - kPopupMargin)) : y;
    m_background->getTransform()->setPosition(panelX, panelY, 0.0f);
    m_picker->getTransform()->setPosition(panelX, panelY, 0.0f);
    setVisible(true);
    m_open = true;
    requestRender("popup");
}

void MRColorPickerPopup::showBelow(const Math::Rect& anchorWorldBounds) {
    const auto parent = m_parent ? std::dynamic_pointer_cast<UIWidget>(m_parent) : nullptr;
    const Math::Rect parentBounds = parent ? parent->getWorldSpaceAABB() : Math::Rect(0.0f, 0.0f, 0.0f, 0.0f);
    // 世界系 Y 向上：面板顶端 = 锚点底边下方 4px；下方放不下则改到锚点上方
    float top = anchorWorldBounds.Min.y - 4.0f;
    if (parent && top - kPanelHeight < parentBounds.Min.y)
        top = anchorWorldBounds.Max.y + 4.0f + kPanelHeight;
    popup(anchorWorldBounds.Min.x - parentBounds.Min.x, parentBounds.Max.y - top);
}

void MRColorPickerPopup::update(FrameStateSharedPtr frameState) {
    fillParent();
    UIWidget::update(frameState);
}

}  // namespace morrow
