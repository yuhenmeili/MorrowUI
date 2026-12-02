#ifndef MORROW_EDITOR_FILE_SYSTEM_PANEL_H
#define MORROW_EDITOR_FILE_SYSTEM_PANEL_H

#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "morrow/base/UIWidget.h"
#include "morrow/core/Observable.h"
#include "morrow/elements/MRTree.h"
#include "filesystem/FileSystemWatcher.h"
#include "filesystem/ProjectFileSystemModel.h"
#include "filesystem/ThumbnailService.h"

namespace morrow {
class BaseButton;
class MRButton;
class MRLabel;
class MRLineEdit;
class MRImage;
class MRScrollContainer;
class MRTextEdit;
} // namespace morrow

namespace morrow::editor {
class FileSystemPanel : public UIWidget {
public:
    static std::shared_ptr<FileSystemPanel> create(ProjectFileSystemModel& model, std::function<void(const std::string&)> statusCallback = {},
                                                   std::function<void()> assetChangeCallback = {},
                                                   std::function<void(const ProjectFileEntry&)> selectionCallback = {});

    void refreshView();

    const ProjectFileEntry* entryForWidget(const std::shared_ptr<Widget>& widget) const;

    bool selectAsset(const std::string& assetId, bool notify = true);

    std::vector<const ProjectFileEntry*> selectedEntries() const;

    void setContextMenuCallback(std::function<void(const ProjectFileEntry*, float, float)> callback) {
        m_contextMenuCallback = std::move(callback);
    }

    /// 双击 .scene 文件时的回调（宿主负责打开为页签）。
    void setActivateCallback(std::function<void(const ProjectFileEntry&)> callback) {
        m_activateCallback = std::move(callback);
    }

    const std::filesystem::path& currentDirectory() const {
        return m_currentDirectory;
    }

    MRTree::Events& treeEvents() {
        return m_tree->events();
    }

    Observable<MRTree&, int, const std::wstring&, float, float>::Connection treeContextConnection;

    void update(FrameStateSharedPtr frameState) override;

private:
    FileSystemPanel(ProjectFileSystemModel& model, std::function<void(const std::string&)> statusCallback, std::function<void()> assetChangeCallback);

    void initializeControls();

    void layoutControls();

    void rebuildTree();

    void rebuildGrid();

    void refreshModel();

    void handleSelection(int id);

    void handleGridClick(int id, uint32_t modifiers);

    /// 记录一次点击；同一项 400ms 内再次点击视为双击（返回 true）。
    bool noteClick(int id);

    /// 双击激活：.scene 文件通知宿主打开。
    void activate(const ProjectFileEntry& entry);

    void cycleSort();

    void toggleView();

    void navigateBack();

    void updateCardStyles();

    std::wstring entryText(const ProjectFileEntry& entry) const;

    void setPanelStatus(const std::string& status);

    ProjectFileSystemModel& m_model;
    std::function<void(const std::string&)> m_statusCallback;
    std::function<void()> m_assetChangeCallback;
    std::function<void(const ProjectFileEntry&)> m_selectionCallback;
    std::function<void(const ProjectFileEntry*, float, float)> m_contextMenuCallback;
    std::function<void(const ProjectFileEntry&)> m_activateCallback;
    int m_lastClickId = -1;
    std::chrono::steady_clock::time_point m_lastClickTime{};
    std::shared_ptr<MRLabel> m_titleLabel;
    std::shared_ptr<MRButton> m_refreshButton;
    std::shared_ptr<MRButton> m_sortButton;
    std::shared_ptr<MRButton> m_viewButton;
    std::shared_ptr<MRButton> m_backButton;
    std::shared_ptr<MRLineEdit> m_searchEdit;
    std::shared_ptr<MRLabel> m_pathLabel;
    std::shared_ptr<MRTree> m_tree;
    std::shared_ptr<MRScrollContainer> m_gridScroll;
    std::shared_ptr<UIWidget> m_gridContent;
    std::shared_ptr<MRLabel> m_statusLabel;
    Observable<BaseButton&>::Connection m_refreshConnection;
    Observable<BaseButton&>::Connection m_sortConnection;
    Observable<BaseButton&>::Connection m_viewConnection;
    Observable<BaseButton&>::Connection m_backConnection;
    Observable<MRTextEdit&, const std::wstring&>::Connection m_searchConnection;
    Observable<MRTree&, int, const std::wstring&>::Connection m_selectionConnection;
    std::vector<EventConnection> m_gridConnections;
    std::vector<std::pair<int, std::shared_ptr<MRButton>>> m_gridCards;
    std::vector<std::pair<std::filesystem::path, std::shared_ptr<MRImage>>> m_gridImages;
    FileSystemWatcher m_watcher;
    ThumbnailService m_thumbnails;
    std::filesystem::path m_currentDirectory = ".";
    bool m_gridMode = false;
    std::string m_filter;
    std::string m_status = "Ready";
};
} // namespace morrow::editor

#endif  // MORROW_EDITOR_FILE_SYSTEM_PANEL_H
