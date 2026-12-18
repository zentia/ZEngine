#pragma once
#include "ZSlate/Widgets/Layout/SBoxPanel.h"
#include "ZSlate/Widgets/Input/SButton.h"
#include "ZSlate/Widgets/Text/STextBlock.h"
#include "ZSlate/Widgets/Views/SListView.h"
#include "ZSlate/Widgets/Input/SEditableTextBox.h"
#include "ZSlate/Widgets/Layout/SSpacer.h"
#include "ZSlate/Widgets/SWidget.h"
#include "ZSlate/Core/ZSlateTypes.h"
#include "SBranchTable.h"
#include "ContextMenuHelper.h"
#include "../Workspace/WorkspaceProbe.h"
#include "../Services/JsonConfig.h"
#include "../Services/ExternalTools.h"
#include "../Services/IdeSettings.h"
#include "../Services/GridLayoutStore.h"
#include "FieldDialog.h"
#include <Windows.h>
#include <shlobj_core.h>
#include <filesystem>
#include <chrono>
#include <future>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <functional>
#include <algorithm>

namespace ClientProj {

// Merged view: one row per OSGame workspace, showing the SVN project branch
// and the paired Git engine branch side by side. The separate "Git" tab was
// folded into this tab, so SVN/Git actions live in one context menu.
class BranchesTab {
public:
    BranchesTab();
    std::shared_ptr<ZSlate::SWidget> GetRoot() const { return m_Root; }
    void Refresh();

private:
    void BuildUI();
    void BuildPathManager();
    void TogglePathManager();
    void ClosePathManager(bool refreshBranches = false);
    void OnFilterChanged(const std::string& text);
    void OnRefresh();
    void OnOpenExplorer();
    void OnOpenWorkspaceInIde(const std::string& ide);
    void OpenIdeFor(const std::string& ide, const std::string& path, const std::string& label);
    void OnOpenEngine();
    void OnSvnUpdate();
    void OnSvnLog();
    void OnGitLog();
    void OnManagePaths();
    void OnAddPath();
    void OnRemovePath();
    void OnAutoDetect();
    void OnBranchRightClick(int32_t index, const ZSlate::Vector2& screenPos);
    void OnRowDoubleClick(int32_t index);
    void SaveGridLayout();
    void OnPathRightClick(int32_t index, const ZSlate::Vector2& screenPos);
    void SavePaths();
    void LoadPaths();
    void RebuildPathList();
    void DoRebuild();
    void RenderGrid();

    const WorkspaceProbe::Row* SelectedRow() const;
    std::string SelectedProject() const;
    void OpenFolderWithStatus(const std::string& path, const std::string& label);
    void RunGitCommand(const WorkspaceProbe::Row& row, const std::string& command);
    void OpenUgit(const WorkspaceProbe::Row& row, const std::string& verb);

    // Background scan: worker only reads the filesystem; OnFrame() applies the
    // result on the UI thread because RenderGrid touches widgets.
    struct FScanResult
    {
        std::vector<std::string> Roots;
        std::vector<WorkspaceProbe::Row> Rows;
    };
    void RefreshAsync();

    std::shared_ptr<ZSlate::SBoxPanel> m_Root;
    std::shared_ptr<ZSlate::SBoxPanel> m_PathManagerPanel;
    std::shared_ptr<SBranchTable> m_BranchTable;
    std::shared_ptr<ZSlate::SListView<std::string>> m_PathListView;
    std::shared_ptr<ZSlate::TSimpleListViewDataSource<std::string>> m_PathDataSource;
    std::shared_ptr<ZSlate::STextBlock> m_StatusLabel;
    std::shared_ptr<ZSlate::STextBlock> m_PathStatus;
    std::shared_ptr<ZSlate::SEditableTextBox> m_FilterBox;

    std::vector<WorkspaceProbe::Row> m_Items;
    std::vector<WorkspaceProbe::Row> m_FilteredItems;
    std::vector<std::string> m_Paths;      // workspace roots
    std::string m_FilterText;
    bool m_PathManagerVisible = false;
    bool m_NeedsRebuild = false;

    std::future<FScanResult> m_ScanFuture;
    bool m_Scanning = false;
    int m_PathSelectedIndex = -1;
    int m_BranchSelectedIndex = -1;

public:
    // Called from main loop — handle deferred root rebuilds, returns true if rebuild happened
    bool OnFrame();
};

// Helper
inline std::shared_ptr<ZSlate::SButton> BMakeBtn(const std::string& text, std::function<void()> cb,
                                                  float fontSize = 15.0f) {
    auto btn = std::make_shared<ZSlate::SButton>();
    btn->NormalColor  = ZSlate::UIColor(0.32f, 0.38f, 0.48f, 1.0f);
    btn->HoverColor   = ZSlate::UIColor(0.42f, 0.52f, 0.66f, 1.0f);
    btn->PressedColor = ZSlate::UIColor(0.22f, 0.28f, 0.38f, 1.0f);
    auto lbl = std::make_shared<ZSlate::STextBlock>();
    lbl->Text = text; lbl->FontSize = fontSize; lbl->Color = ZSlate::UIColor(0.96f, 0.97f, 1.0f, 1.0f);
    btn->SetContent(lbl);
    btn->OnClicked = std::move(cb);
    btn->Padding = {12.0f, 6.0f};
    return btn;
}

// Primary action button (slightly accented)
inline std::shared_ptr<ZSlate::SButton> BMakeBtnPrimary(const std::string& text, std::function<void()> cb,
                                                        float fontSize = 15.0f) {
    auto btn = BMakeBtn(text, std::move(cb), fontSize);
    btn->NormalColor  = ZSlate::UIColor(0.20f, 0.45f, 0.78f, 1.0f);
    btn->HoverColor   = ZSlate::UIColor(0.28f, 0.55f, 0.88f, 1.0f);
    btn->PressedColor = ZSlate::UIColor(0.16f, 0.38f, 0.65f, 1.0f);
    return btn;
}

namespace {
    inline void BOpenInTerminal(const std::string& path) {
        std::string cmd = "start cmd.exe /K \"cd /d " + path + "\"";
        system(cmd.c_str());
    }

    // A low-integrity token (from a Low Mandatory Level label on the exe or an
    // inherited one from a parent directory) cannot talk to the desktop's
    // Explorer through DDE/COM. Surface that fact instead of silently failing.
    inline std::string BTopHint() {
        if (Tools::IsLowIntegrity())
            return "WARNING: low-integrity process (Low Mandatory Level label) — Explorer/IDE integration blocked by UIPI";
        return "One row = one OSGame workspace. Right-click for SVN/Git actions.";
    }
} // namespace

// --- BranchesTab implementation ---

inline BranchesTab::BranchesTab()
    : m_Root(std::make_shared<ZSlate::SBoxPanel>(ZSlate::EOrientation::Vertical))
{
    m_BranchTable = std::make_shared<SBranchTable>();
    m_BranchTable->OnSelectionChanged = [this](const WorkspaceProbe::Row&, int32_t idx) {
        m_BranchSelectedIndex = idx;
    };
    m_BranchTable->OnItemRightClicked = [this](int32_t index, const ZSlate::Vector2& pos) {
        OnBranchRightClick(index, pos);
    };
    // Double-click opens the workspace root (the row's identity).
    m_BranchTable->OnItemDoubleClicked = [this](int32_t index) {
        OnRowDoubleClick(index);
    };

    // Column layout: restore persisted order/widths, then persist after every
    // resize or reorder (C# GridLayoutBinder). Separate id so old 5-column
    // SVN layouts cannot leak into the merged table.
    if (auto header = m_BranchTable->GetHeaderRow()) {
        header->ApplyLayout(GridLayout::OrderedWidths("WorkspacesTab"));
        header->OnColumnsChanged = [this]() { SaveGridLayout(); };
    }

    m_PathDataSource = std::make_shared<ZSlate::TSimpleListViewDataSource<std::string>>(std::vector<std::string>{});
    m_PathListView = std::make_shared<ZSlate::SListView<std::string>>();
    m_PathListView->SetDataSource(m_PathDataSource);
    m_PathListView->ItemHeight = 30.0f;
    m_PathListView->SetOnGenerateItemWidget([](const std::string& item, int32_t, const auto&) {
        auto w = std::make_shared<ZSlate::STextBlock>();
        w->Text = item; w->FontSize = 16.0f;
        w->Color = ZSlate::UIColor(0.85f, 0.88f, 0.92f, 1.0f);
        return w;
    });
    m_PathListView->SetOnSelectionChanged([this](const auto& sel) {
        m_PathSelectedIndex = sel.empty() ? -1 : sel[0];
    });
    m_PathListView->SetOnItemRightClicked([this](int32_t index, const ZSlate::Vector2& pos) {
        OnPathRightClick(index, pos);
    });

    BuildUI();
    RefreshAsync();
}

inline void BranchesTab::BuildUI() {
    // ---- Top bar: Filter ----
    auto topBar = std::make_shared<ZSlate::SHorizontalBox>();
    auto filterLabel = std::make_shared<ZSlate::STextBlock>();
    filterLabel->Text = "Filter:"; filterLabel->FontSize = 16.0f;
    filterLabel->Color = ZSlate::UIColor(0.75f, 0.80f, 0.90f, 1.0f);
    topBar->AddSlot(filterLabel);
    topBar->AddSlot(std::make_shared<ZSlate::SSpacer>(ZSlate::Vector2(8, 1)));

    m_FilterBox = std::make_shared<ZSlate::SEditableTextBox>();
    m_FilterBox->MinWidth = 320.0f;
    m_FilterBox->FontSize = 16.0f;
    m_FilterBox->OnTextChanged = [this](const std::string& text) { OnFilterChanged(text); };
    topBar->AddSlot(m_FilterBox);
    topBar->AddSlot(std::make_shared<ZSlate::SSpacer>(ZSlate::Vector2(16, 1)));

    auto hint = std::make_shared<ZSlate::STextBlock>();
    hint->Text = BTopHint();
    hint->FontSize = 13.0f;
    hint->Color = ZSlate::UIColor(0.55f, 0.60f, 0.70f, 1.0f);
    topBar->AddSlot(hint);
    m_Root->AddSlot(topBar);
    m_Root->AddSlot(std::make_shared<ZSlate::SSpacer>(ZSlate::Vector2(0, 6)));

    // Toolbar — SVN actions target Client_proj, Git actions target unity-engine-source.
    auto toolbar = std::make_shared<ZSlate::SHorizontalBox>();
    auto addBtn = [&](const std::string& text, std::function<void()> cb) {
        toolbar->AddSlot(BMakeBtn(text, std::move(cb)));
        toolbar->AddSlot(std::make_shared<ZSlate::SSpacer>(ZSlate::Vector2(6, 1)));
    };
    toolbar->AddSlot(BMakeBtnPrimary("Refresh", [this]() { OnRefresh(); }));
    toolbar->AddSlot(std::make_shared<ZSlate::SSpacer>(ZSlate::Vector2(6, 1)));
    addBtn("Explorer",     [this]() { OnOpenExplorer(); });
    addBtn("VS Code",      [this]() { OnOpenWorkspaceInIde("vscode"); });
    addBtn("Cursor",       [this]() { OnOpenWorkspaceInIde("cursor"); });
    addBtn("Engine",       [this]() { OnOpenEngine(); });
    addBtn("SVN Update",   [this]() { OnSvnUpdate(); });
    addBtn("SVN Log",      [this]() { OnSvnLog(); });
    addBtn("Commit",       [this]() {
        const std::string path = SelectedProject();
        if (!path.empty()) Tools::OpenTortoiseProc("commit", path);
    });
    addBtn("Git Log",      [this]() { OnGitLog(); });
    addBtn(m_PathManagerVisible ? "Close Workspaces" : "Manage Workspaces",
                                [this]() { OnManagePaths(); });
    m_Root->AddSlot(toolbar);
    m_Root->AddSlot(std::make_shared<ZSlate::SSpacer>(ZSlate::Vector2(0, 6)));

    // Workspace-root editor (only when visible)
    if (m_PathManagerVisible) {
        BuildPathManager();
        m_Root->AddSlot(m_PathManagerPanel);
    } else {
        m_PathManagerPanel = std::make_shared<ZSlate::SBoxPanel>(ZSlate::EOrientation::Vertical);
    }

    m_Root->AddSlot(m_BranchTable).Fill();

    m_Root->AddSlot(std::make_shared<ZSlate::SSpacer>(ZSlate::Vector2(0, 4)));
    m_StatusLabel = std::make_shared<ZSlate::STextBlock>();
    m_StatusLabel->Text = "Ready";
    m_StatusLabel->FontSize = 15.0f;
    m_StatusLabel->Color = ZSlate::UIColor(0.70f, 0.75f, 0.85f, 1.0f);
    m_Root->AddSlot(m_StatusLabel);
}

inline void BranchesTab::BuildPathManager() {
    m_PathManagerPanel = std::make_shared<ZSlate::SBoxPanel>(ZSlate::EOrientation::Vertical);

    auto titleBar = std::make_shared<ZSlate::SHorizontalBox>();
    auto title = std::make_shared<ZSlate::STextBlock>();
    title->Text = "Workspace Roots";
    title->FontSize = 18.0f;
    title->Color = ZSlate::UIColor(0.95f, 0.97f, 1.0f, 1.0f);
    titleBar->AddSlot(title);
    titleBar->AddSlot(std::make_shared<ZSlate::SSpacer>(ZSlate::Vector2(16, 1)));
    titleBar->AddSlot(BMakeBtn("Add Folder...", [this]() { OnAddPath(); }));
    titleBar->AddSlot(std::make_shared<ZSlate::SSpacer>(ZSlate::Vector2(8, 1)));
    titleBar->AddSlot(BMakeBtn("Remove",        [this]() { OnRemovePath(); }));
    titleBar->AddSlot(std::make_shared<ZSlate::SSpacer>(ZSlate::Vector2(8, 1)));
    titleBar->AddSlot(BMakeBtn("Auto-Detect",   [this]() { OnAutoDetect(); }));
    titleBar->AddSlot(std::make_shared<ZSlate::SSpacer>(ZSlate::Vector2(16, 1)));
    titleBar->AddSlot(BMakeBtn("Save && Close",  [this]() { ClosePathManager(true); }));
    titleBar->AddSlot(std::make_shared<ZSlate::SSpacer>(ZSlate::Vector2(8, 1)));
    titleBar->AddSlot(BMakeBtn("Cancel",         [this]() { ClosePathManager(false); }));
    m_PathManagerPanel->AddSlot(titleBar);
    m_PathManagerPanel->AddSlot(std::make_shared<ZSlate::SSpacer>(ZSlate::Vector2(0, 4)));

    auto hint = std::make_shared<ZSlate::STextBlock>();
    hint->Text = "  Workspace dirs to scan (e.g. E:\\OSGame1) — each holds Client_proj (SVN) + unity-engine-source (Git)";
    hint->FontSize = 13.0f;
    hint->Color = ZSlate::UIColor(0.5f, 0.55f, 0.65f, 1.0f);
    m_PathManagerPanel->AddSlot(hint);
    m_PathManagerPanel->AddSlot(std::make_shared<ZSlate::SSpacer>(ZSlate::Vector2(0, 4)));

    m_PathManagerPanel->AddSlot(m_PathListView).Fill();
    m_PathManagerPanel->AddSlot(std::make_shared<ZSlate::SSpacer>(ZSlate::Vector2(0, 4)));

    m_PathStatus = std::make_shared<ZSlate::STextBlock>();
    m_PathStatus->Text = std::to_string(m_Paths.size()) + " workspace root(s)";
    m_PathStatus->FontSize = 15.0f;
    m_PathStatus->Color = ZSlate::UIColor(0.45f, 0.5f, 0.6f, 1.0f);
    m_PathManagerPanel->AddSlot(m_PathStatus);

    m_PathManagerPanel->AddSlot(std::make_shared<ZSlate::SSpacer>(ZSlate::Vector2(0, 6)));
}

inline void BranchesTab::DoRebuild() {
    auto newRoot = std::make_shared<ZSlate::SBoxPanel>(ZSlate::EOrientation::Vertical);

    auto topBar = std::make_shared<ZSlate::SHorizontalBox>();
    auto filterLabel = std::make_shared<ZSlate::STextBlock>();
    filterLabel->Text = "Filter:"; filterLabel->FontSize = 16.0f;
    filterLabel->Color = ZSlate::UIColor(0.6f, 0.65f, 0.75f, 1.0f);
    topBar->AddSlot(filterLabel);

    m_FilterBox = std::make_shared<ZSlate::SEditableTextBox>();
    m_FilterBox->MinWidth = 280.0f;
    m_FilterBox->FontSize = 16.0f;
    m_FilterBox->SetText(m_FilterText);
    m_FilterBox->OnTextChanged = [this](const std::string& text) { OnFilterChanged(text); };
    topBar->AddSlot(m_FilterBox);
    topBar->AddSlot(std::make_shared<ZSlate::SSpacer>(ZSlate::Vector2(16, 1)));

    auto hint = std::make_shared<ZSlate::STextBlock>();
    hint->Text = BTopHint();
    hint->FontSize = 13.0f;
    hint->Color = ZSlate::UIColor(0.45f, 0.5f, 0.6f, 1.0f);
    topBar->AddSlot(hint);
    newRoot->AddSlot(topBar);
    newRoot->AddSlot(std::make_shared<ZSlate::SSpacer>(ZSlate::Vector2(0, 4)));

    auto toolbar = std::make_shared<ZSlate::SHorizontalBox>();
    auto addBtn = [&](const std::string& text, std::function<void()> cb) {
        toolbar->AddSlot(BMakeBtn(text, std::move(cb)));
        toolbar->AddSlot(std::make_shared<ZSlate::SSpacer>(ZSlate::Vector2(6, 1)));
    };
    toolbar->AddSlot(BMakeBtnPrimary("Refresh", [this]() { OnRefresh(); }));
    toolbar->AddSlot(std::make_shared<ZSlate::SSpacer>(ZSlate::Vector2(6, 1)));
    addBtn("Explorer",     [this]() { OnOpenExplorer(); });
    addBtn("VS Code",      [this]() { OnOpenWorkspaceInIde("vscode"); });
    addBtn("Cursor",       [this]() { OnOpenWorkspaceInIde("cursor"); });
    addBtn("Engine",       [this]() { OnOpenEngine(); });
    addBtn("SVN Update",   [this]() { OnSvnUpdate(); });
    addBtn("SVN Log",      [this]() { OnSvnLog(); });
    addBtn("Commit",       [this]() {
        const std::string path = SelectedProject();
        if (!path.empty()) Tools::OpenTortoiseProc("commit", path);
    });
    addBtn("Git Log",      [this]() { OnGitLog(); });
    addBtn(m_PathManagerVisible ? "Close Workspaces" : "Manage Workspaces",
                                [this]() { OnManagePaths(); });
    newRoot->AddSlot(toolbar);
    newRoot->AddSlot(std::make_shared<ZSlate::SSpacer>(ZSlate::Vector2(0, 4)));

    if (m_PathManagerVisible) {
        BuildPathManager();
        newRoot->AddSlot(m_PathManagerPanel);
    }

    newRoot->AddSlot(m_BranchTable).Fill();
    newRoot->AddSlot(std::make_shared<ZSlate::SSpacer>(ZSlate::Vector2(0, 4)));
    newRoot->AddSlot(m_StatusLabel);

    m_Root = newRoot;
    ZSlate::SlateApplication::Get().SetRootContent(m_Root);
    m_NeedsRebuild = false;
}

inline bool BranchesTab::OnFrame() {
    bool didWork = false;

    if (m_Scanning && m_ScanFuture.valid() &&
        m_ScanFuture.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        FScanResult result = m_ScanFuture.get();
        m_Scanning = false;

        m_Paths = std::move(result.Roots);
        m_Items = std::move(result.Rows);

        if (m_Items.empty())
            m_StatusLabel->Text = "No workspaces found. Use 'Manage Workspaces' to add scan directories.";
        else
            m_StatusLabel->Text = "Found " + std::to_string(m_Items.size()) + " workspaces";

        RenderGrid();
        didWork = true;
    }

    if (m_NeedsRebuild) { DoRebuild(); return true; }
    return didWork;
}

inline void BranchesTab::OnFilterChanged(const std::string& text) {
    m_FilterText = text;
    RenderGrid();
}

inline void BranchesTab::RenderGrid() {
    m_FilteredItems.clear();
    std::string needle = WorkspaceProbe::Lower(m_FilterText);

    for (const auto& item : m_Items) {
        if (!needle.empty()) {
            std::string hay = WorkspaceProbe::Lower(item.FilterText());
            if (hay.find(needle) == std::string::npos) continue;
        }
        m_FilteredItems.push_back(item);
    }

    m_BranchTable->SetItems(m_FilteredItems);
    m_StatusLabel->Text = "Visible: " + std::to_string(m_FilteredItems.size())
                        + " / Total: " + std::to_string(m_Items.size());
}

inline const WorkspaceProbe::Row* BranchesTab::SelectedRow() const {
    if (m_BranchSelectedIndex >= 0 && m_BranchSelectedIndex < (int)m_FilteredItems.size())
        return &m_FilteredItems[m_BranchSelectedIndex];
    return nullptr;
}

inline std::string BranchesTab::SelectedProject() const {
    const auto* row = SelectedRow();
    if (!row) return {};
    return row->ProjectPath.empty() ? row->Root : row->ProjectPath;
}

inline void BranchesTab::OpenFolderWithStatus(const std::string& path, const std::string& label) {
    if (Tools::OpenExplorer(path)) { m_StatusLabel->Text = label + ": " + path; return; }

    std::string message = "Explorer failed (ShellExecute error "
                        + std::to_string(Tools::LastShellError()) + "): " + path;
    if (Tools::IsLowIntegrity())
        message += " — low-integrity process: Low Mandatory Level label on the exe / parent dir";
    m_StatusLabel->Text = message;
}

inline void BranchesTab::TogglePathManager() {
    m_PathManagerVisible = !m_PathManagerVisible;
    if (m_PathManagerVisible) {
        LoadPaths();
        RebuildPathList();
    }
    m_NeedsRebuild = true;
}

inline void BranchesTab::ClosePathManager(bool saveAndRefresh) {
    // "Cancel" must not write workspaces.json: once that file exists it becomes
    // authoritative and suppresses auto-discovery of newly added drives.
    if (saveAndRefresh) SavePaths();
    TogglePathManager();
    if (saveAndRefresh) RefreshAsync();
}

inline void BranchesTab::OnManagePaths() { TogglePathManager(); }

inline void BranchesTab::Refresh() {
    m_Paths = WorkspaceProbe::Roots();
    m_Items = WorkspaceProbe::Scan(m_Paths);
    RenderGrid();
}

// The scan shells out to svn.exe once per workspace (4 info queries each), so
// run it off the UI thread; OnFrame() collects the result.
inline void BranchesTab::RefreshAsync() {
    if (m_Scanning) return;

    m_Scanning = true;
    m_StatusLabel->Text = "Scanning OSGame workspaces (SVN + Git)...";

    m_ScanFuture = std::async(std::launch::async, []() -> FScanResult {
        const std::vector<std::string> roots = WorkspaceProbe::Roots();
        return { roots, WorkspaceProbe::Scan(roots) };
    });
}

inline void BranchesTab::OnRefresh() { RefreshAsync(); }

inline void BranchesTab::OnOpenExplorer() {
    const std::string path = SelectedProject();
    if (path.empty()) { m_StatusLabel->Text = "Select a workspace first"; return; }
    OpenFolderWithStatus(path, "Opened");
}

// Both IDE buttons act on the workspace root; there is no per-level
// (workspace / project / engine) or preference-based IDE entry any more.
inline void BranchesTab::OnOpenWorkspaceInIde(const std::string& ide) {
    const auto* row = SelectedRow();
    if (!row) { m_StatusLabel->Text = "Select a workspace first"; return; }
    OpenIdeFor(ide, row->Root, "workspace");
}

inline void BranchesTab::OpenIdeFor(const std::string& ide, const std::string& path,
                                    const std::string& label) {
    if (path.empty()) { m_StatusLabel->Text = "No " + label + " path to open"; return; }
    Tools::OpenInIdeWith(ide, path);
    m_StatusLabel->Text = "Opening " + label + " in " + IdeSettings::CanonicalName(ide) + ": " + path;
}

inline void BranchesTab::OnOpenEngine() {
    const auto* row = SelectedRow();
    if (!row) { m_StatusLabel->Text = "Select a workspace first"; return; }
    const std::string path = row->EnginePath.empty() ? row->Root : row->EnginePath;
    OpenFolderWithStatus(path, "Opened engine");
}

inline void BranchesTab::OnSvnUpdate() {
    const std::string path = SelectedProject();
    if (path.empty()) return;
    if (Tools::RunTortoiseVerb(path, "update")) {
        m_StatusLabel->Text = "SVN Update: " + path;
        RefreshAsync();
    } else {
        m_StatusLabel->Text = "SVN Update failed — working copy or svn.exe / TortoiseSVN missing: " + path;
    }
}

inline void BranchesTab::OnSvnLog() {
    const std::string path = SelectedProject();
    if (path.empty()) return;
    Tools::OpenTortoiseLog(path);
    m_StatusLabel->Text = "Showing log for: " + path;
}

inline void BranchesTab::RunGitCommand(const WorkspaceProbe::Row& row, const std::string& command) {
    if (row.EnginePath.empty()) {
        m_StatusLabel->Text = "No unity-engine-source in " + row.Root;
        return;
    }
    Tools::OpenPowerShellConsole(row.EnginePath, "git " + command, "Git " + command);
    m_StatusLabel->Text = "git " + command + " @ " + row.EnginePath;
}

inline void BranchesTab::OpenUgit(const WorkspaceProbe::Row& row, const std::string& verb) {
    const std::string ugit = Tools::ResolveUgit();
    if (ugit.empty()) { m_StatusLabel->Text = "UGit not found"; return; }
    if (row.EnginePath.empty()) { m_StatusLabel->Text = "No unity-engine-source in " + row.Root; return; }

    // Let the .bat file association start cmd. Do NOT hand-build
    // "cmd.exe /c \"<bat>\" <verb> \"<path>\"" — with more than two quotes
    // cmd strips the first and last quote (/C rule 2), turning the command
    // into '...ugit.bat" open "...', which fails as "not recognized".
    const std::string params = verb + " \"" + row.EnginePath + "\"";
    HINSTANCE result = ShellExecuteA(nullptr, "open", ugit.c_str(), params.c_str(),
                                     nullptr, SW_SHOW);
    if (reinterpret_cast<INT_PTR>(result) > 32)
        m_StatusLabel->Text = "UGit " + verb + ": " + row.EnginePath;
    else
        m_StatusLabel->Text = "UGit " + verb + " failed (ShellExecute error "
                            + std::to_string(reinterpret_cast<INT_PTR>(result)) + ")";
}

inline void BranchesTab::OnGitLog() {
    const auto* row = SelectedRow();
    if (!row) return;
    RunGitCommand(*row, "log --oneline --decorate -20");
}

inline void BranchesTab::OnAddPath() {
    BROWSEINFOA bi = {};
    bi.lpszTitle = "Select an OSGame workspace directory (contains Client_proj + unity-engine-source)";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    LPITEMIDLIST pidl = SHBrowseForFolderA(&bi);
    if (!pidl) return;
    char path[MAX_PATH];
    SHGetPathFromIDListA(pidl, path);
    CoTaskMemFree(pidl);

    const std::string norm = WorkspaceProbe::NormalizeRoot(path);
    for (const auto& p : m_Paths)
        if (WorkspaceProbe::Lower(p) == WorkspaceProbe::Lower(norm)) { m_PathStatus->Text = "Already in list"; return; }
    m_Paths.push_back(norm);
    WorkspaceProbe::SortRoots(m_Paths);
    RebuildPathList();
    m_PathStatus->Text = "Added: " + norm;
}

inline void BranchesTab::OnRemovePath() {
    if (m_PathSelectedIndex < 0 || m_PathSelectedIndex >= (int)m_Paths.size()) {
        m_PathStatus->Text = "Select a workspace to remove";
        return;
    }
    auto removed = m_Paths[m_PathSelectedIndex];
    m_Paths.erase(m_Paths.begin() + m_PathSelectedIndex);
    m_PathSelectedIndex = -1;
    RebuildPathList();
    m_PathStatus->Text = "Removed: " + removed;
}

inline void BranchesTab::OnAutoDetect() {
    int added = 0;
    for (const auto& found : WorkspaceProbe::AutoDiscover()) {
        bool exists = false;
        for (const auto& p : m_Paths)
            if (WorkspaceProbe::Lower(p) == WorkspaceProbe::Lower(found)) { exists = true; break; }
        if (!exists) { m_Paths.push_back(found); added++; }
    }
    WorkspaceProbe::SortRoots(m_Paths);
    RebuildPathList();
    m_PathStatus->Text = "Auto-detected " + std::to_string(added) + " new workspace(s)";
}

inline void BranchesTab::SavePaths() {
    // workspaces.json (bare JSON array). paths.json is left untouched so the
    // legacy C# tool keeps reading the same Client_proj paths.
    WorkspaceProbe::SaveConfigured(m_Paths);
}

inline void BranchesTab::LoadPaths() {
    m_Paths = WorkspaceProbe::Roots();
}

inline void BranchesTab::RebuildPathList() {
    std::vector<std::string> display = m_Paths;
    if (display.empty()) display.push_back("(no workspace roots configured)");
    m_PathDataSource->SetItems(display);
}

// ---- Right-click context menu via Win32 TrackPopupMenu ----

inline void BranchesTab::OnBranchRightClick(int32_t index, const ZSlate::Vector2& screenPos) {
    if (index < 0 || index >= (int32_t)m_FilteredItems.size()) return;

    HWND hWnd = GetActiveWindow();
    // SVN and Git actions in one menu, each targeting the right half of the row.
    std::vector<std::pair<std::string, int>> items = {
        {"Open WorkSpace In Cursor",  40},
        {"Open WorkSpace In VSCode", 41},
        {"Open Project In Cursor",   42},
        {"Open Project In VSCode",   43},
        {"Open Engine In Cursor",    44},
        {"Open Engine In VSCode",    45},
        {"-",                         0},
        {"Open WorkSpace In Explorer", 49},
        {"Open Project In Explorer",   50},
        {"Open Engine In Explorer",    51},
        {"-",                         0},
        {"SVN Update",            4},
        {"SVN Update to Revision...", 20},
        {"SVN Commit",           21},
        {"SVN Switch",           22},
        {"SVN Merge",            23},
        {"SVN Show Log",          5},
        {"SVN Revert",           24},
        {"SVN Cleanup",          25},
        {"Create CodeReview",    16},
        {"-",                     0},
        {"Git Fetch",            30},
        {"Git Pull",             31},
        {"Git Push",             32},
        {"Git Status",           33},
        {"Git Log",              34},
        {"UGit Log",             35},
        {"Open in UGit",         36},
        {"-",                     0},
        {"Open DataBin",         13},
        {"Open Unity",           10},
        {"Open PerfTools",       15},
        {"Kill Unity",           11},
        {"-",                     0},
        {"Copy Workspace Path",   6},
        {"Copy Project Path",    37},
        {"Copy Engine Path",     38},
        {"Copy SVN Branch",      52},
        {"Copy Git Branch",      53},
        {"Manage Workspaces...",  7},
    };

    int cmd = ShowContextMenu(hWnd, (int)screenPos.x, (int)screenPos.y, items);
    const auto& item = m_FilteredItems[index];
    const std::string project = item.ProjectPath.empty() ? item.Root : item.ProjectPath;

    switch (cmd) {
    case 40: OpenIdeFor("cursor", item.Root,    "workspace"); break;
    case 41: OpenIdeFor("vscode", item.Root,    "workspace"); break;
    case 42: OpenIdeFor("cursor", project,      "project");   break;
    case 43: OpenIdeFor("vscode", project,      "project");   break;
    case 44:
        if (item.EnginePath.empty()) { m_StatusLabel->Text = "No unity-engine-source in " + item.Root; break; }
        OpenIdeFor("cursor", item.EnginePath, "engine");
        break;
    case 45:
        if (item.EnginePath.empty()) { m_StatusLabel->Text = "No unity-engine-source in " + item.Root; break; }
        OpenIdeFor("vscode", item.EnginePath, "engine");
        break;
    case 13: // Open DataBin
        if (Tools::OpenDataBin(project))
            m_StatusLabel->Text = "Opening DataBin tool: " + project;
        else
            m_StatusLabel->Text = "DataTableConvGUI.exe not found under: " + project;
        break;
    case 10: // Open Unity
        if (Tools::OpenUnityLauncher(project))
            m_StatusLabel->Text = "Launching Unity: " + project;
        else
            m_StatusLabel->Text = "Unity launcher (a_*Unity*Win*.bat) not found in: " + project;
        break;
    case 15: // Open PerfTools
        if (Tools::OpenPerfTools(project))
            m_StatusLabel->Text = "Opening PerfTools: " + project;
        else
            m_StatusLabel->Text = "perftools_gui.exe not found under: " + project;
        break;
    case 11: // Kill Unity
        if (Tools::RunKillUnityScript(project))
            m_StatusLabel->Text = "Running KillUnity.bat";
        else {
            Tools::KillProcess("Unity.exe");
            m_StatusLabel->Text = "KillUnity.bat not found — killed Unity.exe";
        }
        break;
    case 16: // Create CodeReview (shell extension verb)
        {
            std::string error;
            if (Tools::CreateCodeReview(project, &error))
                m_StatusLabel->Text = "Create CodeReview invoked: " + project;
            else
                m_StatusLabel->Text = error.empty() ? ("Create CodeReview not available: " + project)
                                                    : ("Create CodeReview failed: " + error);
        }
        break;
    case 7: // Manage Workspaces
        OnManagePaths();
        break;
    case 4: // SVN Update
        if (Tools::RunTortoiseVerb(project, "update")) {
            m_StatusLabel->Text = "SVN Update: " + project;
            RefreshAsync();
        } else {
            m_StatusLabel->Text = "SVN Update failed — working copy or svn.exe / TortoiseSVN missing: " + project;
        }
        break;
    case 20: // SVN Update to Revision
        {
            ShowFieldsDialog("SVN Update to Revision", {
                { "Revision (positive number, or HEAD / BASE / PREV / COMMITTED)", "HEAD", false, 380.0f, 0.0f },
            }, [this, project](const std::vector<std::string>& values) {
                const std::string revision = values.empty() ? "" : values[0];
                if (!Tools::IsValidSvnRevision(revision)) {
                    m_StatusLabel->Text = "Invalid revision: " + revision;
                    return;
                }
                if (Tools::RunTortoiseVerb(project, "update", "/rev:" + revision, "update -r " + revision)) {
                    m_StatusLabel->Text = "SVN Update to " + revision + ": " + project;
                    RefreshAsync();
                } else {
                    m_StatusLabel->Text = "SVN Update to " + revision + " failed: " + project;
                }
            });
        }
        break;
    case 21: // SVN Commit
        Tools::OpenTortoiseProc("commit", project);
        m_StatusLabel->Text = "Commit dialog for: " + item.ProjBranch;
        break;
    case 22: Tools::OpenTortoiseProc("switch", project); break;
    case 23: Tools::OpenTortoiseProc("merge", project);  break;
    case 5:  // SVN Show Log
        Tools::OpenTortoiseLog(project);
        m_StatusLabel->Text = "Showing log for: " + item.ProjBranch;
        break;
    case 24: Tools::OpenTortoiseProc("revert", project); break;
    case 25: // SVN Cleanup
        if (Tools::RunTortoiseVerb(project, "cleanup")) {
            m_StatusLabel->Text = "SVN Cleanup: " + project;
            RefreshAsync();
        } else {
            m_StatusLabel->Text = "SVN Cleanup failed — working copy or svn.exe / TortoiseSVN missing: " + project;
        }
        break;
    case 30: RunGitCommand(item, "fetch --all --prune"); break;
    case 31: RunGitCommand(item, "pull --ff-only");      break;
    case 32: RunGitCommand(item, "push");                break;
    case 33: RunGitCommand(item, "status");              break;
    case 34: RunGitCommand(item, "log --oneline --decorate -20"); break;
    case 35: OpenUgit(item, "show-repo-log");            break;
    case 36: OpenUgit(item, "open");                     break;
    case 49: OpenFolderWithStatus(item.Root, "Opened workspace"); break;
    case 50: OpenFolderWithStatus(project,   "Opened project");   break;
    case 51: // Explorer on the engine repo (same target as UGit)
        if (item.EnginePath.empty()) { m_StatusLabel->Text = "No unity-engine-source in " + item.Root; break; }
        OpenFolderWithStatus(item.EnginePath, "Opened engine");
        break;
    case 6:  // Copy workspace path
        CopyTextToClipboard(item.Root);
        m_StatusLabel->Text = "Copied: " + item.Root;
        break;
    case 37: // Copy project path
        CopyTextToClipboard(item.ProjectPath);
        m_StatusLabel->Text = "Copied: " + item.ProjectPath;
        break;
    case 38: // Copy engine path
        CopyTextToClipboard(item.EnginePath);
        m_StatusLabel->Text = "Copied: " + item.EnginePath;
        break;
    case 52: // Copy SVN branch of the project working copy
        CopyTextToClipboard(item.ProjBranch);
        m_StatusLabel->Text = "Copied SVN branch: " + item.ProjBranch;
        break;
    case 53: // Copy Git branch of the engine repo
        CopyTextToClipboard(item.EngineBranch);
        m_StatusLabel->Text = "Copied Git branch: " + item.EngineBranch;
        break;
    }
}

inline void BranchesTab::OnRowDoubleClick(int32_t index) {
    if (index < 0 || index >= (int32_t)m_FilteredItems.size()) return;
    const std::string path = m_FilteredItems[index].Root;
    OpenFolderWithStatus(path, "Opened");
}

inline void BranchesTab::SaveGridLayout() {
    auto header = m_BranchTable->GetHeaderRow();
    if (!header) return;

    std::vector<std::pair<std::string, float>> columns;
    columns.reserve(header->Columns.size());
    for (const auto& column : header->Columns)
        columns.emplace_back(column.Label, column.Width);

    GridLayout::Save("WorkspacesTab", columns);
    m_StatusLabel->Text = "Column layout saved";
}

inline void BranchesTab::OnPathRightClick(int32_t index, const ZSlate::Vector2& screenPos) {
    if (index < 0 || index >= (int32_t)m_Paths.size()) return;

    HWND hWnd = GetActiveWindow();
    std::vector<std::pair<std::string, int>> items = {
        {"Open in Explorer",  1},
        {"Open in Terminal",  2},
        {"-",                 0},
        {"Remove",            3},
    };

    int cmd = ShowContextMenu(hWnd, (int)screenPos.x, (int)screenPos.y, items);
    const std::string& path = m_Paths[index];

    switch (cmd) {
    case 1: Tools::OpenExplorer(path); break;
    case 2: BOpenInTerminal(path);     break;
    case 3: OnRemovePath();            break;
    }
}

} // namespace ClientProj
