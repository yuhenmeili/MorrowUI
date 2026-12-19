#include "EditorShell.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <codecvt>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <locale>
#include <tuple>
#include <utility>

#include "morrow/Engine.h"
#include "morrow/base/Interaction.h"
#include "morrow/base/TouchEvent.h"
#include "morrow/base/Transform.h"
#include "morrow/elements/MRButton.h"
#include "morrow/elements/MRLabel.h"
#include "morrow/elements/MRLineEdit.h"
#include "morrow/elements/MRPopupMenu.h"
#include "morrow/elements/MRPopup.h"
#include "morrow/elements/MRColorPicker.h"
#include "morrow/elements/MROptionButton.h"
#include "layout/EditorLayoutController.h"
#include "assets/AssetTypeCatalog.h"
#include "platform/NativeFileDialog.h"
#include "panels/AssetBrowserPanel.h"
#include "panels/AnimationPanel.h"
#include "scene/SceneDocument.h"
#include "scene/SceneInstantiator.h"
#include "panels/BuildPanel.h"
#include "panels/InspectorPanel.h"
#include "panels/OutputPanel.h"
#include "panels/SceneTreePanel.h"
#include "panels/ToolbarPanel.h"
#include "panels/ViewportPanel.h"
#include "ui/CreateAssetDialog.h"
#include "ui/CommandPalette.h"
#include "ui/RenameNodeDialog.h"
#include "morrow/base/Scene2D.h"
#include "InputEventsManager.h"

namespace {
std::shared_ptr<morrow::UIWidget> makePanel(float x, float y, float width, float height, const morrow::Math::Vector4& color = morrow::Math::Vector4(0.12f, 0.14f, 0.17f, 1.0f)) {
    auto panel = morrow::MRButton::create();
    panel->setInteractive(false);
    panel->setBackgroundColor(color);
    panel->setCornerRadius(0.0f);
    panel->setClipChildren(true);
    auto transform = panel->getTransform();
    transform->setPosition(x, y, 0.0f);
    transform->setSize(width, height);
    return panel;
}

bool isDescendantOf(std::shared_ptr<morrow::Widget> widget, const std::shared_ptr<morrow::Widget>& ancestor) {
    while (widget) {
        if (widget == ancestor)
            return true;
        widget = widget->m_parent;
    }
    return false;
}

std::wstring wide(const std::string& text) {
    try {
        std::wstring_convert<std::codecvt_utf8<wchar_t>> converter;
        return converter.from_bytes(text);
    } catch (...) {
        return std::wstring(text.begin(), text.end());
    }
}

std::string narrow(const std::wstring& text) {
    try {
        std::wstring_convert<std::codecvt_utf8<wchar_t>> converter;
        return converter.to_bytes(text);
    } catch (...) {
        return std::string(text.begin(), text.end());
    }
}

std::string lowercaseAscii(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
    return text;
}

/// 页签/状态栏里的场景显示名：未落盘的新场景为 "(unsaved)"，否则为文件名。
std::string sceneDisplayName(const morrow::editor::EditorSession& session) {
    return session.isUntitled() ? std::string("(unsaved)") : session.scenePath().filename().u8string();
}

/// 解析 "VectorN(a, b, ...)" 形态的属性值。
bool parseVectorValue(const std::string& value, const char* type, std::vector<float>& components) {
    const std::string prefix = std::string(type) + "(";
    if (value.rfind(prefix, 0) != 0 || value.empty() || value.back() != ')')
        return false;
    const std::string body = value.substr(prefix.size(), value.size() - prefix.size() - 1);
    size_t start = 0;
    while (start <= body.size()) {
        const auto separator = body.find(',', start);
        try {
            components.push_back(std::stof(body.substr(start, separator == std::string::npos ? std::string::npos : separator - start)));
        } catch (...) {
            return false;
        }
        if (separator == std::string::npos)
            break;
        start = separator + 1;
    }
    return true;
}

std::string vector2Value(float x, float y) {
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "Vector2(%.3f, %.3f)", x, y);
    return buffer;
}

std::string vector4Value(float x, float y, float z, float w) {
    char buffer[96];
    std::snprintf(buffer, sizeof(buffer), "Vector4(%.3f, %.3f, %.3f, %.3f)", x, y, z, w);
    return buffer;
}

/// 视口顶栏首行（场景页签行）内控件的 y；其下两行整体下移 kSceneTabRowHeight。
constexpr float kSceneTabY = 2.0f;
constexpr float kSceneTabRowHeight = 26.0f;

}  // namespace

namespace morrow::editor {

EditorShell::EditorShell(const std::shared_ptr<Scene2D>& root, const std::shared_ptr<Engine>& engine, std::filesystem::path projectPath, std::filesystem::path scenePath,
                         std::filesystem::path assetRoot) :
    m_scene2D(root), m_engine(engine), m_projectPath(std::move(projectPath)), m_scenePath(std::move(scenePath)), m_assetRoot(std::move(assetRoot)),
    m_inspector(std::make_unique<InspectorPanel>(*this)), m_sceneTree(std::make_unique<SceneTreePanel>(*this)), m_viewport(std::make_unique<ViewportPanel>(*this)),
    m_toolbar(std::make_unique<ToolbarPanel>(*this)), m_assetsPanel(std::make_unique<AssetBrowserPanel>(*this)), m_output(std::make_unique<OutputPanel>(*this)),
    m_build(std::make_unique<BuildPanel>(*this)), m_animation(std::make_unique<AnimationPanel>(*this)), m_layout(std::make_unique<EditorLayoutController>(*this)),
    m_dockLayoutPath(m_projectPath.parent_path() / ".morrow" / "editor.layout") {
    // 初始场景路径统一规范化（与 openScene 的 key 同形态），会话据此持有关键路径
    std::error_code normalizeError;
    const auto normalizedScene = std::filesystem::weakly_canonical(m_scenePath, normalizeError);
    if (!normalizeError)
        m_scenePath = normalizedScene;
    m_session = std::make_shared<EditorSession>(m_scenePath);
    m_selectionChangedConnection = m_events.onSelectionChanged.connect([this](const SelectionState& selection) {
        m_selectedNodeId = selection.nodeIds.empty() ? std::string{} : selection.nodeIds.back();
        m_viewport->refreshSelectionOverlay();
        m_inspector->refresh();
    });
}

EditorShell::~EditorShell() {
    if (m_buildFuture.valid())
        m_buildFuture.wait();
    m_inputConnection.disconnect();
    m_rawKeyConnection.disconnect();
}

EditorEvents& EditorShell::events() {
    return m_events;
}

void EditorShell::setStatus(const std::string& text) {
    m_status = text;
    m_outputLines.push_back(text);
    // 环形缓冲：超出上限丢弃最旧行（构建/运行日志量大）
    while (m_outputLines.size() > 500)
        m_outputLines.erase(m_outputLines.begin());
    m_output->lines = m_outputLines;
    m_output->refresh();
}

bool EditorShell::notifySelectionChanged() {
    const auto& selection = m_session->model().selection();
    if (selection.nodeIds == m_lastNotifiedSelection) {
        return false;
    }
    m_lastNotifiedSelection = selection.nodeIds;
    m_events.onSelectionChanged.notify(selection);
    m_sceneTree->refreshSelectionStyles();
    m_animation->refresh();
    return true;
}

void EditorShell::editCopy() {
    std::string error;
    if (!m_session->copySelection(error)) {
        setStatus(error.empty() ? "Select a scene node to copy" : error);
        return;
    }
    const size_t count = m_session->model().selection().nodeIds.size();
    setStatus("Copied " + std::to_string(count) + " node(s)");
}

void EditorShell::editCut() {
    const size_t count = m_session->model().selection().nodeIds.size();
    std::string error;
    if (!m_session->cutSelection(error)) {
        setStatus(error.empty() ? "Select a scene node to cut" : error);
        return;
    }
    m_selectedNodeId.clear();
    notifySelectionChanged();
    m_sceneTree->refresh();
    m_viewport->rebuildRuntime();
    m_inspector->refresh();
    setStatus("Cut " + std::to_string(count) + " node(s) to clipboard");
}

void EditorShell::editPaste() {
    std::vector<std::string> pastedRootIds;
    std::string error;
    if (!m_session->pasteClipboard(pastedRootIds, error)) {
        setStatus(error.empty() ? "Clipboard is empty" : error);
        return;
    }
    notifySelectionChanged();
    m_sceneTree->refresh();
    m_viewport->rebuildRuntime();
    m_inspector->refresh();
    setStatus("Pasted " + std::to_string(pastedRootIds.size()) + " node(s)");
}

void EditorShell::editDuplicate() {
    std::string error;
    if (!m_session->duplicateSelection(error)) {
        setStatus(error.empty() ? "Select a scene node to duplicate" : error);
        return;
    }
    notifySelectionChanged();
    m_sceneTree->refresh();
    m_viewport->rebuildRuntime();
    m_inspector->refresh();
    setStatus("Duplicated selection");
}

void EditorShell::editToggleLock() {
    const auto selected = m_session->model().selection().nodeIds;
    if (selected.empty()) {
        setStatus("Select a scene node to lock/unlock");
        return;
    }
    size_t lockedCount = 0;
    size_t toggled = 0;
    std::string error;
    for (const auto& nodeId : selected) {
        const bool locked = m_session->document().isNodeLocked(nodeId);
        if (m_session->setProperty(nodeId, "locked", locked ? "false" : "true", false, error)) {
            ++toggled;
            if (!locked)
                ++lockedCount;
        } else if (!error.empty()) {
            setStatus(error);
            return;
        }
    }
    m_sceneTree->refresh();
    m_viewport->refreshSelectionOverlay();
    m_inspector->refresh();
    setStatus("Toggled lock on " + std::to_string(toggled) + " node(s)");
}

void EditorShell::editClearGuides() {
    std::string error;
    if (!m_session->clearGuides(error)) {
        setStatus(error);
        return;
    }
    m_viewport->refreshGuides();
    setStatus("Cleared all guides");
}

void EditorShell::activateScene(const std::shared_ptr<EditorSession>& session) {
    if (session == m_session)
        return;
    m_session = session;
    m_scenePath = session->scenePath();
    m_selectedNodeId.clear();
    m_lastNotifiedSelection.clear();
    m_inspector->clearAsset();
    m_inspector->lastSchemaSignature.clear();
    m_sceneTree->refresh();
    m_viewport->rebuildRuntime();
    m_inspector->refresh(true);
    refreshSceneTabs();
}

void EditorShell::openScene(const std::filesystem::path& scenePath) {
    std::error_code normalizeError;
    const auto normalized = std::filesystem::weakly_canonical(scenePath, normalizeError);
    const auto key = normalizeError ? scenePath.lexically_normal() : normalized;
    // 已打开的页签只切换（会话含撤销历史，切回不丢状态）
    for (const auto& open : m_openScenes) {
        if (open->scenePath() == key) {
            activateScene(open);
            return;
        }
    }
    auto session = std::make_shared<EditorSession>(key);
    std::string error;
    if (!session->load(error)) {
        setStatus("Failed to open scene: " + error);
        return;
    }
    m_openScenes.push_back(session);
    // 页签上限 24：淘汰最早的非当前、非脏会话（脏会话含未保存修改，不淘汰）
    for (size_t index = 0; m_openScenes.size() > 24 && index < m_openScenes.size();) {
        if (m_openScenes[index] != session && !m_openScenes[index]->isDirty())
            m_openScenes.erase(m_openScenes.begin() + static_cast<long>(index));
        else
            ++index;
    }
    activateScene(session);
    setStatus("Opened scene " + key.generic_string());
}

void EditorShell::createScene() {
    // Godot 语义：新场景先不落盘——页签显示 "(unsaved)"，Ctrl+S 时经系统"另存为"
    // 对话框选位置与文件名（根节点仍是默认名时随文件名改名，见 saveSceneAs）
    const auto session = EditorSession::createUntitled();
    m_openScenes.push_back(session);
    activateScene(session);
    // 选中新场景的根节点，Inspector 立即可用（与启动时选中根节点一致）
    std::string error;
    for (const auto& node : session->document().nodes()) {
        if (node.parentId.empty() && session->selectNode(node.id, false, error)) {
            notifySelectionChanged();
            break;
        }
    }
    setStatus("Created unsaved scene: press Ctrl+S to choose where to save it");
}

bool EditorShell::saveCurrentScene(bool saveAs) {
    // 未落盘的新场景没有可写的路径：保存一律走"另存为"
    if (saveAs || m_session->isUntitled())
        return saveSceneAs();
    std::string error;
    if (!m_session->save(error)) {
        setStatus(error);
        return false;
    }
    setStatus("Saved scene " + m_scenePath.u8string());
    return true;
}

bool EditorShell::saveSceneAs() {
    const auto& session = m_session;
    // 对话框起始目录：上次保存目录 → 本场景目录 → 任一已落盘场景的目录 → 项目根
    std::filesystem::path directory = m_lastSaveDirectory;
    if (directory.empty() && !session->isUntitled())
        directory = session->scenePath().parent_path();
    if (directory.empty()) {
        for (const auto& open : m_openScenes) {
            if (!open->isUntitled()) {
                directory = open->scenePath().parent_path();
                break;
            }
        }
    }
    if (directory.empty())
        directory = m_project.projectRoot();
    const SceneNodeRecord* root = nullptr;
    for (const auto& node : session->document().nodes()) {
        if (node.parentId.empty()) {
            root = &node;
            break;
        }
    }
    // 预填文件名：已落盘的场景用当前文件名；新场景若已给根节点改过名，用根节点名
    std::string suggestedName = session->isUntitled() ? std::string{} : session->scenePath().filename().u8string();
    if (session->isUntitled() && root && root->name != EditorSession::kDefaultRootName)
        suggestedName = root->name + ".scene";

    void* ownerWindow = m_engine ? m_engine->getWindow()->nativeHandle() : nullptr;
    std::filesystem::path chosen;
    std::string error;
    if (!showNativeSaveFileDialog(ownerWindow, directory, suggestedName, "MorrowUI Scene", "scene", chosen, error)) {
        setStatus(error.empty() ? "Save As cancelled" : error);
        return false;
    }
    // 扩展名规整为 .scene；若因此指向对话框未确认覆盖过的已有文件，补一次覆盖确认
    std::filesystem::path target = chosen;
    if (lowercaseAscii(target.extension().string()) != ".scene") {
        target.replace_extension(".scene");
        if (std::filesystem::exists(target) &&
            !showNativeConfirmDialog(ownerWindow, "Save Scene As...", target.filename().u8string() + " already exists.\nReplace it?")) {
            setStatus("Save As cancelled");
            return false;
        }
    }
    std::error_code normalizeError;
    const auto normalized = std::filesystem::weakly_canonical(target, normalizeError);
    const auto key = normalizeError ? target.lexically_normal() : normalized;

    // 目标已被别的页签打开：那边有未保存修改则拒绝；干净则其磁盘内容即将被本次
    // 保存覆盖，保存后丢弃该会话（需要时从磁盘重开）
    std::shared_ptr<EditorSession> stale;
    for (const auto& open : m_openScenes) {
        if (open == session || open->scenePath() != key)
            continue;
        if (open->isDirty()) {
            setStatus("Cannot save: " + key.filename().u8string() + " is open in another tab with unsaved changes");
            return false;
        }
        stale = open;
    }
    // Godot 语义：首次保存时根节点若仍是默认名，则改为文件名（用户改过名则保留）
    std::string renameNote;
    if (session->isUntitled() && root && root->name == EditorSession::kDefaultRootName && !session->renameNode(root->id, key.stem().u8string(), error))
        renameNote = " (root node not renamed: " + error + ")";
    if (!session->saveAs(key, error)) {
        setStatus("Failed to save scene: " + error);
        return false;
    }
    if (stale)
        m_openScenes.erase(std::find(m_openScenes.begin(), m_openScenes.end(), stale));
    m_lastSaveDirectory = key.parent_path();
    m_scenePath = key;
    // 新文件进 FileSystem 面板；页签改名、根节点可能已改名
    m_assetsPanel->refresh();
    refreshSceneTabs();
    m_sceneTree->refresh();
    setStatus("Saved scene " + key.u8string() + renameNote);
    return true;
}

void EditorShell::closeScene(const std::shared_ptr<EditorSession>& session) {
    if (!session)
        return;
    const auto entry = std::find(m_openScenes.begin(), m_openScenes.end(), session);
    if (entry == m_openScenes.end())
        return;
    if (m_openScenes.size() <= 1) {
        setStatus("At least one scene must stay open");
        return;
    }
    const auto tab = std::find_if(m_sceneTabs.begin(), m_sceneTabs.end(), [&session](const SceneTab& item) { return item.session == session; });
    // 脏场景首次点关闭只提示（再点一次才丢弃），避免误关丢修改
    if (session->isDirty() && (tab == m_sceneTabs.end() || !tab->discardArmed)) {
        if (tab != m_sceneTabs.end())
            tab->discardArmed = true;
        setStatus("Unsaved changes in " + sceneDisplayName(*session) + ": click its x again to discard them, or Ctrl+S to save");
        return;
    }
    const size_t index = static_cast<size_t>(entry - m_openScenes.begin());
    const bool wasCurrent = session == m_session;
    const std::string name = sceneDisplayName(*session);
    m_openScenes.erase(entry);
    if (wasCurrent) {
        // 关闭的是当前页：切到相邻页签（优先右侧，否则左侧）
        activateScene(m_openScenes[std::min(index, m_openScenes.size() - 1)]);
    } else {
        refreshSceneTabs();
    }
    setStatus("Closed scene " + name);
}

void EditorShell::refreshSceneTabs() {
    if (!m_viewport->panel)
        return;
    for (auto& item : m_sceneTabs) {
        if (item.tab)
            m_viewport->panel->removeChild(item.tab);
        if (item.close)
            m_viewport->panel->removeChild(item.close);
    }
    m_sceneTabs.clear();
    const float panelWidth = m_viewport->panel->getTransform()->getSize().x;
    m_sceneTabsWidth = panelWidth;
    float x = 8.0f;
    for (const auto& session : m_openScenes) {
        SceneTab item;
        item.session = session;
        item.dirty = session->isDirty();
        const bool active = session == m_session;
        const std::wstring name = wide(sceneDisplayName(*session));
        const float tabWidth = std::clamp(7.2f * static_cast<float>(name.size()) + (item.dirty ? 44.0f : 28.0f), 96.0f, 220.0f);
        const bool fits = x + tabWidth + 24.0f <= panelWidth - 8.0f;
        const Vector4 background = active ? Vector4(0.16f, 0.31f, 0.63f, 1.0f) : Vector4(0.13f, 0.15f, 0.19f, 1.0f);

        item.tab = MRButton::create();
        item.tab->setText(item.dirty ? name + L" *" : name, "default");
        item.tab->setTextFontSize(13.0f);
        item.tab->setTextColor(Vector4(0.92f, 0.94f, 0.97f, 1.0f));
        item.tab->setBackgroundColor(background);
        item.tab->setHoverColor(active ? Vector4(0.30f, 0.55f, 0.95f, 1.0f) : Vector4(0.19f, 0.23f, 0.30f, 1.0f));
        item.tab->setPressedColor(Vector4(0.10f, 0.22f, 0.48f, 1.0f));
        item.tab->setCornerRadius(3.0f);
        item.tab->getTransform()->setPosition(x, kSceneTabY, 0.0f);
        item.tab->getTransform()->setSize(tabWidth, 22.0f);
        item.tab->setVisible(fits);
        item.tabClick = item.tab->events().onClicked.connect([this, weak = std::weak_ptr<EditorSession>(session)](BaseButton&) {
            if (const auto target = weak.lock())
                activateScene(target);
        });
        m_viewport->panel->addChild(item.tab);

        // 关闭钮：脏场景显示实心圆点（Godot 语义），保存后变回 x
        item.close = MRButton::create();
        item.close->setText(item.dirty ? L"\u25cf" : L"\u00d7", "default");
        item.close->setTextFontSize(item.dirty ? 10.0f : 14.0f);
        item.close->setTextColor(Vector4(0.92f, 0.94f, 0.97f, 1.0f));
        item.close->setBackgroundColor(background);
        item.close->setHoverColor(Vector4(0.60f, 0.22f, 0.22f, 1.0f));
        item.close->setPressedColor(Vector4(0.45f, 0.14f, 0.14f, 1.0f));
        item.close->setCornerRadius(3.0f);
        item.close->getTransform()->setPosition(x + tabWidth + 2.0f, kSceneTabY, 0.0f);
        item.close->getTransform()->setSize(22.0f, 22.0f);
        item.close->setVisible(fits);
        item.closeClick = item.close->events().onClicked.connect([this, weak = std::weak_ptr<EditorSession>(session)](BaseButton&) {
            if (const auto target = weak.lock())
                closeScene(target);
        });
        m_viewport->panel->addChild(item.close);

        x += tabWidth + 28.0f;
        m_sceneTabs.push_back(std::move(item));
    }
    if (m_sceneTabAddButton) {
        m_sceneTabAddButton->getTransform()->setPosition(x, kSceneTabY, 0.0f);
        m_sceneTabAddButton->setVisible(x + 26.0f <= panelWidth - 8.0f);
    }
}

void EditorShell::syncSceneTabs() {
    if (!m_viewport->panel)
        return;
    // 视口宽度变了（窗口缩放/拖动停靠分隔条）：重算页签是否排得下
    const float panelWidth = m_viewport->panel->getTransform()->getSize().x;
    if (panelWidth != m_sceneTabsWidth) {
        refreshSceneTabs();
        return;
    }
    for (const auto& item : m_sceneTabs) {
        if (item.session && item.session->isDirty() != item.dirty) {
            refreshSceneTabs();
            return;
        }
    }
}

void EditorShell::showSceneMenu(const std::shared_ptr<UIWidget>& anchor) {
    if (!m_shellRoot)
        return;
    if (!m_sceneMenu) {
        m_sceneMenu = MRPopupMenu::create();
        m_sceneMenu->setMenuWidth(320.0f);
        m_sceneMenu->setItemHeight(26.0f);
        m_sceneMenu->attachTo(m_shellRoot);
        m_sceneMenuConnection = m_sceneMenu->events().onItemSelected.connect([this](MRPopupMenu&, int id, const std::wstring&) {
            if (id < 0 || id >= static_cast<int>(m_sceneMenuPaths.size()))
                return;
            openScene(m_sceneMenuPaths[static_cast<size_t>(id)]);
        });
    }
    m_sceneMenu->clear();
    m_sceneMenuPaths.clear();
    // 现扫一遍文件系统，列出新加入的 .scene
    std::string error;
    m_fileSystem.refresh(error);
    std::vector<const ProjectFileEntry*> scenes;
    for (const auto& entry : m_fileSystem.entries())
        if (!entry.directory && entry.relativePath.extension() == ".scene")
            scenes.push_back(&entry);
    std::sort(scenes.begin(), scenes.end(), [](const ProjectFileEntry* a, const ProjectFileEntry* b) { return a->relativePath.generic_string() < b->relativePath.generic_string(); });
    // 菜单不滚动：最多列 28 个（26px 行高可在窗口高度内排下），其余提示走 FileSystem
    constexpr size_t kMaxListed = 28;
    for (size_t index = 0; index < std::min(scenes.size(), kMaxListed); ++index) {
        m_sceneMenu->addItem(wide(scenes[index]->relativePath.generic_string()), static_cast<int>(m_sceneMenuPaths.size()));
        m_sceneMenuPaths.push_back(m_fileSystem.projectRoot() / scenes[index]->relativePath);
    }
    if (scenes.empty())
        m_sceneMenu->addItem(L"(no .scene files in project)", 0, false);
    else if (scenes.size() > kMaxListed)
        m_sceneMenu->addItem(L"... and " + std::to_wstring(scenes.size() - kMaxListed) + L" more (open from FileSystem)", 0, false);
    if (anchor)
        m_sceneMenu->popupBelow(anchor->getWorldSpaceAABB());
}

void EditorShell::printShortcuts() {
    static const char* lines[] = {
        "=== MorrowEditor Shortcuts ===",
        "Ctrl+S / Ctrl+Shift+S            Save scene / Save scene as...",
        "Ctrl+Z / Ctrl+Y / Ctrl+Shift+Z   Undo / Redo",
        "Ctrl+C / Ctrl+X / Ctrl+V         Copy / Cut / Paste nodes",
        "Ctrl+D      Duplicate selection",
        "Ctrl+P      Command palette",
        "Delete      Delete selected node/file",
        "Arrows      Nudge selection (Shift = x10, step = snap step)",
        "F           Focus selection in viewport",
        "F3          Toggle engine debug overlay",
        "Esc         Close palette/menu/dialog, cancel edit",
        "Enter       Commit inline edit (rename/filter/palette)",
        "Wheel / Middle-drag   Viewport zoom / pan",
        "Left-drag on empty    Rubber-band multi-select (Ctrl = add)",
        "Drag from ruler       Create guide (drag back to ruler = delete)",
        "===============================",
    };
    for (const char* line : lines)
        setStatus(line);
}

void EditorShell::refreshSnapButtons() {
    if (m_viewport->snapButton)
        m_viewport->snapButton->setText(m_viewport->snapEnabled ? L"Snap: On" : L"Snap: Off", "default");
    if (m_viewport->stepButton)
        m_viewport->stepButton->setText(L"Step: " + std::to_wstring(static_cast<int>(m_viewport->snapStep)), "default");
}

void EditorShell::syncAnimation() {
    m_animationService.reload(m_session->document());
    if (m_animation)
        m_animation->refresh();
}

void EditorShell::applyAnimationSample(const std::string& nodeId, const std::string& property, const std::string& value) {
    const auto* node = m_session->document().findNode(nodeId);
    const auto instance = m_viewport->runtimeNodes.find(nodeId);
    if (!node || instance == m_viewport->runtimeNodes.end())
        return;
    std::string error;
    SceneInstantiator::applyRuntimeProperty(node->type, instance->second, property, value, &m_assets, error);
}

void EditorShell::editAlign(AlignMode mode) {
    struct AlignItem {
        std::string id;
        float wx = 0.0f;
        float wy = 0.0f;
        float ww = 0.0f;
        float wh = 0.0f;
        float lx = 0.0f;
        float ly = 0.0f;
        float lz = 0.0f;
        float dx = 0.0f;
        float dy = 0.0f;
    };
    const auto selection = m_session->model().selection().nodeIds;
    const bool distribute = mode == AlignMode::DistributeH || mode == AlignMode::DistributeV;
    if (selection.size() < (distribute ? 3u : 2u)) {
        setStatus(distribute ? "Select at least 3 nodes to distribute" : "Select at least 2 nodes to align");
        return;
    }
    std::vector<AlignItem> items;
    for (const auto& nodeId : selection) {
        AlignItem item;
        item.id = nodeId;
        const auto* node = m_session->document().findNode(nodeId);
        if (!node)
            continue;
        // 文档局部 position（写入空间）
        const auto position = node->properties.find("position");
        std::vector<float> values;
        if (position != node->properties.end() && m_session->document().findNode(nodeId)) {
            // parseVector 不可用，这里手工解析 Vector3
            const std::string& value = position->second;
            if (value.rfind("Vector3(", 0) == 0 && !value.empty() && value.back() == ')') {
                const std::string body = value.substr(8, value.size() - 9);
                size_t start = 0;
                while (start <= body.size()) {
                    const auto separator = body.find(',', start);
                    try {
                        values.push_back(std::stof(body.substr(start, separator == std::string::npos ? std::string::npos : separator - start)));
                    } catch (...) {
                        break;
                    }
                    if (separator == std::string::npos)
                        break;
                    start = separator + 1;
                }
            }
        }
        if (values.size() != 3)
            continue;
        item.lx = values[0];
        item.ly = values[1];
        item.lz = values[2];
        // 视口世界矩形（对齐计算空间）
        if (!m_viewport->runtimeNodeRect(nodeId, item.wx, item.wy, item.ww, item.wh))
            continue;
        items.push_back(item);
    }
    if (items.size() < (distribute ? 3u : 2u)) {
        setStatus("Not enough nodes with valid transforms");
        return;
    }

    if (!distribute) {
        // 对齐：以选中并集为基准
        float minX = items.front().wx, maxX = items.front().wx + items.front().ww;
        float minY = items.front().wy, maxY = items.front().wy + items.front().wh;
        for (const auto& item : items) {
            minX = std::min(minX, item.wx);
            maxX = std::max(maxX, item.wx + item.ww);
            minY = std::min(minY, item.wy);
            maxY = std::max(maxY, item.wy + item.wh);
        }
        for (auto& item : items) {
            switch (mode) {
                case AlignMode::Left:
                    item.dx = minX - item.wx;
                    break;
                case AlignMode::CenterH:
                    item.dx = (minX + maxX) * 0.5f - (item.wx + item.ww * 0.5f);
                    break;
                case AlignMode::Right:
                    item.dx = maxX - (item.wx + item.ww);
                    break;
                case AlignMode::Top:
                    item.dy = minY - item.wy;
                    break;
                case AlignMode::MiddleV:
                    item.dy = (minY + maxY) * 0.5f - (item.wy + item.wh * 0.5f);
                    break;
                case AlignMode::Bottom:
                    item.dy = maxY - (item.wy + item.wh);
                    break;
                default:
                    break;
            }
        }
    } else {
        // 分布：按主轴排序后等距排列
        const bool horizontal = mode == AlignMode::DistributeH;
        std::sort(items.begin(), items.end(), [horizontal](const AlignItem& left, const AlignItem& right) {
            return horizontal ? left.wx < right.wx : left.wy < right.wy;
        });
        float first = horizontal ? items.front().wx : items.front().wy;
        float last = 0.0f;
        float totalSize = 0.0f;
        for (const auto& item : items) {
            last = std::max(last, horizontal ? item.wx + item.ww : item.wy + item.wh);
            totalSize += horizontal ? item.ww : item.wh;
        }
        const float gap = (last - first - totalSize) / static_cast<float>(items.size() - 1);
        float cursor = first;
        for (auto& item : items) {
            if (horizontal)
                item.dx = cursor - item.wx;
            else
                item.dy = cursor - item.wy;
            cursor += (horizontal ? item.ww : item.wh) + gap;
        }
    }

    std::vector<std::pair<std::string, std::string>> positions;
    for (const auto& item : items) {
        char buffer[96];
        std::snprintf(buffer, sizeof(buffer), "Vector3(%.3f, %.3f, %.3f)", item.lx + item.dx, item.ly + item.dy, item.lz);
        positions.emplace_back(item.id, buffer);
    }
    std::string error;
    if (!m_session->setNodePositions(positions, error)) {
        setStatus(error.empty() ? "Alignment failed" : error);
        return;
    }
    m_viewport->syncSelectedRuntimeNodes("position");
    m_viewport->refreshSelectionOverlay();
    m_inspector->refresh();
    static const char* names[] = {"left", "center", "right", "top", "middle", "bottom", "distributed horizontally", "distributed vertically"};
    setStatus(std::string("Aligned ") + names[static_cast<int>(mode)] + " (" + std::to_string(items.size()) + " nodes)");
}

void EditorShell::applyAnchorPreset(int presetIndex) {
    struct Preset {
        const char* name;
        float minX;
        float minY;
        float maxX;
        float maxY;
    };
    static const Preset presets[] = {
        {"Top Left", 0.0f, 0.0f, 0.0f, 0.0f},     {"Top Center", 0.5f, 0.0f, 0.5f, 0.0f},  {"Top Right", 1.0f, 0.0f, 1.0f, 0.0f},
        {"Middle Left", 0.0f, 0.5f, 0.0f, 0.5f},   {"Center", 0.5f, 0.5f, 0.5f, 0.5f},      {"Middle Right", 1.0f, 0.5f, 1.0f, 0.5f},
        {"Bottom Left", 0.0f, 1.0f, 0.0f, 1.0f},   {"Bottom Center", 0.5f, 1.0f, 0.5f, 1.0f}, {"Bottom Right", 1.0f, 1.0f, 1.0f, 1.0f},
        {"Full Rect", 0.0f, 0.0f, 1.0f, 1.0f},     {"Stretch Horizontal", 0.0f, 0.5f, 1.0f, 0.5f}, {"Stretch Vertical", 0.5f, 0.0f, 0.5f, 1.0f},
    };
    if (presetIndex < 0 || presetIndex >= static_cast<int>(sizeof(presets) / sizeof(presets[0])))
        return;
    const Preset& preset = presets[presetIndex];
    const auto selection = m_session->model().selection().nodeIds;
    if (selection.empty()) {
        setStatus("Select a node to apply an anchor preset");
        return;
    }

    const Vector3 rootSize = m_viewport->previewRoot ? m_viewport->previewRoot->getTransform()->getSize() : Vector3(1280.0f, 720.0f, 0.0f);
    std::vector<std::tuple<std::string, std::string, std::string>> assignments;
    size_t appliedCount = 0;
    for (const auto& nodeId : selection) {
        const auto* node = m_session->document().findNode(nodeId);
        if (!node)
            continue;
        // 当前局部矩形（文档空间，缺省值兜底）
        float x = 0.0f;
        float y = 0.0f;
        float width = 100.0f;
        float height = 40.0f;
        std::vector<float> position;
        std::vector<float> size;
        const auto positionEntry = node->properties.find("position");
        if (positionEntry != node->properties.end())
            parseVectorValue(positionEntry->second, "Vector3", position);
        const auto sizeEntry = node->properties.find("size");
        if (sizeEntry != node->properties.end())
            parseVectorValue(sizeEntry->second, "Vector2", size);
        if (position.size() == 3) {
            x = position[0];
            y = position[1];
        }
        if (size.size() == 2) {
            width = size[0];
            height = size[1];
        }
        // 父尺寸：文档父节点 size；根节点退回视口画布
        float parentWidth = rootSize.x;
        float parentHeight = rootSize.y;
        if (!node->parentId.empty()) {
            const auto* parent = m_session->document().findNode(node->parentId);
            std::vector<float> parentSize;
            if (parent) {
                const auto parentSizeEntry = parent->properties.find("size");
                if (parentSizeEntry != parent->properties.end())
                    parseVectorValue(parentSizeEntry->second, "Vector2", parentSize);
                if (parentSize.size() == 2) {
                    parentWidth = parentSize[0];
                    parentHeight = parentSize[1];
                }
            }
        }
        // 保持视觉矩形不变换算边距
        const float left = x - preset.minX * parentWidth;
        const float top = y - preset.minY * parentHeight;
        const float right = preset.maxX * parentWidth - (x + width);
        const float bottom = preset.maxY * parentHeight - (y + height);
        assignments.emplace_back(nodeId, "anchor_min", vector2Value(preset.minX, preset.minY));
        assignments.emplace_back(nodeId, "anchor_max", vector2Value(preset.maxX, preset.maxY));
        assignments.emplace_back(nodeId, "anchor_offset", vector4Value(left, top, right, bottom));
        ++appliedCount;
    }
    if (assignments.empty()) {
        setStatus("Selected nodes no longer exist");
        return;
    }
    std::string error;
    if (!m_session->setNodeProperties(assignments, error)) {
        setStatus(error.empty() ? "Anchor preset failed" : error);
        return;
    }
    // 锚点三键组合应用（任一锚点键都会触发 applyAnchors）
    m_viewport->syncSelectedRuntimeNodes("anchor_min");
    m_viewport->refreshSelectionOverlay();
    m_inspector->refresh();
    setStatus(std::string("Anchor preset '") + preset.name + "' applied to " + std::to_string(appliedCount) + " node(s)");
}

void EditorShell::addLabel(const std::shared_ptr<UIWidget>& parent, const std::string& text, float x, float y, float width, float height) {
    auto label = std::make_shared<MRLabel>();
    label->setText(wide(text), "default");
    label->setFontSize(16.0f);
    label->setFontColor(1.0f, 1.0f, 1.0f, 1.0f);
    auto transform = label->getComponent<Transform>();
    transform->setPosition(x, y, 0.0f);
    transform->setSize(width, height);
    parent->addChild(label);
}

std::shared_ptr<MRButton> EditorShell::addButton(const std::shared_ptr<UIWidget>& parent, const std::wstring& text, float x, float y, float width, float height,
                                                 std::function<void()> callback) {
    auto button = MRButton::create();
    button->setText(text, "default");
    button->setTextFontSize(16.0f);
    button->setAutoWrap(false);
    button->setBackgroundColor(morrow::Math::Vector4(0.16f, 0.31f, 0.63f, 1.0f));
    button->setHoverColor(morrow::Math::Vector4(0.30f, 0.55f, 0.95f, 1.0f));
    button->setPressedColor(morrow::Math::Vector4(0.10f, 0.22f, 0.48f, 1.0f));
    m_buttonConnections.erase(
        std::remove_if(m_buttonConnections.begin(), m_buttonConnections.end(), [](const Observable<BaseButton&>::Connection& connection) { return !connection.connected(); }),
        m_buttonConnections.end());
    m_buttonConnections.emplace_back(button->events().onClicked.connect([callback = std::move(callback)](BaseButton&) {
        if (callback) {
            callback();
        }
    }));
    auto transform = button->getComponent<Transform>();
    transform->setPosition(x, y, 0.0f);
    transform->setSize(width, height);
    parent->addChild(button);
    return button;
}

void EditorShell::buildLayout() {
    m_shellRoot = std::make_shared<UIWidget>(false);
    m_shellRoot->setWidgetName("EditorShell");
    m_shellRoot->getTransform()->setPosition(0.0f, 0.0f, 100.0f);
    float windowWidth = 1280.0f;
    float windowHeight = 720.0f;
    if (m_engine) {
        const Vector2 framebuffer = m_engine ? m_engine->getWindow()->framebufferSize() : Vector2{0.0f, 0.0f};
        if (framebuffer.x > 0 && framebuffer.y > 0) {
            windowWidth = framebuffer.x;
            windowHeight = framebuffer.y;
        }
    }
    m_shellRoot->getTransform()->setSize(windowWidth, windowHeight);

    const DockLayout defaultLayout = DockLayout::defaultLayout(windowWidth, windowHeight);
    m_dockLayout = defaultLayout;
    std::string layoutError;
    if (std::filesystem::exists(m_dockLayoutPath)) {
        DockLayout loadedLayout;
        if (loadedLayout.load(m_dockLayoutPath, layoutError)) {
            for (const auto& defaultSplit : defaultLayout.splits()) {
                if (!loadedLayout.findSplit(defaultSplit.id))
                    loadedLayout.splits().push_back(defaultSplit);
            }
            for (const auto& defaultTabs : defaultLayout.tabs()) {
                if (!loadedLayout.findTabs(defaultTabs.id))
                    loadedLayout.tabs().push_back(defaultTabs);
            }
            m_dockLayout = std::move(loadedLayout);
        }
    }
    // FileSystem belongs to the bottom tool area by default. Migrate older
    // layouts that still placed it in the left dock without changing the
    // user's other tab ordering.
    bool migratedFileSystemDock = false;
    if (auto* leftTabs = m_dockLayout.findTabs("left_dock")) {
        migratedFileSystemDock = std::find(leftTabs->panels.begin(), leftTabs->panels.end(), "filesystem") != leftTabs->panels.end();
        leftTabs->panels.erase(std::remove(leftTabs->panels.begin(), leftTabs->panels.end(), "filesystem"), leftTabs->panels.end());
    }
    if (auto* bottomTabs = m_dockLayout.findTabs("bottom_dock")) {
        if (std::find(bottomTabs->panels.begin(), bottomTabs->panels.end(), "filesystem") == bottomTabs->panels.end())
            bottomTabs->panels.push_back("filesystem");
        // 旧布局迁移：动画页签后来加入，补齐而不打断用户其余顺序
        if (std::find(bottomTabs->panels.begin(), bottomTabs->panels.end(), "animation") == bottomTabs->panels.end())
            bottomTabs->panels.push_back("animation");
        if (migratedFileSystemDock)
            bottomTabs->active = "output";
    }

    m_toolbar->panel = makePanel(0.0f, 0.0f, windowWidth, 40.0f);
    m_sceneTree->panel = makePanel(0.0f, 0.0f, 240.0f, 570.0f, morrow::Math::Vector4(0.13f, 0.15f, 0.19f, 1.0f));
    m_viewport->panel = makePanel(0.0f, 0.0f, 740.0f, 570.0f, morrow::Math::Vector4(0.10f, 0.12f, 0.15f, 1.0f));
    m_inspector->panel = makePanel(0.0f, 0.0f, 300.0f, 570.0f, morrow::Math::Vector4(0.13f, 0.15f, 0.19f, 1.0f));
    m_output->panel = makePanel(0.0f, 0.0f, 1280.0f, 140.0f, morrow::Math::Vector4(0.11f, 0.13f, 0.16f, 1.0f));
    m_build->panel = makePanel(0.0f, 0.0f, 1280.0f, 140.0f, morrow::Math::Vector4(0.11f, 0.13f, 0.16f, 1.0f));
    m_animation->panel = makePanel(0.0f, 0.0f, 1280.0f, 140.0f, morrow::Math::Vector4(0.11f, 0.13f, 0.16f, 1.0f));
    m_assetsPanel->view = FileSystemPanel::create(
        m_fileSystem,
        [this](const std::string& status) { setStatus(status); },
        [this]() { m_assetsPanel->importAssets(); },
        [this](const ProjectFileEntry& entry) { m_inspector->inspectAsset(entry); });
    // 双击 .scene：作为页签打开（已打开则切换过去）
    m_assetsPanel->view->setActivateCallback([this](const ProjectFileEntry& entry) { openScene(m_fileSystem.projectRoot() / entry.relativePath); });
    m_viewport->previewRoot = makePanel(0.0f, 68.0f, 740.0f, 502.0f);
    m_viewport->previewRoot->setWidgetName("PreviewRoot");

    m_workspaceSplit = MRSplitContainer::create();
    m_workspaceSplit->setOrientation(SplitOrientation::Vertical);
    m_workspaceSplit->setFirstMinSize(260.0f);
    m_workspaceSplit->setSecondMinSize(120.0f);
    m_workspaceSplit->setHandleWidth(5.0f);
    m_workspaceSplit->getTransform()->setPosition(0.0f, 40.0f, 0.0f);
    m_workspaceSplit->getTransform()->setSize(windowWidth, std::max(1.0f, windowHeight - 40.0f));

    m_mainSplit = MRSplitContainer::create();
    m_mainSplit->setOrientation(SplitOrientation::Horizontal);
    m_mainSplit->setFirstMinSize(220.0f);
    m_mainSplit->setSecondMinSize(520.0f);
    m_mainSplit->setHandleWidth(5.0f);

    m_leftTabs = MRTabContainer::create();
    m_leftTabs->addTab("scene_tree", L"Scene", m_sceneTree->panel);

    m_centerTabs = MRTabContainer::create();
    m_centerTabs->addTab("viewport", L"Viewport", m_viewport->panel);

    m_bottomTabs = MRTabContainer::create();
    m_bottomTabs->addTab("output", L"Output", m_output->panel);
    m_bottomTabs->addTab("build", L"Build", m_build->panel);
    m_bottomTabs->addTab("animation", L"Animation", m_animation->panel);
    m_bottomTabs->addTab("filesystem", L"FileSystem", m_assetsPanel->view);
    m_dockDropOverlay = DockDropOverlay::create();
    m_sceneTree->createDialog = CreateNodeDialog::create(m_nodeTypeCatalog);
    m_sceneTree->createConnection = m_sceneTree->createDialog->events().onConfirmed.connect(
        [this](CreateNodeDialog&, const NodeTypeDescriptor& descriptor, const std::string& parentId) { m_sceneTree->createChild(descriptor, parentId); });
    m_sceneTree->contextMenu = MRPopupMenu::create();
    m_sceneTree->contextMenu->setMenuWidth(220.0f);
    m_sceneTree->contextMenu->addItem(L"Add Child Node...", 1);
    m_sceneTree->contextMenu->addItem(L"Rename...", 2);
    m_sceneTree->contextMenu->addItem(L"Delete", 3);
    m_sceneTree->contextMenu->addItem(L"Cut", 10);
    m_sceneTree->contextMenu->addItem(L"Copy", 11);
    m_sceneTree->contextMenu->addItem(L"Paste", 12);
    m_sceneTree->contextMenu->addItem(L"Duplicate", 13);
    m_sceneTree->contextMenu->addItem(L"Toggle Lock", 14);
    m_sceneTree->contextMenu->addItem(L"Clear Guides", 15);
    m_sceneTree->contextMenuConnection = m_sceneTree->contextMenu->events().onItemSelected.connect([this](MRPopupMenu&, int id, const std::wstring&) {
        if (id == 1)
            m_sceneTree->showCreateDialog(m_sceneTree->contextParentId);
        else if (id == 2)
            m_sceneTree->beginRename(m_sceneTree->contextParentId);
        else if (id == 3)
            m_sceneTree->deleteSelected();
        else if (id == 10)
            editCut();
        else if (id == 11)
            editCopy();
        else if (id == 12)
            editPaste();
        else if (id == 13)
            editDuplicate();
        else if (id == 14)
            editToggleLock();
        else if (id == 15)
            editClearGuides();
    });
    m_assetsPanel->createAssetDialog = CreateAssetDialog::create();
    m_assetsPanel->assetCreateConnection = m_assetsPanel->createAssetDialog->events().onConfirmed.connect(
        [this](CreateAssetDialog&, const AssetTypeDescriptor& descriptor, const std::string& name) { m_assetsPanel->createAsset(descriptor, name); });
    m_assetsPanel->contextMenu = MRPopupMenu::create();
    m_assetsPanel->contextMenu->addItem(L"Create New Resource...", 1);
    m_assetsPanel->contextMenu->addItem(L"Create Folder", 2);
    m_assetsPanel->contextMenu->addItem(L"Rename", 3);
    m_assetsPanel->contextMenu->addItem(L"Delete", 4);
    m_assetsPanel->contextMenu->addItem(L"Open Scene", 5);
    m_assetsPanel->contextMenuConnection = m_assetsPanel->contextMenu->events().onItemSelected.connect(
        [this](MRPopupMenu&, int id, const std::wstring&) {
            if (id == 1)
                m_assetsPanel->showCreateDialog();
            else if (id == 2)
                m_assetsPanel->createFolder();
            else if (id == 3)
                m_assetsPanel->renameSelected();
            else if (id == 4)
                m_assetsPanel->deleteSelected();
            else if (id == 5)
                m_assetsPanel->openSceneFromContext();
        });
    m_assetsPanel->nameDialog = RenameNodeDialog::create();
    m_assetsPanel->nameDialogConnection = m_assetsPanel->nameDialog->events().onConfirmed.connect(
        [this](RenameNodeDialog&, const std::string& action, const std::string& name) { m_assetsPanel->applyNameDialog(action, name); });
    m_assetsPanel->view->treeContextConnection = m_assetsPanel->view->treeEvents().onNodeContextMenu.connect(
        [this](MRTree&, int id, const std::wstring&, float x, float y) {
            m_assetsPanel->showContextMenu(m_fileSystem.findById(id), x, y);
        });
    m_assetsPanel->view->setContextMenuCallback([this](const ProjectFileEntry* entry, float x, float y) {
        m_assetsPanel->showContextMenu(entry, x, y);
    });
    m_inspector->assetMenu = MRPopupMenu::create();
    m_inspector->assetMenu->setMenuWidth(320.0f);
    m_inspector->assetMenuConnection = m_inspector->assetMenu->events().onItemSelected.connect([this](MRPopupMenu&, int id, const std::wstring&) {
        const auto iterator = m_inspector->assetMenuIds.find(id);
        if (iterator == m_inspector->assetMenuIds.end())
            return;
        std::string error;
        bool changed = false;
        for (const auto& nodeId : m_inspector->assetEditNodeIds) {
            if (!m_session->setProperty(nodeId, m_inspector->assetEditProperty, iterator->second, false, error)) {
                break;
            }
            changed = true;
        }
        if (changed) {
            m_viewport->syncSelectedRuntimeNodes(m_inspector->assetEditProperty);
            m_viewport->refreshSelectionOverlay();
            m_inspector->refresh();
            setStatus(iterator->second.empty() ? "Cleared texture resource" : "Assigned texture asset " + iterator->second);
        } else if (!error.empty()) {
            setStatus(error);
        }
    });

    m_centerSplit = MRSplitContainer::create();
    m_centerSplit->setOrientation(SplitOrientation::Horizontal);
    m_centerSplit->setFirstMinSize(320.0f);
    m_centerSplit->setSecondMinSize(260.0f);
    m_centerSplit->setHandleWidth(5.0f);

    m_centerSplit->setFirst(m_centerTabs);
    m_centerSplit->setSecond(m_inspector->panel);
    m_mainSplit->setFirst(m_leftTabs);
    m_mainSplit->setSecond(m_centerSplit);
    m_workspaceSplit->setFirst(m_mainSplit);
    m_workspaceSplit->setSecond(m_bottomTabs);
    m_layout->attach(m_dockLayout, m_dockLayoutPath, m_workspaceSplit, m_mainSplit, m_centerSplit, m_leftTabs, m_centerTabs, m_bottomTabs, m_dockDropOverlay);

    m_shellRoot->addChild(m_toolbar->panel);
    m_shellRoot->addChild(m_workspaceSplit);
    m_shellRoot->addChild(m_dockDropOverlay);
    m_shellRoot->addChild(m_sceneTree->createDialog);
    m_shellRoot->addChild(m_assetsPanel->createAssetDialog);
    m_shellRoot->addChild(m_assetsPanel->nameDialog);
    m_sceneTree->createDialog->getTransform()->setSize(m_shellRoot->getTransform()->getSize());
    m_assetsPanel->createAssetDialog->getTransform()->setSize(m_shellRoot->getTransform()->getSize());
    m_assetsPanel->nameDialog->getTransform()->setSize(m_shellRoot->getTransform()->getSize());
    m_viewport->panel->addChild(m_viewport->previewRoot);
    m_scene2D->addChild(m_shellRoot);

    // 命令面板（Ctrl+P）：中央弹出，常驻隐藏
    m_commandPalette = std::make_shared<CommandPalette>(*this);
    m_commandPalette->setDisplayLayer(20);
    m_commandPalette->getTransform()->setPosition((windowWidth - 520.0f) * 0.5f, (windowHeight - 360.0f) * 0.5f - 40.0f, 0.0f);
    m_commandPalette->getTransform()->setSize(520.0f, 360.0f);
    m_shellRoot->addChild(m_commandPalette);

    const auto connectSplit = [this](const std::string& id, const std::shared_ptr<MRSplitContainer>& split) {
        m_splitConnections.emplace_back(split->events().onSplitRatioChanged.connect([this, id](MRSplitContainer&, float ratio) {
            if (auto* state = m_dockLayout.findSplit(id))
                state->ratio = ratio;
            applyDockLayout();
        }));
        m_splitConnections.emplace_back(split->events().onDragFinished.connect([this, id](MRSplitContainer&, float ratio) {
            if (auto* state = m_dockLayout.findSplit(id))
                state->ratio = ratio;
            saveDockLayout();
        }));
    };
    connectSplit("workspace", m_workspaceSplit);
    connectSplit("left", m_mainSplit);
    connectSplit("center", m_centerSplit);

    const auto connectTabs = [this](const std::string& id, const std::shared_ptr<MRTabContainer>& tabs) {
        m_tabConnections.emplace_back(tabs->events().onCurrentTabChanged.connect([this, id](MRTabContainer& container, const std::string& active) {
            if (auto* state = m_dockLayout.findTabs(id))
                state->active = active;
            saveDockLayout();
            if (id == "bottom_dock" && active == "build")
                m_output->refresh();
            (void)container;
        }));
        m_tabOrderConnections.emplace_back(tabs->events().onTabOrderChanged.connect([this, id](MRTabContainer& container) {
            if (auto* state = m_dockLayout.findTabs(id)) {
                state->panels.clear();
                for (const auto& tab : container.tabs())
                    state->panels.push_back(tab.id);
            }
            saveDockLayout();
        }));
    };
    connectTabs("left_dock", m_leftTabs);
    connectTabs("center_dock", m_centerTabs);
    connectTabs("bottom_dock", m_bottomTabs);

    m_toolbar->build();
    addLabel(m_sceneTree->panel, "Scene", 8.0f, 6.0f, 220.0f, 28.0f);
    m_sceneTree->createButton = MRButton::create();
    m_sceneTree->createButton->setText(L"+", "default");
    m_sceneTree->createButton->setTextFontSize(16.0f);
    m_sceneTree->createButton->setBackgroundColor(Vector4(0.16f, 0.31f, 0.55f, 1.0f));
    m_sceneTree->createButton->setHoverColor(Vector4(0.25f, 0.48f, 0.76f, 1.0f));
    m_sceneTree->createButton->getTransform()->setPosition(196.0f, 4.0f, 0.0f);
    m_sceneTree->createButton->getTransform()->setSize(34.0f, 28.0f);
    // "+" = 新建空场景并切换过去（新增节点走节点右键菜单 "Add Child Node..."）
    m_sceneTree->createButtonConnection = m_sceneTree->createButton->events().onClicked.connect([this](BaseButton&) { createScene(); });
    m_sceneTree->panel->addChild(m_sceneTree->createButton);
    // 顶栏首行：场景页签（Godot 式，页签本体由 refreshSceneTabs 重建）+ 末尾"+"弹出场景列表
    m_sceneTabAddButton = MRButton::create();
    m_sceneTabAddButton->setText(L"+", "default");
    m_sceneTabAddButton->setTextFontSize(16.0f);
    m_sceneTabAddButton->setBackgroundColor(Vector4(0.16f, 0.31f, 0.55f, 1.0f));
    m_sceneTabAddButton->setHoverColor(Vector4(0.25f, 0.48f, 0.76f, 1.0f));
    m_sceneTabAddButton->setCornerRadius(3.0f);
    m_sceneTabAddButton->getTransform()->setSize(26.0f, 22.0f);
    m_buttonConnections.emplace_back(m_sceneTabAddButton->events().onClicked.connect([this, weak = std::weak_ptr<MRButton>(m_sceneTabAddButton)](BaseButton&) {
        showSceneMenu(weak.lock());
    }));
    m_viewport->panel->addChild(m_sceneTabAddButton);
    // 顶栏三行排布（适配窄 framebuffer）：行一 = 场景页签，行二 = 标题 + 对齐/分布按钮，
    // 行三 = Anchor/Canvas 下拉 + Snap/Step；其下标尺条，画布从 kViewportTopInset 起。
    addLabel(m_viewport->panel, "2D Viewport", 8.0f, 4.0f + kSceneTabRowHeight, 104.0f, 22.0f);
    {
        struct AlignEntry {
            const wchar_t* label;
            AlignMode mode;
        };
        const AlignEntry entries[] = {
            {L"L", AlignMode::Left},        {L"C", AlignMode::CenterH},  {L"R", AlignMode::Right},      {L"T", AlignMode::Top},
            {L"M", AlignMode::MiddleV},     {L"B", AlignMode::Bottom},   {L"\u2261H", AlignMode::DistributeH}, {L"\u2261V", AlignMode::DistributeV},
        };
        float buttonX = 118.0f;
        for (const auto& entry : entries) {
            auto button = addButton(m_viewport->panel, entry.label, buttonX, 3.0f + kSceneTabRowHeight, 30.0f, 22.0f, [this, mode = entry.mode] { editAlign(mode); });
            button->setTextFontSize(12.0f);
            button->setBackgroundColor(Vector4(0.16f, 0.20f, 0.26f, 1.0f));
            button->setHoverColor(Vector4(0.22f, 0.30f, 0.40f, 1.0f));
            button->setPressedColor(Vector4(0.10f, 0.14f, 0.20f, 1.0f));
            button->setCornerRadius(3.0f);
            button->setVisible(false);
            m_viewport->alignButtons.push_back(button);
            buttonX += 33.0f;
        }
    }
    // 行三：预设下拉 + 吸附开关/步长（迁自工具栏，工具栏按窄窗口压缩）
    {
        const auto makeDropDown = [](const std::shared_ptr<MROptionButton>& button, float x, float y, float w) {
            button->setTextFontSize(12.0f);
            button->setTextColor(Vector4(0.88f, 0.90f, 0.94f, 1.0f));
            button->setBackgroundColor(Vector4(0.16f, 0.20f, 0.26f, 1.0f));
            button->setHoverColor(Vector4(0.22f, 0.30f, 0.40f, 1.0f));
            button->setPressedColor(Vector4(0.10f, 0.14f, 0.20f, 1.0f));
            button->setCornerRadius(3.0f);
            button->getTransform()->setPosition(x, y, 0.0f);
            button->getTransform()->setSize(w, 22.0f);
        };
        // 锚点预设（选中节点后设置 anchor 三键，保持视觉矩形换算 offsets）
        auto presetButton = MROptionButton::create();
        presetButton->setText(L"Anchor Preset", "default");
        makeDropDown(presetButton, 8.0f, 28.0f + kSceneTabRowHeight, 118.0f);
        const wchar_t* presetNames[] = {L"Top Left", L"Top Center", L"Top Right", L"Middle Left", L"Center", L"Middle Right",
                                        L"Bottom Left", L"Bottom Center", L"Bottom Right", L"Full Rect", L"Stretch Horizontal", L"Stretch Vertical"};
        for (int index = 0; index < 12; ++index)
            presetButton->addOption(presetNames[index], index);
        m_anchorPresetConnection = presetButton->selectionEvents().onSelected.connect([this](MROptionButton& source, int id, const std::wstring&) {
            applyAnchorPreset(id);
            source.setText(L"Anchor Preset", "default");
        });
        m_viewport->panel->addChild(presetButton);
        // 画布分辨率预设：固定尺寸预览触发容器/锚点真实重排（含安全区红条）
        auto canvasButton = MROptionButton::create();
        canvasButton->setText(L"Canvas: Fit", "default");
        makeDropDown(canvasButton, 132.0f, 28.0f + kSceneTabRowHeight, 118.0f);
        const wchar_t* canvasNames[] = {L"Fit", L"1920x1080", L"1280x720", L"800x480", L"480x800", L"1920x720"};
        for (int index = 0; index < 6; ++index)
            canvasButton->addOption(canvasNames[index], index);
        m_canvasPresetConnection = canvasButton->selectionEvents().onSelected.connect([this](MROptionButton& source, int id, const std::wstring&) {
            m_viewport->applyCanvasPreset(id);
            source.setText(L"Canvas: " + source.getSelectedText(), "default");
        });
        m_viewport->panel->addChild(canvasButton);
        // 吸附开关 + 步长循环（原工具栏迁入）
        m_viewport->snapButton = addButton(m_viewport->panel, L"Snap: On", 414.0f, 28.0f + kSceneTabRowHeight, 78.0f, 22.0f, [this] {
            m_viewport->snapEnabled = !m_viewport->snapEnabled;
            m_viewport->refreshGuides();
            refreshSnapButtons();
            setStatus(m_viewport->snapEnabled ? "Snapping enabled" : "Snapping disabled");
        });
        m_viewport->stepButton = addButton(m_viewport->panel, L"Step: 10", 498.0f, 28.0f + kSceneTabRowHeight, 84.0f, 22.0f, [this] {
            const float steps[] = {1.0f, 2.0f, 5.0f, 10.0f, 20.0f, 50.0f};
            float& step = m_viewport->snapStep;
            for (size_t index = 0; index < sizeof(steps) / sizeof(steps[0]); ++index) {
                if (steps[index] == step) {
                    step = steps[(index + 1) % (sizeof(steps) / sizeof(steps[0]))];
                    break;
                }
            }
            m_viewport->refreshGuides();
            refreshSnapButtons();
            setStatus("Snap step " + std::to_string(static_cast<int>(step)) + "px");
        });
        refreshSnapButtons();
    }
    addLabel(m_inspector->panel, "Inspector", 8.0f, 6.0f, 260.0f, 28.0f);
    addLabel(m_output->panel, "Output / Assets / Build", 8.0f, 2.0f, 360.0f, 22.0f);
    addLabel(m_build->panel, "Build / Run", 8.0f, 2.0f, 260.0f, 22.0f);
    const auto makeLogEdit = [this](const std::shared_ptr<UIWidget>& panel) {
        auto edit = MRTextEdit::create();
        edit->setReadOnly(true);
        edit->setFontSize(15.0f);
        edit->setAutoWrap(false);
        edit->setTextColor(Vector4(0.92f, 0.94f, 0.97f, 1.0f));
        edit->setBackgroundColor(Vector4(0.08f, 0.10f, 0.13f, 1.0f));
        edit->setFocusedBackgroundColor(Vector4(0.09f, 0.12f, 0.16f, 1.0f));
        if (auto interaction = edit->getComponent<Interaction>())
            interaction->setClickEnabled(false);
        m_copyConnections.emplace_back(edit->events().onCopyRequested.connect([this](MRTextEdit&, const std::wstring& selected) {
            if (!m_engine)
                return;
            m_engine->getWindow()->setClipboardText(narrow(selected));
        }));
        panel->addChild(edit);
        return edit;
    };
    m_output->log = makeLogEdit(m_output->panel);
    m_build->log = makeLogEdit(m_build->panel);
    // Output 面板 Clear 按钮与过滤框（固定在标题右侧，避免随面板宽度错位）
    addButton(m_output->panel, L"Clear", 370.0f, 2.0f, 64.0f, 20.0f, [this] { m_output->clear(); });
    {
        auto filterLabel = std::make_shared<MRLabel>();
        filterLabel->setText(L"Filter:", "default");
        filterLabel->setFontSize(12.0f);
        filterLabel->setFontColor(0.55f, 0.60f, 0.68f, 1.0f);
        filterLabel->setAlign(HorizontalAlignment::RIGHT, VerticalAlignment::CENTER);
        filterLabel->getTransform()->setPosition(440.0f, 2.0f, 0.0f);
        filterLabel->getTransform()->setSize(48.0f, 20.0f);
        m_output->panel->addChild(filterLabel);
        auto filterEdit = MRLineEdit::create();
        filterEdit->setReadOnly(true);
        filterEdit->setFontSize(12.0f);
        filterEdit->setTextColor(Vector4(0.70f, 0.74f, 0.80f, 1.0f));
        filterEdit->setBackgroundColor(Vector4(0.075f, 0.085f, 0.105f, 1.0f));
        filterEdit->setPlaceholder(L"(click, type, Enter)");
        filterEdit->getTransform()->setPosition(492.0f, 2.0f, 0.0f);
        filterEdit->getTransform()->setSize(120.0f, 20.0f);
        if (auto interaction = filterEdit->getComponent<Interaction>()) {
            interaction->addEventListener(TOUCH_EVENT_TYPE_RELEASE, [this](TouchEvent&) { m_inspector->beginLegacyPropertyEdit("__logfilter__", m_output->filter()); });
        }
        m_output->filterEdit = filterEdit;
        m_output->panel->addChild(filterEdit);
    }
    applyDockLayout();
    m_viewport->resizeToPanel();
    m_output->lines = m_outputLines;
    m_output->refresh();
    m_animation->refresh();
}

void EditorShell::applyDockLayout() {
    m_layout->apply();
}
void EditorShell::syncDockTabs() {
    m_layout->syncTabs();
}
std::shared_ptr<MRTabContainer> EditorShell::tabContainerForId(const std::string& id) const {
    return m_layout->tabContainerForId(id);
}
std::string EditorShell::tabGroupForWidget(const std::shared_ptr<Widget>& widget) const {
    return {};
}
DockDropZone EditorShell::dropZoneAt(float x, float y) const {
    return m_layout->dropZoneAt(x, y);
}

void EditorShell::positionAssetDragPreview(float worldX, float worldY) {
    if (!m_assetDragPreview)
        return;
    // 事件坐标为世界系（Y 向上），预览挂在全屏根 m_shellRoot 下，换算为
    // 其局部系（左上原点、Y 向下）后右下偏移 12px 跟随光标
    const Math::Rect rootBounds = m_shellRoot->getWorldSpaceAABB();
    m_assetDragPreview->getTransform()->setPosition(
        worldX - rootBounds.Min.x + 12.0f,
        rootBounds.Max.y - worldY + 12.0f,
        0.0f);
}

bool EditorShell::handleAssetDrag(const TouchEvent& event) {
    if (event.eventType == TOUCH_EVENT_TYPE_TOUCH && event.button == TOUCH_MOUSE_BUTTON_LEFT) {
        const auto* entry = m_assetsPanel->view ? m_assetsPanel->view->entryForWidget(event.target) : nullptr;
        if (!entry || entry->directory || entry->assetId.empty())
            return false;
        const auto* asset = m_assets.findById(entry->assetId);
        if (!asset || !asset->error.empty())
            return false;
        m_pendingAssetId = asset->assetId;
        m_pendingAssetSource = event.target;
        m_assetDragStartX = event.positionX;
        m_assetDragStartY = event.positionY;
        return false;
    }

    if (event.eventType == TOUCH_EVENT_TYPE_MOVE) {
        if (m_dragDrop.isActive() && m_dragDrop.state().payload.type == "editor/asset") {
            m_dragDrop.update(event.positionX, event.positionY);
            if (m_assetDragPreview)
                positionAssetDragPreview(event.positionX, event.positionY);
            const auto* asset = m_assets.findById(m_dragDrop.state().payload.id);
            m_inspector->setAssetDropTarget(asset ? m_inspector->assetPropertyAt(event.positionX, event.positionY, *asset) : std::string{});
            return true;
        }
        if (!m_pendingAssetId.empty()) {
            const float dx = event.positionX - m_assetDragStartX;
            const float dy = event.positionY - m_assetDragStartY;
            if (dx * dx + dy * dy >= 36.0f) {
                DragPayload payload;
                payload.type = "editor/asset";
                payload.id = m_pendingAssetId;
                payload.source = m_pendingAssetSource;
                if (!m_dragDrop.begin(payload, event.positionX, event.positionY))
                    return false;
                const auto* asset = m_assets.findById(m_pendingAssetId);
                if (asset && m_shellRoot) {
                    m_assetDragPreview = MRButton::create();
                    m_assetDragPreview->setText(std::wstring(asset->sourcePath.filename().wstring()), "default");
                    m_assetDragPreview->setTextFontSize(13.0f);
                    m_assetDragPreview->setTextAlign(HorizontalAlignment::LEFT, VerticalAlignment::CENTER);
                    m_assetDragPreview->setTextColor(Vector4(0.94f, 0.96f, 0.99f, 1.0f));
                    m_assetDragPreview->setBackgroundColor(Vector4(0.08f, 0.12f, 0.18f, 0.94f));
                    m_assetDragPreview->setHoverColor(Vector4(0.08f, 0.12f, 0.18f, 0.94f));
                    m_assetDragPreview->setPressedColor(Vector4(0.08f, 0.12f, 0.18f, 0.94f));
                    m_assetDragPreview->setCornerRadius(3.0f);
                    m_assetDragPreview->setDisplayLayer(10);
                    m_assetDragPreview->getTransform()->setSize(240.0f, 28.0f);
                    if (auto interaction = m_assetDragPreview->getComponent<Interaction>())
                        interaction->setInteractionEnabled(false);
                    m_shellRoot->addChild(m_assetDragPreview);
                    positionAssetDragPreview(event.positionX, event.positionY);
                }
                m_inspector->setAssetDropTarget(asset ? m_inspector->assetPropertyAt(event.positionX, event.positionY, *asset) : std::string{});
                if (asset)
                    setStatus("Dragging asset " + asset->sourcePath.generic_string());
                return true;
            }
        }
        return false;
    }

    if (event.eventType == TOUCH_EVENT_TYPE_RELEASE) {
        if (m_dragDrop.isActive() && m_dragDrop.state().payload.type == "editor/asset") {
            const DragState state = m_dragDrop.state();
            const auto* asset = m_assets.findById(state.payload.id);
            const std::string property = asset ? m_inspector->assetPropertyAt(event.positionX, event.positionY, *asset) : std::string{};
            m_dragDrop.drop(event.positionX, event.positionY);
            if (m_assetDragPreview && m_shellRoot) {
                m_shellRoot->removeChild(m_assetDragPreview);
                m_assetDragPreview.reset();
            }
            m_inspector->setAssetDropTarget({});
            m_pendingAssetId.clear();
            m_pendingAssetSource.reset();
            if (!asset) {
                setStatus("Dropped asset is no longer available");
            } else if (property.empty()) {
                setStatus("Asset cannot be assigned to this Inspector field");
            } else {
                m_inspector->applyValue(property, asset->assetId);
            }
            return true;
        }
        m_pendingAssetId.clear();
        m_pendingAssetSource.reset();
        if (m_assetDragPreview && m_shellRoot) {
            m_shellRoot->removeChild(m_assetDragPreview);
            m_assetDragPreview.reset();
        }
        m_inspector->setAssetDropTarget({});
    }
    return false;
}

bool EditorShell::handleDockDrag(const TouchEvent& event) {
    return m_layout->handleDrop(event);
}
void EditorShell::completeDockDrop(float x, float y) {
    (void)x;
    (void)y;
}
void EditorShell::saveDockLayout() {
    m_layout->save();
}
void EditorShell::handleFramebufferResize(const Vector2& size) {
    if (!m_shellRoot || size.x <= 0.0f || size.y <= 0.0f)
        return;
    m_shellRoot->getTransform()->setSize(size.x, size.y);
    m_toolbar->panel->getTransform()->setSize(size.x, 40.0f);
    if (m_assetsPanel->createAssetDialog)
        m_assetsPanel->createAssetDialog->getTransform()->setSize(size.x, size.y);
    if (m_assetsPanel->nameDialog)
        m_assetsPanel->nameDialog->getTransform()->setSize(size.x, size.y);
    m_workspaceSplit->getTransform()->setPosition(0.0f, 40.0f, 0.0f);
    m_workspaceSplit->getTransform()->setSize(size.x, std::max(1.0f, size.y - 40.0f));
    applyDockLayout();
    if (m_sceneTree->createDialog)
        m_sceneTree->createDialog->getTransform()->setSize(size.x, size.y);
    m_viewport->resizeToPanel();
    m_output->refresh();
}

void EditorShell::handleInput(std::vector<TouchEvent>& events) {
    m_build->poll();
    for (const auto& event : events) {
        const bool pointerEvent = event.eventType == TOUCH_EVENT_TYPE_TOUCH || event.eventType == TOUCH_EVENT_TYPE_MOVE || event.eventType == TOUCH_EVENT_TYPE_RELEASE ||
                                  event.eventType == TOUCH_EVENT_TYPE_WHEEL;
        if (m_commandPalette && m_commandPalette->isOpen()) {
            // 命令面板模态：吞掉指针事件（背景点击关闭由 backdrop 自身监听处理），复位视口手势
            m_viewport->dragging = false;
            m_viewport->resizing = false;
            m_viewport->rotating = false;
            m_viewport->panning = false;
            m_viewport->rubberBanding = false;
            m_viewport->resizeHandle = ResizeHandle::None;
            m_viewport->transformChanged = false;
            continue;
        }
        // 模态弹出（新建节点对话框 / 取色器）：吞掉全部指针事件，面板自身的交互走正常派发
        //（取色器面板外的点击由弹出层自行关闭）
        const bool modalOpen = (m_sceneTree->createDialog && m_sceneTree->createDialog->isOpen()) || (m_inspector->colorPicker && m_inspector->colorPicker->isOpen());
        if (pointerEvent && modalOpen) {
            m_viewport->dragging = false;
            m_viewport->resizing = false;
            m_viewport->rotating = false;
            m_viewport->resizeHandle = ResizeHandle::None;
            m_viewport->panning = false;
            m_viewport->transformChanged = false;
            continue;
        }
        if (event.eventType == TOUCH_EVENT_TYPE_TOUCH) {
            if (m_sceneTree->renameEdit && !isDescendantOf(event.target, m_sceneTree->renameEdit)) {
                m_sceneTree->commitRename();
                continue;
            }
            if (m_sceneTree->contextMenu && m_sceneTree->contextMenu->isOpen() && !isDescendantOf(event.target, m_sceneTree->contextMenu)) {
                m_sceneTree->contextMenu->hide();
            }
            if (m_inspector->assetMenu && m_inspector->assetMenu->isOpen() && !isDescendantOf(event.target, m_inspector->assetMenu)) {
                m_inspector->assetMenu->hide();
            }
            if (m_assetsPanel->contextMenu && m_assetsPanel->contextMenu->isOpen() && !isDescendantOf(event.target, m_assetsPanel->contextMenu))
                m_assetsPanel->contextMenu->hide();
            if (m_sceneMenu && m_sceneMenu->isOpen() && !isDescendantOf(event.target, m_sceneMenu))
                m_sceneMenu->hide();
        }
        if (event.eventType == TOUCH_EVENT_TYPE_KEY_DOWN && event.keyCode == TOUCH_KEY_DELETE && !event.target &&
            (!m_sceneTree->createDialog || !m_sceneTree->createDialog->isOpen()) && !m_sceneTree->renameEdit) {
            const bool fileSystemActive = m_bottomTabs && m_bottomTabs->currentTabId() == "filesystem" &&
                                          (!m_assetsPanel->createAssetDialog || !m_assetsPanel->createAssetDialog->isOpen()) &&
                                          (!m_assetsPanel->nameDialog || !m_assetsPanel->nameDialog->isOpen());
            if (fileSystemActive && m_assetsPanel->view) {
                const auto selected = m_assetsPanel->view->selectedEntries();
                if (!selected.empty()) {
                    std::vector<std::filesystem::path> paths;
                    paths.reserve(selected.size());
                    for (const auto* entry : selected)
                        paths.push_back(entry->relativePath);
                    m_assetsPanel->deletePaths(paths);
                    continue;
                }
            }
            m_sceneTree->deleteSelected();
            continue;
        }
        if (handleAssetDrag(event))
            continue;
        if (m_sceneTree->handleDrag(event))
            continue;
        if (handleDockDrag(event))
            continue;
        m_animation->handlePointer(event);
        const bool activeViewportGesture = m_viewport->dragging || m_viewport->resizing || m_viewport->panning;
        const bool insideViewport = m_viewport->panel && m_viewport->panel->getWorldSpaceAABB().Contains(event.positionX, event.positionY);
        if (pointerEvent && (activeViewportGesture || insideViewport)) {
            m_viewport->handlePointer(event);
        }
    }
}

void EditorShell::handleKeyEvent(const TouchEvent& rawEvent) {
    const TouchKeyCode key = rawEvent.keyCode;
    const uint32_t mods = rawEvent.modifiers;
    const bool press = rawEvent.keyRepeatCount == 0;
    if (key == TOUCH_KEY_ESCAPE && press) {
        if (m_commandPalette && m_commandPalette->isOpen()) {
            m_commandPalette->close();
            return;
        }
        if (m_inspector->colorPicker && m_inspector->colorPicker->isOpen()) {
            m_inspector->colorPicker->hide();
            return;
        }
        if (m_assetsPanel->contextMenu && m_assetsPanel->contextMenu->isOpen()) {
            m_assetsPanel->contextMenu->hide();
            return;
        }
        if (m_sceneMenu && m_sceneMenu->isOpen()) {
            m_sceneMenu->hide();
            return;
        }
        if (m_assetsPanel->createAssetDialog && m_assetsPanel->createAssetDialog->isOpen()) {
            m_assetsPanel->createAssetDialog->hideDialog();
            return;
        }
        if (m_assetsPanel->nameDialog && m_assetsPanel->nameDialog->isOpen()) {
            m_assetsPanel->nameDialog->hideDialog();
            return;
        }
    }
    // 命令面板模态：除 Esc/Enter/Backspace（legacy 输入链）外吞掉全部按键
    if (m_commandPalette && m_commandPalette->isOpen() && key != TOUCH_KEY_ENTER && key != TOUCH_KEY_BACKSPACE)
        return;
    if (m_sceneTree->createDialog && m_sceneTree->createDialog->isOpen() && key == TOUCH_KEY_ESCAPE && press) {
        m_sceneTree->createDialog->hideDialog();
        return;
    }
    if (key == TOUCH_KEY_F3 && press) {
        if (m_engine) {
            m_engine->toggleDebugOverlay();
        }
        return;
    }

    if (m_sceneTree->renameEdit) {
        if (key == TOUCH_KEY_ESCAPE) {
            m_sceneTree->cancelRename();
            return;
        }
        if (key == TOUCH_KEY_ENTER) {
            m_sceneTree->commitRename();
            return;
        }
        TouchEvent event = rawEvent;
        m_sceneTree->renameEdit->dispatchTouchEvent(event);
        return;
    }
    if (!m_inspector->legacyEditProperty.empty()) {
        if (key == TOUCH_KEY_ENTER) {
            m_inspector->commitLegacyPropertyEdit();
            return;
        }
        if (key == TOUCH_KEY_ESCAPE) {
            m_inspector->legacyEditProperty.clear();
            m_inspector->legacyEditValue.clear();
            setStatus("Property edit cancelled");
            return;
        }
        if (key == TOUCH_KEY_BACKSPACE && !m_inspector->legacyEditValue.empty()) {
            m_inspector->legacyEditValue.pop_back();
            setStatus("Editing " + m_inspector->legacyEditProperty + ": " + m_inspector->legacyEditValue);
            return;
        }
    }
    // 属性文本编辑期间不触发节点快捷键，避免误操作场景
    if (m_inspector->legacyEditProperty.empty()) {
        // 方向键微调选中节点：默认 1px；工具栏吸附开启或按住 Ctrl 时取吸附步长，Shift ×10
        //（Godot 语义：容器子节点位置由容器管理，微调无效）
        if (key == TOUCH_KEY_LEFT || key == TOUCH_KEY_RIGHT || key == TOUCH_KEY_UP || key == TOUCH_KEY_DOWN) {
            const bool snapActive = m_viewport->snapEnabled || (mods & TOUCH_MODIFIER_CTRL) != 0;
            const float baseStep = (snapActive && m_viewport->snapStep > 0.0f) ? m_viewport->snapStep : 1.0f;
            const float step = (mods & TOUCH_MODIFIER_SHIFT) != 0 ? baseStep * 10.0f : baseStep;
            const auto& selectionIds = m_session->model().selection().nodeIds;
            bool anyManaged = false;
            for (const auto& nodeId : selectionIds) {
                const auto* node = m_session->document().findNode(nodeId);
                if (node && !node->parentId.empty()) {
                    const auto* parent = m_session->document().findNode(node->parentId);
                    if (parent && SceneDocument::isLayoutContainerType(parent->type)) {
                        anyManaged = true;
                        break;
                    }
                }
            }
            if (anyManaged) {
                setStatus("Selection is managed by a layout container (arrow keys disabled)");
                return;
            }
            float dx = 0.0f;
            float dy = 0.0f;
            if (key == TOUCH_KEY_LEFT)
                dx = -step;
            else if (key == TOUCH_KEY_RIGHT)
                dx = step;
            else if (key == TOUCH_KEY_UP)
                dy = -step;
            else
                dy = step;
            std::string error;
            if (m_session->moveSelection(dx, dy, true, error)) {
                m_viewport->syncSelectedRuntimeNodes("position");
                m_viewport->refreshSelectionOverlay();
                setStatus("Nudged selection by " + std::to_string(static_cast<int>(dx)) + ", " + std::to_string(static_cast<int>(dy)));
            } else if (!error.empty()) {
                setStatus(error);
            }
            return;
        }
        if (key == TOUCH_KEY_F && press && mods == TOUCH_MODIFIER_NONE) {
            m_viewport->focusSelection();
            return;
        }
    }
    if ((mods & TOUCH_MODIFIER_CTRL) != 0 && press && m_inspector->legacyEditProperty.empty()) {
        if (key == TOUCH_KEY_P && m_commandPalette) {
            m_commandPalette->open();
            return;
        }
        if (key == TOUCH_KEY_C) {
            editCopy();
            return;
        }
        if (key == TOUCH_KEY_X) {
            editCut();
            return;
        }
        if (key == TOUCH_KEY_V) {
            editPaste();
            return;
        }
        if (key == TOUCH_KEY_D) {
            editDuplicate();
            return;
        }
    }
    // Ctrl+S 保存 / Ctrl+Shift+S 另存为（未落盘的新场景保存一律走"另存为"）
    if (key == TOUCH_KEY_S && (mods & TOUCH_MODIFIER_CTRL) != 0 && press) {
        saveCurrentScene((mods & TOUCH_MODIFIER_SHIFT) != 0);
        return;
    }
    if ((key != TOUCH_KEY_Z && key != TOUCH_KEY_Y) || !(mods & TOUCH_MODIFIER_CTRL) || !press)
        return;
    std::string error;
    // Ctrl+Z 撤销 / Ctrl+Shift+Z、Ctrl+Y 重做
    const bool changed = key == TOUCH_KEY_Z ? ((mods & TOUCH_MODIFIER_SHIFT) ? m_session->redo(error) : m_session->undo(error)) : m_session->redo(error);
    if (changed)
        m_viewport->rebuildRuntime();
    setStatus(error.empty() ? "Shortcut applied" : error);
    m_sceneTree->refresh();
    m_inspector->refresh();
}

void EditorShell::handleChar(unsigned int codepoint) {
    if (m_sceneTree->renameEdit && codepoint >= 32 && codepoint <= 0x10FFFF) {
        TouchEvent event;
        event.eventType = TOUCH_EVENT_TYPE_CHARACTER;
        event.deviceType = TOUCH_DEVICE_TYPE_KEYBOARD;
        event.unicodeCodepoint = codepoint;
        m_sceneTree->renameEdit->dispatchTouchEvent(event);
        return;
    }
    m_inspector->appendLegacyCharacter(codepoint);
}

bool EditorShell::initialize(std::string& error) {
    if (!m_project.load(m_projectPath, error))
        return false;
    if (!m_session->load(error))
        return false;
    if (!m_assets.scan(m_projectPath.parent_path(), m_assetRoot, error)) {
        return false;
    }
    if (!m_fileSystem.scan(m_project.projectRoot(), &m_assets, error)) {
        return false;
    }
    buildLayout();
    if (m_engine) {
        m_framebufferSizeConnection = m_engine->events().onFramebufferSizeChanged.connect([this](const Vector2& size) { handleFramebufferResize(size); });
    }
    // 启动默认选中场景根节点，Inspector 立即有内容可查
    for (const auto& node : m_session->document().nodes()) {
        if (node.parentId.empty()) {
            std::string selectError;
            if (m_session->selectNode(node.id, false, selectError)) {
                m_selectedNodeId = node.id;
                notifySelectionChanged();
            }
            break;
        }
    }
    // 项目默认主题：.morrow 里 theme = <相对路径> 时加载并注入实例化默认值
    const std::string themePath = m_project.value("theme", "");
    m_themeLoaded = false;
    if (!themePath.empty()) {
        std::string themeError;
        if (ThemeAsset::loadFromFile(m_project.projectRoot() / themePath, m_theme, themeError)) {
            m_themeLoaded = true;
            setStatus("Theme loaded: " + themePath);
        } else {
            setStatus("Theme load failed: " + themeError);
        }
    }
    m_assetsPanel->importAssets();
    m_sceneTree->refresh();
    m_viewport->rebuildRuntime();
    // 初始场景成为首个页签（其路径已在构造时规范化）
    m_openScenes.push_back(m_session);
    refreshSceneTabs();
    if (m_engine) {
        // 动画帧推进：编辑器内实时预览（采样直写运行时 Widget，不动文档）
        m_animationTickConnection = m_engine->events().onFrameBegin.connect([this] {
            m_animationService.tick([this](const std::string& nodeId, const std::string& property, const std::string& value) {
                applyAnimationSample(nodeId, property, value);
            });
            if (m_bottomTabs && m_bottomTabs->currentTabId() == "animation")
                m_animation->onTick();
            // 页签脏标记跟随会话（编辑/保存/撤销都会改变脏状态，无独立通知，按帧比对）
            syncSceneTabs();
        });
    }
    if (m_engine) {
        m_rawKeyConnection = m_engine->events().onRawKeyboardInput.connect([this](const TouchEvent& event) {
            if (event.eventType == TOUCH_EVENT_TYPE_KEY_DOWN) {
                handleKeyEvent(event);
            } else if (event.eventType == TOUCH_EVENT_TYPE_CHARACTER) {
                handleChar(event.unicodeCodepoint);
            }
        });
    }
    if (m_engine && m_engine->getFrameState() && m_engine->getFrameState()->inputEventsManager) {
        m_inputConnection =
            m_engine->getFrameState()->inputEventsManager->getResolvedInputEventsDispatcher().connect([this](std::vector<TouchEvent>& events) { handleInput(events); });
    }
    setStatus("Ready");
    return true;
}

}  // namespace morrow::editor
