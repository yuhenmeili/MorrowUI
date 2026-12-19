#ifndef MORROW_EDITOR_SHELL_H
#define MORROW_EDITOR_SHELL_H

#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <vector>

#include "EditorEvents.h"
#include "ProjectSettings.h"
#include "assets/AssetDatabase.h"
#include "assets/ImportQueue.h"
#include "assets/ThemeAsset.h"
#include "scene/AnimationService.h"
#include "morrow/base/UIWidget.h"
#include "build/BuildQueue.h"
#include "morrow/core/Observable.h"
#include "filesystem/ProjectFileSystemModel.h"
#include "morrow/layout/DragDropManager.h"
#include "morrow/layout/MRSplitContainer.h"
#include "morrow/layout/MRTabContainer.h"
#include "scene/EditorSession.h"
#include "scene/NodeTypeCatalog.h"
#include "ui/CreateNodeDialog.h"
#include "ui/DockDropOverlay.h"
#include "ui/DockLayout.h"
#include "panels/FileSystemPanel.h"

namespace morrow {
class Engine;
class BaseButton;
class MRButton;
class MRLabel;
class MRLineEdit;
class MRTextEdit;
class MROptionButton;
class MRPopupMenu;
class TouchEvent;
class Scene2D;
} // namespace morrow

namespace morrow::editor {
enum class PreviewState { Stopped, Starting, Running, Outdated, Failed };

/// 多选对齐/分布模式（视口顶栏按钮）。
enum class AlignMode { Left, CenterH, Right, Top, MiddleV, Bottom, DistributeH, DistributeV };

class InspectorPanel;
class SceneTreePanel;
class ViewportPanel;
class ToolbarPanel;
class AssetBrowserPanel;
class OutputPanel;
class BuildPanel;
class AnimationPanel;
class CommandPalette;
class EditorLayoutController;

class EditorShell {
public:
    EditorShell(const std::shared_ptr<Scene2D>& root, const std::shared_ptr<Engine>& engine, std::filesystem::path projectPath, std::filesystem::path scenePath,
                std::filesystem::path assetRoot);

    ~EditorShell();

    bool initialize(std::string& error);

    EditorEvents& events();

private:
    friend class InspectorPanel;
    friend class SceneTreePanel;
    friend class ViewportPanel;
    friend class ToolbarPanel;
    friend class AssetBrowserPanel;
    friend class OutputPanel;
    friend class BuildPanel;
    friend class AnimationPanel;
    friend class CommandPalette;
    friend class EditorLayoutController;

    void buildLayout();

    bool handleAssetDrag(const TouchEvent& event);

    /// 把世界系指针位置换算到 m_shellRoot 局部系并移动资产拖拽预览。
    void positionAssetDragPreview(float worldX, float worldY);

    void handleInput(std::vector<TouchEvent>& events);

    void handleKeyEvent(const TouchEvent& event);

    bool handleDockDrag(const TouchEvent& event);

    void applyDockLayout();

    void saveDockLayout();

    void syncDockTabs();

    DockDropZone dropZoneAt(float x, float y) const;

    std::shared_ptr<MRTabContainer> tabContainerForId(const std::string& id) const;

    std::string tabGroupForWidget(const std::shared_ptr<Widget>& widget) const;

    void completeDockDrop(float x, float y);

    void handleFramebufferResize(const Vector2& size);

    void handleChar(unsigned int codepoint);

    void setStatus(const std::string& text);

    /// 场景节点剪贴板操作（Ctrl+C/X/V/D 与场景树右键菜单共用）。
    void editCopy();

    void editCut();

    void editPaste();

    void editDuplicate();

    /// 反转选中节点的 locked 标记：锁定节点在视口不可点选（Godot 的锁定语义）。
    void editToggleLock();

    /// 清空视口参考线（场景树右键菜单）。
    void editClearGuides();

    /// 打开 .scene 为新页签并切换过去；已打开的页签只切换（会话含撤销历史，
    /// 切回不丢状态）。打开入口：工具栏 Open / 页签"+" / FileSystem。
    void openScene(const std::filesystem::path& scenePath);

    /// 关闭场景页签（丢弃其会话与撤销历史）；脏场景需再点一次关闭确认丢弃，
    /// 至少保留一个页签。
    void closeScene(const std::shared_ptr<EditorSession>& session);

    /// 新建空场景（仅根节点）并作为页签打开、切换过去。新场景先不落盘
    /// （页签 "(unsaved)"），Ctrl+S 时经系统"另存为"对话框选位置与文件名；
    /// 场景树标题栏 "+" 入口。
    void createScene();

    /// 保存当前场景：尚未落盘的新场景、或 saveAs = true（另存为）时先弹系统
    /// "另存为"对话框选定路径。Ctrl+S / Ctrl+Shift+S / 工具栏 Save / 命令面板 /
    /// 运行前自动保存共用。返回 false = 用户取消或保存失败。
    bool saveCurrentScene(bool saveAs);

    /// 另存为当前场景：弹系统对话框选路径，成功后页签改为新文件名。
    bool saveSceneAs();

    /// 重建顶栏场景页签（页签数/当前页变化时调用）。
    void refreshSceneTabs();

    /// 按会话脏状态同步页签文案/关闭钮（每帧调用，仅变化时改动控件）。
    void syncSceneTabs();

    /// 在锚点控件下方弹出项目内 .scene 列表（选择即打开为页签）。
    void showSceneMenu(const std::shared_ptr<UIWidget>& anchor);

    /// 切换当前会话并刷新全部面板（已是当前会话则不动）。
    void activateScene(const std::shared_ptr<EditorSession>& session);

    /// 更新视口吸附开关/步长按钮文案（按钮在视口顶栏第二行）。
    void refreshSnapButtons();

    /// 场景重建后同步动画服务与面板。
    void syncAnimation();

    /// 动画采样直写运行时 Widget（预览/播放共用）。
    void applyAnimationSample(const std::string& nodeId, const std::string& property, const std::string& value);

    /// 快捷键清单输出到 Output 面板（命令面板入口）。
    void printShortcuts();

    /// 多选对齐/分布：基于选中并集的世界矩形计算逐节点位移，单条撤销。
    void editAlign(AlignMode mode);

    /// 锚点预设（视口顶栏下拉）：保持当前视觉矩形换算 offsets，写 anchor 三键。
    void applyAnchorPreset(int presetIndex);

    bool notifySelectionChanged();
    void addLabel(const std::shared_ptr<UIWidget>& parent, const std::string& text, float x, float y, float width, float height);

    std::shared_ptr<MRButton> addButton(const std::shared_ptr<UIWidget>& parent, const std::wstring& text, float x, float y, float width, float height,
                                        std::function<void()> callback);

    std::shared_ptr<Scene2D> m_scene2D;
    std::shared_ptr<Engine> m_engine;
    EditorEvents m_events;
    Observable<const SelectionState&>::Connection m_selectionChangedConnection;
    std::filesystem::path m_projectPath;
    std::filesystem::path m_scenePath;
    std::filesystem::path m_assetRoot;
    std::shared_ptr<UIWidget> m_shellRoot;
    std::unique_ptr<InspectorPanel> m_inspector;
    std::unique_ptr<SceneTreePanel> m_sceneTree;
    std::unique_ptr<ViewportPanel> m_viewport;
    std::unique_ptr<ToolbarPanel> m_toolbar;
    std::unique_ptr<AssetBrowserPanel> m_assetsPanel;
    std::unique_ptr<OutputPanel> m_output;
    std::unique_ptr<BuildPanel> m_build;
    std::unique_ptr<AnimationPanel> m_animation;
    std::unique_ptr<EditorLayoutController> m_layout;
    AnimationService m_animationService;
    Observable<>::Connection m_animationTickConnection;
    std::shared_ptr<MRSplitContainer> m_workspaceSplit;
    std::shared_ptr<MRSplitContainer> m_mainSplit;
    std::shared_ptr<MRSplitContainer> m_centerSplit;
    std::shared_ptr<MRTabContainer> m_leftTabs;
    std::shared_ptr<MRTabContainer> m_centerTabs;
    std::shared_ptr<MRTabContainer> m_bottomTabs;
    std::shared_ptr<DockDropOverlay> m_dockDropOverlay;
    std::shared_ptr<EditorSession> m_session;
    AssetDatabase m_assets;
    ProjectFileSystemModel m_fileSystem;
    NodeTypeCatalog m_nodeTypeCatalog;
    ImportQueue m_importQueue;
    /// 项目默认主题（.morrow 的 theme 项，可为空）。
    ThemeAsset m_theme;
    bool m_themeLoaded = false;
    BuildQueue m_buildQueue;
    ProjectSettings m_project;
    DockLayout m_dockLayout;
    std::filesystem::path m_dockLayoutPath;
    std::vector<std::string> m_outputLines;
    std::future<BuildTaskResult> m_buildFuture;
    BuildTaskKind m_pendingBuildKind = BuildTaskKind::Build;
    std::filesystem::path m_lastSuccessfulExecutable;
    PreviewState m_previewState = PreviewState::Stopped;
    std::string m_stdoutRemainder;
    std::string m_stderrRemainder;
    Observable<std::vector<TouchEvent>&>::Connection m_inputConnection;
    Observable<const Vector2&>::Connection m_framebufferSizeConnection;
    Observable<const TouchEvent&>::Connection m_rawKeyConnection;
    std::vector<Observable<MRSplitContainer&, float>::Connection> m_splitConnections;
    std::vector<Observable<MRTabContainer&, const std::string&>::Connection> m_tabConnections;
    std::vector<Observable<MRTabContainer&>::Connection> m_tabOrderConnections;
    std::vector<Observable<BaseButton&>::Connection> m_buttonConnections;
    Observable<MROptionButton&, int, const std::wstring&>::Connection m_anchorPresetConnection;
    Observable<MROptionButton&, int, const std::wstring&>::Connection m_canvasPresetConnection;
    /// 打开的场景页签（含撤销历史），与顶栏页签一一对应；未保存的新场景路径为空
    ///（EditorSession::isUntitled），另存为后路径随会话更新。
    std::vector<std::shared_ptr<EditorSession>> m_openScenes;
    /// 场景页签（视口顶栏首行，Godot 式）：每项 = 页签按钮 + 关闭按钮。
    struct SceneTab {
        std::shared_ptr<MRButton> tab;
        std::shared_ptr<MRButton> close;
        std::shared_ptr<EditorSession> session;
        bool dirty = false;          // 上次同步到的脏状态
        bool discardArmed = false;   // 脏场景首次点关闭：置位，再点一次才丢弃
        Observable<BaseButton&>::Connection tabClick;
        Observable<BaseButton&>::Connection closeClick;
    };
    std::vector<SceneTab> m_sceneTabs;
    float m_sceneTabsWidth = -1.0f;   // 上次排布页签时的视口宽度
    /// 系统保存对话框上次使用的目录（新场景另存为的起始目录）。
    std::filesystem::path m_lastSaveDirectory;
    std::shared_ptr<MRButton> m_sceneTabAddButton;
    std::shared_ptr<MRButton> m_openButton;
    std::shared_ptr<MRPopupMenu> m_sceneMenu;
    Observable<MRPopupMenu&, int, const std::wstring&>::Connection m_sceneMenuConnection;
    std::vector<std::filesystem::path> m_sceneMenuPaths;
    std::shared_ptr<CommandPalette> m_commandPalette;
    std::vector<Observable<MRTextEdit&, const std::wstring&>::Connection> m_copyConnections;
    std::string m_status;
    std::string m_selectedNodeId;
    std::string m_pendingAssetId;    std::shared_ptr<Widget> m_pendingAssetSource;
    std::shared_ptr<MRButton> m_assetDragPreview;
    float m_assetDragStartX = 0.0f;
    float m_assetDragStartY = 0.0f;
    std::vector<std::string> m_lastNotifiedSelection;
    DragDropManager m_dragDrop;
    std::string m_pendingDockTab;
    std::string m_pendingDockGroup;
    float m_pendingDockX = 0.0f;
    float m_pendingDockY = 0.0f;
};
} // namespace morrow::editor

#endif  // MORROW_EDITOR_SHELL_H
