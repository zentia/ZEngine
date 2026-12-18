// ============================================================================
// EditorScriptWindowTests -- headless "上机" of runtime script EditorWindows
// ============================================================================
//
// #1 Editor 扩展面, first slice.  Before this the editor window table was a
// compile-time const C++ array; an editor script could only push text into the
// ONE built-in "Script Panel".  EditorScriptWindowRegistry adds a runtime
// table, EditorUI mounts/unmounts real dockable panels, and editor TypeScript
// reaches it through EditorScriptPanel.RegisterWindow(...).
//
// This executable proves the chain WITHOUT a GPU, window or editor VM:
//
//   * registration / reserved titles / idempotency / host Mount+Unmount,
//     against the REAL EditorScriptWindowRegistry.cpp (not a mock);
//   * the window's widget tree comes from ScriptWindowContent.h, the SAME
//     header ZSlateScriptPanelWindow.cpp builds its panel from;
//   * that tree is laid out and painted through the real SWidget::Paint()
//     into FSlateRecordingRenderer, and real press/release gestures are
//     injected with SlateInputRouter so SButton::OnMouseButtonUp decides
//     whether the injected action fires.
//
// Exit code is the verdict (0 pass / 1 fail).  Every check emits
// "CHECK <name> PASS|FAIL" for scripts/verify_editor_script_window_e2e.py.
// ============================================================================

#include "Editor/Scripting/EditorScriptWindowRegistry.h"
#include "Editor/EditorWindow/ZSlateScriptPanelWindow/ScriptWindowContent.h"

#include "ZSlate/Application/SlateInput.h"
#include "ZSlate/Core/SlatePaint.h"
#include "ZSlate/Testing/SlateRecordingRenderer.h"

#include <cstddef>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

using namespace EditorScriptWindowRegistry;
using ZSlateScriptWindowContent::Snapshot;

namespace
{
int g_checks = 0;
int g_failures = 0;

void Check(bool ok, const std::string& name)
{
    ++g_checks;
    if (!ok)
        ++g_failures;
    std::cout << "CHECK " << name << " " << (ok ? "PASS" : "FAIL") << "\n";
}

struct HostLog
{
    std::vector<std::string> mounts;
    std::vector<std::string> unmounts;

    void Install()
    {
        SetHost([this](HostAction action, const std::string& title) {
            if (action == HostAction::Mount)
                mounts.push_back(title);
            else
                unmounts.push_back(title);
        });
    }
};

void ResetRegistry()
{
    ClearHost();
    Clear();  // no host attached, so no Unmount deliveries
    SetReservedTitles({"Inspector", "Scene", "Script Panel"});
}

EditorScriptHooks::Callback Callback(const char* module, const char* function)
{
    EditorScriptHooks::Callback cb;
    cb.module = module;
    cb.function = function;
    return cb;
}

// ---------------------------------------------------------------------------
// Widget harness: build the product's tree, paint it, inject clicks.
// ---------------------------------------------------------------------------
struct Frame
{
    std::shared_ptr<ZSlate::SVerticalBox> root;
    ZSlate::FSlateRecordingRenderer recorder;
    ZSlate::SlateInputRouter router;
    std::vector<std::string> fired;

    void Paint(const std::string& window_title)
    {
        Snapshot snapshot;
        snapshot.lines = GetLines(window_title);
        for (const Button& button : GetButtons(window_title))
            snapshot.button_labels.push_back(button.label);

        auto action = [this](const std::string& label) { fired.push_back(label); };
        root = ZSlateScriptWindowContent::Build(snapshot, 1.0f, action);
        // SlateApplication does this bottom-up pass before Paint(). Without it
        // SBoxPanel::ArrangeChildren sees zero desired sizes and every rect
        // collapses -- the classic "painted but not clickable" false green.
        root->CacheDesiredSize();
        ZSlate::FPaintContext ctx;
        ctx.Renderer = &recorder;
        recorder.Reset();
        root->Paint(ctx, ZSlate::FGeometry(ZSlate::Vector2(0.0f, 0.0f), ZSlate::Vector2(900.0f, 600.0f)));
        router.Reset();
    }
};

const ZSlate::FSlateRecordedText* FindText(const Frame& f, const std::string& exact)
{
    for (const ZSlate::FSlateRecordedText& t : f.recorder.Texts)
        if (t.Text == exact)
            return &t;
    return nullptr;
}

ZSlate::Vector2 Center(const ZSlate::UIRect& r)
{
    return ZSlate::Vector2(r.x + r.w * 0.5f, r.y + r.h * 0.5f);
}

void Click(Frame& f, const ZSlate::Vector2& p)
{
    f.router.ProcessMouse(f.root, p, true, true, 0.0f);
    f.router.ProcessMouse(f.root, p, true, false, 0.0f);
}

bool QuadContains(const Frame& f, const ZSlate::Vector2& p)
{
    for (const ZSlate::UIRect& q : f.recorder.Quads)
        if (q.Contains(p.x, p.y))
            return true;
    return false;
}

// ---------------------------------------------------------------------------
// A. Registration semantics
// ---------------------------------------------------------------------------
void ScenarioRegistration()
{
    ResetRegistry();
    HostLog host;
    host.Install();

    Check(Register("Script Tools", false), "register/valid_title_accepted");
    Check(GetCount() == 1 && Has("Script Tools") && GetTitleAt(0) == "Script Tools",
          "register/count_and_order");
    Check(host.mounts.size() == 1 && host.mounts[0] == "Script Tools", "register/host_mount_delivered");
    const Entry* entry = Find("Script Tools");
    Check(entry != nullptr && entry->window_id == 1 && !entry->default_open && entry->hosted,
          "register/entry_fields");

    Check(!Register("Inspector", true) && GetCount() == 1, "register/reserved_builtin_rejected");
    Check(!Register("", true) && GetCount() == 1, "register/empty_title_rejected");

    Check(SetLines("Script Tools", {"keep me"}), "register/seed_content");
    // Idempotent re-registration: no second window, no second Mount, content kept.
    Check(Register("Script Tools", true), "register/reregister_accepted");
    Check(GetCount() == 1 && host.mounts.size() == 1, "register/reregister_no_duplicate");
    entry = Find("Script Tools");
    Check(entry != nullptr && entry->default_open && entry->lines.size() == 1 &&
              entry->lines[0] == "keep me",
          "register/reregister_refreshes_flag_keeps_content");

    Check(Register("Second Tool", true) && GetCount() == 2, "register/second_window");
    Check(GetTitleAt(0) == "Script Tools" && GetTitleAt(1) == "Second Tool",
          "register/order_is_registration_order");
    Check(Find("Second Tool")->window_id == 2, "register/window_ids_stable");
    Check(GetTitleAt(99).empty() && !Has("No Such Window"), "register/out_of_range_and_missing");

    Check(Unregister("Second Tool") && GetCount() == 1, "unregister/existing_removed");
    Check(host.unmounts.size() == 1 && host.unmounts[0] == "Second Tool",
          "unregister/host_unmount_delivered");
    Check(!Has("Second Tool") && !Unregister("Second Tool"), "unregister/missing_is_false");
    Check(GetLines("Second Tool").empty() && FindButton("Second Tool", "Ping") == nullptr,
          "unregister/content_is_gone");
}

// ---------------------------------------------------------------------------
// B. Per-window content isolation + mutation
// ---------------------------------------------------------------------------
void ScenarioContent()
{
    ResetRegistry();
    HostLog host;
    host.Install();
    Register("A", true);
    Register("B", true);

    Check(SetLines("A", {"alpha", "beta"}), "content/set_lines_ok");
    Check(GetLines("A").size() == 2 && GetLines("A")[0] == "alpha", "content/lines_read_back");
    Check(GetLines("B").empty(), "content/windows_are_isolated");
    Check(!SetLines("No Such Window", {"x"}), "content/set_lines_unknown_window_false");

    Check(AddButton("A", "Ping", Callback("Bootstrap", "OnPing")), "content/add_button_ok");
    Check(AddButton("A", "Ping", Callback("Bootstrap", "OnPing2")), "content/replace_button_ok");
    Check(GetButtons("A").size() == 1, "content/same_label_replaces_not_stacks");
    const Button* ping = FindButton("A", "Ping");
    Check(ping != nullptr && ping->callback.module == "Bootstrap" && ping->callback.function == "OnPing2",
          "content/replaced_callback_is_latest");
    Check(!AddButton("A", "", Callback("Bootstrap", "OnPing")), "content/empty_label_rejected");
    Check(!AddButton("A", "Bad", Callback("", "")), "content/invalid_callback_rejected");
    Check(FindButton("B", "Ping") == nullptr && FindButton("A", "Nope") == nullptr,
          "content/find_button_scoped_by_window_and_label");

    const std::uint64_t revision = GetRevision("A");
    Check(revision >= 3, "content/revision_tracks_mutations");
    Check(ClearButtons("A") == 1 && GetButtons("A").empty(), "content/clear_buttons");
    Check(GetRevision("A") > revision, "content/revision_bumped_by_clear_buttons");
    Check(SetLines("A", {"again"}) && ClearContent("A"), "content/clear_content");
    Check(GetLines("A").empty() && GetButtons("A").empty(), "content/clear_content_empties_both");
    Check(GetRevision("No Such Window") == 0, "content/unknown_revision_is_zero");
}

// ---------------------------------------------------------------------------
// C. Late host: MountPending + Clear
// ---------------------------------------------------------------------------
void ScenarioMountPending()
{
    ResetRegistry();  // ClearHost + Clear
    Check(Register("Early A", true) && Register("Early B", false), "late/register_without_host");
    const Entry* a = Find("Early A");
    Check(a != nullptr && !a->hosted, "late/rows_not_hosted_without_host");

    HostLog host;
    host.Install();
    Check(MountPending() == 2, "late/pending_rows_mounted");
    Check(host.mounts.size() == 2 && host.mounts[0] == "Early A" && host.mounts[1] == "Early B",
          "late/mount_order_is_registration_order");
    Check(MountPending() == 0, "late/mount_pending_is_idempotent");
    Check(Find("Early A")->hosted && Find("Early B")->hosted, "late/hosted_flag_set");

    Clear();
    Check(GetCount() == 0, "late/clear_removes_all");
    Check(host.unmounts.size() == 2, "late/clear_delivers_unmounts");
}

// ---------------------------------------------------------------------------
// D. Real paint + real mouse injection
// ---------------------------------------------------------------------------
void ScenarioPaintAndClick()
{
    ResetRegistry();
    Register("Tool A", true);
    SetLines("Tool A", {"alpha line", "beta line"});
    AddButton("Tool A", "Ping", Callback("Bootstrap", "OnPing"));
    AddButton("Tool A", "Pong", Callback("Bootstrap", "OnPong"));

    Frame frame;
    frame.Paint("Tool A");
    Check(frame.recorder.HasText("alpha line") && frame.recorder.HasText("beta line"),
          "paint/lines_drawn");
    Check(FindText(frame, "Ping") != nullptr && FindText(frame, "Pong") != nullptr,
          "paint/button_labels_drawn");
    Check(!frame.recorder.HasText("Nothing pushed yet"), "paint/no_placeholder_when_content_exists");
    Check(frame.recorder.Quads.size() >= 2, "paint/button_background_quads_drawn");
    Check(frame.recorder.IsClipBalanced(), "paint/clip_balanced");
    bool sized = !frame.recorder.Texts.empty();
    for (const ZSlate::FSlateRecordedText& t : frame.recorder.Texts)
        if (t.Rect.w <= 0.0f || t.Rect.h <= 0.0f)
            sized = false;
    Check(sized, "paint/all_text_rects_laid_out");

    const ZSlate::FSlateRecordedText* ping = FindText(frame, "Ping");
    const ZSlate::FSlateRecordedText* pong = FindText(frame, "Pong");
    Check(ping != nullptr && pong != nullptr && QuadContains(frame, Center(ping->Rect)) &&
              QuadContains(frame, Center(pong->Rect)),
          "paint/button_labels_hit_button_quads");

    if (ping)
        Click(frame, Center(ping->Rect));
    Check(frame.fired.size() == 1 && frame.fired[0] == "Ping", "click/ping_fires_correct_action");
    if (pong)
        Click(frame, Center(pong->Rect));
    Check(frame.fired.size() == 2 && frame.fired[1] == "Pong", "click/pong_fires_correct_action");

    const ZSlate::FSlateRecordedText* line = FindText(frame, "alpha line");
    if (line)
        Click(frame, Center(line->Rect));
    Check(frame.fired.size() == 2, "click/line_click_fires_nothing");
    Click(frame, ZSlate::Vector2(2000.0f, 2000.0f));
    Check(frame.fired.size() == 2, "click/offscreen_fires_nothing");

    // State change: clearing content rebuilds the tree, buttons disappear and
    // their old screen coordinates become inert (mirrors revision-driven
    // RebuildContent in ZSlateScriptPanelWindow::OnGUI).
    ClearContent("Tool A");
    Frame rebuilt;
    rebuilt.Paint("Tool A");
    Check(rebuilt.recorder.HasText("Nothing pushed yet"), "rebuild/placeholder_after_clear");
    Check(FindText(rebuilt, "Ping") == nullptr && FindText(rebuilt, "Pong") == nullptr,
          "rebuild/buttons_gone");
    Check(rebuilt.recorder.Quads.empty(), "rebuild/no_button_quads");
    if (ping)
        Click(rebuilt, Center(ping->Rect));
    Check(rebuilt.fired.empty(), "rebuild/old_button_position_is_inert");
    Check(rebuilt.recorder.IsClipBalanced(), "rebuild/clip_balanced");
}

// ---------------------------------------------------------------------------
// E. Empty window still shows the actionable placeholder
// ---------------------------------------------------------------------------
void ScenarioEmptyWindow()
{
    ResetRegistry();
    Register("Empty Tool", false);
    Frame frame;
    frame.Paint("Empty Tool");
    Check(frame.recorder.HasText("Nothing pushed yet"), "empty/placeholder_drawn");
    Check(frame.recorder.Quads.empty(), "empty/no_button_quads");
    const ZSlate::FSlateRecordedText* hint = nullptr;
    for (const ZSlate::FSlateRecordedText& t : frame.recorder.Texts)
        if (t.Text.find("Nothing pushed yet") != std::string::npos)
            hint = &t;
    if (hint)
        Click(frame, Center(hint->Rect));
    Check(frame.fired.empty(), "empty/placeholder_click_fires_nothing");
    Check(frame.recorder.IsClipBalanced(), "empty/clip_balanced");
}
}  // namespace

int main()
{
    ScenarioRegistration();
    ScenarioContent();
    ScenarioMountPending();
    ScenarioPaintAndClick();
    ScenarioEmptyWindow();

    std::cout << "RESULT checks=" << g_checks << " failures=" << g_failures << "\n";
    return g_failures == 0 ? 0 : 1;
}
