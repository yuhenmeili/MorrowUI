#include "panels/ToolbarPanel.h"

#include <string>

#include "EditorShell.h"
#include "morrow/elements/MRButton.h"
#include "morrow/elements/MRPopupMenu.h"
#include "panels/AssetBrowserPanel.h"
#include "panels/BuildPanel.h"
#include "panels/InspectorPanel.h"
#include "panels/SceneTreePanel.h"
#include "panels/ViewportPanel.h"

namespace morrow::editor {

ToolbarPanel::ToolbarPanel(EditorShell& shell) : m_shell(shell) {
}

/// 工具栏按钮从左边缘起依次排列（间距 4px），按最窄 1036px framebuffer 排布；
/// 吸附开关/步长按钮在视口顶栏第二行（EditorShell 创建，文案由 EditorShell::refreshSnapButtons 维护）。
void ToolbarPanel::build() {
    float x = 8.0f;
    const auto next = [&x](float width) {
        const float result = x;
        x += width + 4.0f;
        return result;
    };
    // Open：弹出项目内 .scene 列表，选择后作为新页签打开（与当前场景并排切换）
    m_shell.m_openButton = m_shell.addButton(panel, L"Open", next(56.0f), 4.0f, 56.0f, 30.0f, nullptr);
    m_shell.m_buttonConnections.emplace_back(m_shell.m_openButton->events().onClicked.connect([this, weak = std::weak_ptr<MRButton>(m_shell.m_openButton)](BaseButton&) {
        m_shell.showSceneMenu(weak.lock());
    }));
    m_shell.addButton(panel, L"Save", next(66.0f), 4.0f, 66.0f, 30.0f, [this] {
        std::string error;
        if (m_shell.m_session->save(error))
            m_shell.setStatus("Saved");
        else
            m_shell.setStatus(error);
    });
    m_shell.addButton(panel, L"Undo", next(66.0f), 4.0f, 66.0f, 30.0f, [this] {
        std::string error;
        if (m_shell.m_session->undo(error)) {
            m_shell.m_viewport->rebuildRuntime();
            m_shell.m_sceneTree->refresh();
            m_shell.m_inspector->refresh();
        }
        m_shell.setStatus(error.empty() ? "Undo" : error);
    });
    m_shell.addButton(panel, L"Redo", next(66.0f), 4.0f, 66.0f, 30.0f, [this] {
        std::string error;
        if (m_shell.m_session->redo(error)) {
            m_shell.m_viewport->rebuildRuntime();
            m_shell.m_sceneTree->refresh();
            m_shell.m_inspector->refresh();
        }
        m_shell.setStatus(error.empty() ? "Redo" : error);
    });
    m_shell.addButton(panel, L"Configure", next(78.0f), 4.0f, 78.0f, 30.0f, [this] { m_shell.m_build->run(BuildTaskKind::Configure); });
    m_shell.addButton(panel, L"Build", next(70.0f), 4.0f, 70.0f, 30.0f, [this] { m_shell.m_build->run(BuildTaskKind::Build); });
    m_shell.addButton(panel, L"Build & Run", next(104.0f), 4.0f, 104.0f, 30.0f, [this] { m_shell.m_build->run(BuildTaskKind::BuildAndRun); });
    m_shell.addButton(panel, L"Run Last", next(86.0f), 4.0f, 86.0f, 30.0f, [this] { m_shell.m_build->run(BuildTaskKind::Run); });
    m_shell.addButton(panel, L"Stop", next(64.0f), 4.0f, 64.0f, 30.0f, [this] { m_shell.m_build->stop(); });
    m_shell.addButton(panel, L"Import", next(70.0f), 4.0f, 70.0f, 30.0f, [this] { m_shell.m_assetsPanel->importAssets(); });
    m_shell.addButton(panel, L"Assets", next(72.0f), 4.0f, 72.0f, 30.0f, [this] { m_shell.m_assetsPanel->refresh(); });
}

}  // namespace morrow::editor
