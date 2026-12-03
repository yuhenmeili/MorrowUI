#ifndef MORROW_EDITOR_INSPECTOR_PANEL_H
#define MORROW_EDITOR_INSPECTOR_PANEL_H

#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "morrow/core/Observable.h"
#include "morrow/base/EventDispatcher.h"
#include "morrow/base/UIWidget.h"
#include "panels/EditorPanel.h"

namespace morrow {
class BaseButton;
class MRButton;
class MRCheckBox;
class MRColor;
class MRColorPicker;
class MRColorPickerPopup;
class MRLineEdit;
class MROptionButton;
class MRPopupMenu;
class MRSelectableButton;
class MRSlider;
class MRTextEdit;
class TouchEvent;
class UIWidget;
class Widget;
} // namespace morrow

namespace morrow::editor {
class EditorShell;
struct AssetRecord;
struct InspectorProperty;
struct ProjectFileEntry;

struct InspectorBinding {
    std::string property;
    std::string type;
    std::vector<std::shared_ptr<MRLineEdit>> edits;
    std::shared_ptr<MRButton> button;
    std::shared_ptr<MRLineEdit> resourceField;
    std::shared_ptr<Widget> dropTarget;
    std::shared_ptr<MRCheckBox> checkBox;
    std::shared_ptr<MRSlider> slider;
    std::shared_ptr<MROptionButton> optionButton;
    /// Color 行的当前色色板（点击弹出取色器；连续编辑时同步刷新）。
    std::shared_ptr<MRColor> colorSwatch;
    /// 行尾 R 重置按钮（schema 带默认值的行常驻创建，偏离默认时才显示）。
    std::shared_ptr<MRButton> resetButton;
};

class InspectorPanel : public EditorPanel {
public:
    explicit InspectorPanel(EditorShell& shell);

    std::string assetPropertyAt(float x, float y, const AssetRecord& asset) const;

    void setAssetDropTarget(const std::string& property);

    void refresh(bool force = false);

    /// 应用属性值到全部选中节点；continuous=true 时连续编辑合并为单条撤销。
    void applyValue(const std::string& property, const std::string& value, bool continuous = false);

    void beginLegacyPropertyEdit(const std::string& property, const std::string& value);

    void commitLegacyPropertyEdit();

    void appendLegacyCharacter(unsigned int codepoint);

    /// 取消进行中的 legacy 编辑（搜索/过滤/面板输入），清空状态不提交。
    void cancelLegacyEdit();

    void inspectAsset(const ProjectFileEntry& entry);

    void clearAsset();

private:
    friend class EditorShell;
    friend class EditorLayoutController;

    std::shared_ptr<UIWidget>& panel = m_root;
    std::shared_ptr<MRPopupMenu> assetMenu;
    std::vector<Observable<MRTextEdit&, const std::wstring&>::Connection> editConnections;
    std::vector<Observable<MRSelectableButton&, bool>::Connection> checkConnections;
    std::vector<EventConnection> interactionConnections;
    std::map<std::string, InspectorBinding> bindings;
    std::map<int, std::string> assetMenuIds;
    Observable<MRPopupMenu&, int, const std::wstring&>::Connection assetMenuConnection;
    std::string assetEditProperty;
    std::vector<std::string> assetEditNodeIds;
    std::string assetDropProperty;
    std::string legacyEditProperty;
    std::string legacyEditValue;
    std::string lastSchemaSignature;
    /// 上次刷新时的选中节点 id 序列（只为在选中变化时关闭取色器；不参与重建判定）。
    std::string lastSelectionKey;
    /// 属性搜索过滤词（Enter 提交生效）。
    std::string searchFilter;
    /// 已折叠的分组标题（会话内记忆）。
    std::set<std::string> collapsedComponents;
    std::shared_ptr<MRLineEdit> searchBox;
    EventConnection searchClickConnection;
    std::vector<Observable<BaseButton&>::Connection> headerConnections;
    /// 取色器弹出（MRColorPickerPopup，Godot 式：SV/色相/通道滑块/HEX/预设；面板外点击自动关闭）。
    std::shared_ptr<MRColorPickerPopup> colorPicker;
    std::string colorEditProperty;
    Observable<MRColorPicker&, const Vector4&, bool>::Connection colorPickerConnection;
    /// number 范围属性的滑块连接（随 refresh 重建）。
    std::vector<Observable<MRSlider&, float>::Connection> sliderConnections;
    /// enum 属性下拉的连接（随 refresh 重建）。
    std::vector<Observable<MROptionButton&, int, const std::wstring&>::Connection> optionConnections;
    std::string selectedAssetId;
    std::string selectedAssetType;
    bool m_applyingInspectorValue = false;

    void updateValues(const std::vector<InspectorProperty>& properties);

    /// 常驻搜索框（懒创建，资产视图隐藏）。
    void ensureSearchBox();

    /// 分组标题点击：切换折叠并重建（会话内记忆）。
    void toggleComponentCollapsed(const std::string& component);

    /// 在色板下方弹出取色器（世界坐标定位，面板夹在窗口内）。
    void openColorPicker(const InspectorProperty& property, const Math::Rect& swatchWorldBounds);

    /// 懒建取色器弹出（一次创建，最近使用色跨选中保留）。
    void ensureColorPicker();

    EditorShell& m_shell;
};
} // namespace morrow::editor

#endif  // MORROW_EDITOR_INSPECTOR_PANEL_H
