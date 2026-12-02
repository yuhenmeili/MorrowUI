#ifndef MORROW_GUI_MRCOLORPICKER_H
#define MORROW_GUI_MRCOLORPICKER_H

#include <memory>
#include <string>
#include <vector>

#include "morrow/base/EventDispatcher.h"
#include "morrow/base/UIWidget.h"
#include "morrow/core/Observable.h"
#include "morrow/elements/MRPopup.h"

namespace morrow {

/// 颜色选择面板（Godot ColorPicker 风格，固有尺寸）：左侧 SV 选色区 + 明度条；
/// 右侧 4 行通道（RGB / HSV 模式可切换，每行 = 渐变轨道滑块 + 数值输入）、
/// 十六进制输入、新旧颜色预览；底部预设色板 + 最近使用。
/// 可直接嵌入任意容器，或配合 MRColorPickerPopup 作为弹出面板使用。
class MRColorPicker : public UIWidget {
public:
    struct Events {
        /// 颜色变化。committing=false 为拖动过程中的连续更新（调用方可按连续
        /// 编辑合并撤销）；true 为一次编辑完成（松手、输入提交、点选预设/最近色/旧色）。
        Observable<MRColorPicker&, const Vector4&, bool> onColorChanged;
    };

    /// 创建面板；fontName 为面板文字使用的字体。
    static std::shared_ptr<MRColorPicker> create(const std::string& fontName = "default");

    ~MRColorPicker() override;

    /// 面板固有尺寸（子控件按此尺寸排布，不随 setSize 重排）。
    static Vector2 panelSize();

    /// 设置当前颜色（不触发事件），并同步全部控件。
    void setColor(const Vector4& color);

    /// 获取当前颜色。
    const Vector4& getColor() const;

    /// 设置"旧颜色"（预览区下半部分，点击即恢复），不触发事件。
    void setPreviousColor(const Vector4& color);

    /// 获取"旧颜色"。
    const Vector4& getPreviousColor() const;

    /// 设置预设色板（面板底部第一行，最多 16 个，多余忽略）。点选预设保持当前 alpha。
    void setPresets(const std::vector<Vector4>& presets);

    /// 设置最近使用颜色（面板底部第二行，最多 16 个）。
    void setRecentColors(const std::vector<Vector4>& recent);

    /// 获取最近使用颜色（每次编辑完成后自动记录，去重置顶）。
    const std::vector<Vector4>& getRecentColors() const;

    Events& events();

private:
    explicit MRColorPicker(const std::string& fontName);

    struct Impl;

    std::unique_ptr<Impl> m_impl;
    Events m_events;
};

/// 颜色选择弹出面板：承载 MRColorPicker，对齐锚点弹出，点击面板外任意位置自动关闭。
/// 挂载后自身铺满父容器以拦截外部点击，面板本体始终夹在父容器范围内；
/// Esc 关闭由宿主按需处理（与其他弹出层一致）。
class MRColorPickerPopup : public MRPopup {
public:
    /// 创建弹出面板；fontName 为面板文字使用的字体。
    static std::shared_ptr<MRColorPickerPopup> create(const std::string& fontName = "default");

    /// 在世界系锚点矩形（中心原点、Y 向上）下方弹出，面板左缘对齐锚点左缘；
    /// 下方放不下时改到锚点上方，越界时夹回父容器内。
    void showBelow(const Math::Rect& anchorWorldBounds);

    /// 在父容器坐标（左上原点、Y 向下）指定面板左上角；越界时夹回父容器内。
    void popup(float x, float y) override;

    /// 面板内嵌的颜色选择面板。
    const std::shared_ptr<MRColorPicker>& picker() const;

    void update(FrameStateSharedPtr frameState) override;

private:
    explicit MRColorPickerPopup(const std::string& fontName);

    /// 让弹出层铺满父容器（拦截面板外的点击）。
    void fillParent();

    std::shared_ptr<MRColorPicker> m_picker;
    EventConnection m_outsideTouch;
};

}  // namespace morrow

#endif  // MORROW_GUI_MRCOLORPICKER_H
