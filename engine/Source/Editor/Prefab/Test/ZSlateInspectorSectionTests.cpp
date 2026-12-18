// ============================================================================
// ZSlateInspectorSectionTests -- headless "上机" of the Prefab Inspector UI
// ============================================================================
//
// doc/PrefabSystem_Design.md §8 / :518 used to say the ZSlate Prefab buttons,
// the can_apply gate and the blue override labels had only ever been checked
// with -fsyntax-only.  This closes that gap WITHOUT a GPU, a window or a human:
//
//   * the widget tree comes from PrefabOverrideSection.h, the very same header
//     ZSlateInspectorWindow.cpp builds its section from (not a copy);
//   * it is laid out and painted through the real SWidget::Paint() into
//     FSlateRecordingRenderer, a CPU-only ISlateRenderer that records every
//     quad / text draw the production backend would receive;
//   * real press + release gestures are injected through SlateInputRouter,
//     so SButton::OnMouseButtonDown / OnMouseButtonUp / m_CachedGeometry
//     hit-testing decide whether OnClicked fires -- not a direct call.
//
// A screenshot is NOT an acceptable substitute: the editor's DXGI flip-model
// swapchain gives GDI (PrintWindow) a blank surface, so a capture proves
// nothing.  See ZSlate/Testing/SlateRecordingRenderer.h.
//
// Exit code is the verdict: 0 = all checks passed, 1 = at least one failed.
// Every check emits "CHECK <name> PASS|FAIL" for scripts/verify_zslate_inspector_e2e.py.
// ============================================================================

#include "Editor/EditorWindow/ZSlateInspectorWindow/PrefabOverrideSection.h"

#include "ZSlate/Application/SlateInput.h"
#include "ZSlate/Core/SlatePaint.h"
#include "ZSlate/Testing/SlateRecordingRenderer.h"

#include <cstddef>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

using ZSlateInspectorPrefab::PrefabOverrideSectionActions;
using ZSlateInspectorPrefab::PrefabOverrideSectionParams;
using ZSlateInspectorPrefab::PrefabOverrideSectionStats;
using PrefabOverrideModel::OverrideRow;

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

// ---------------------------------------------------------------------------
// Fake model: records which action the UI actually invoked and lets Apply All
// mutate the override list, exactly as PrefabOverrideModel::ApplyAll would.
// ---------------------------------------------------------------------------
struct FakeModel
{
    std::vector<OverrideRow> rows;
    int revert_all_calls = 0;
    int apply_all_calls = 0;
    std::vector<std::string> revert_structural;
    std::vector<std::string> revert_field;
    std::vector<std::string> apply_field;
    bool force_rebuild = false;
    bool apply_all_clears_rows = false;

    PrefabOverrideSectionActions Actions()
    {
        PrefabOverrideSectionActions a;
        a.revert_all = [this]() { ++revert_all_calls; force_rebuild = true; };
        a.apply_all = [this]() {
            ++apply_all_calls;
            force_rebuild = true;
            if (apply_all_clears_rows)
                rows.clear();  // Apply writes the overrides into the source
        };
        a.revert_structural_row = [this](const OverrideRow& row) {
            revert_structural.push_back(row.label.c_str());
            force_rebuild = true;
        };
        a.revert_field = [this](const PPtr<Object>& target, const eastl::string& path) {
            revert_field.push_back(std::to_string(target.GetInstanceID()) + ":" + path.c_str());
            force_rebuild = true;
        };
        a.apply_field = [this](const PPtr<Object>& target, const eastl::string& path) {
            apply_field.push_back(std::to_string(target.GetInstanceID()) + ":" + path.c_str());
            force_rebuild = true;
        };
        return a;
    }

    bool Idle() const
    {
        return revert_all_calls == 0 && apply_all_calls == 0 && revert_structural.empty() &&
               revert_field.empty() && apply_field.empty();
    }

    bool IdleExceptRevertAll() const
    {
        return apply_all_calls == 0 && revert_structural.empty() && revert_field.empty() && apply_field.empty();
    }
};

OverrideRow PropertyRow(const char* label, const char* path, int32_t id, bool can_apply = true)
{
    OverrideRow r;
    r.kind = OverrideRow::Kind::Property;
    r.label = label;
    r.property_path = path;
    r.target = PPtr<Object>(id);
    r.can_apply = can_apply;
    return r;
}

OverrideRow StructuralRow(OverrideRow::Kind kind, const char* label)
{
    OverrideRow r;
    r.kind = kind;
    r.label = label;
    r.can_apply = false;  // a plain prefab has no structural Apply yet
    return r;
}

// ---------------------------------------------------------------------------
// One painted frame of the real section + the input router that drives it.
// ---------------------------------------------------------------------------
struct Frame
{
    std::shared_ptr<ZSlate::SVerticalBox> root;
    ZSlate::FSlateRecordingRenderer recorder;
    ZSlate::SlateInputRouter router;
    PrefabOverrideSectionStats stats;

    void Paint(const PrefabOverrideSectionParams& params)
    {
        root = std::make_shared<ZSlate::SVerticalBox>();
        stats = ZSlateInspectorPrefab::AppendPrefabOverrideSection(root, params);
        // SlateApplication does this bottom-up pass before Paint(); without it
        // SBoxPanel::ArrangeChildren sees zero desired sizes and every rect
        // collapses (the classic "painted but not laid out" false green).
        root->CacheDesiredSize();
        ZSlate::FPaintContext ctx;
        ctx.Renderer = &recorder;
        recorder.Reset();
        root->Paint(ctx, ZSlate::FGeometry(ZSlate::Vector2(0.0f, 0.0f), ZSlate::Vector2(900.0f, 600.0f)));
        router.Reset();
    }
};

template <typename Fn>
void WithFrame(const PrefabOverrideSectionParams& params, Fn&& fn)
{
    Frame frame;
    frame.Paint(params);
    fn(frame);
}

std::size_t CountText(const Frame& f, const std::string& exact)
{
    std::size_t n = 0;
    for (const ZSlate::FSlateRecordedText& t : f.recorder.Texts)
        if (t.Text == exact)
            ++n;
    return n;
}

const ZSlate::FSlateRecordedText* FindText(const Frame& f, const std::string& exact, std::size_t nth = 0)
{
    std::size_t seen = 0;
    for (const ZSlate::FSlateRecordedText& t : f.recorder.Texts)
    {
        if (t.Text == exact)
        {
            if (seen == nth)
                return &t;
            ++seen;
        }
    }
    return nullptr;
}

const ZSlate::FSlateRecordedText* FindTextContaining(const Frame& f, const std::string& needle)
{
    for (const ZSlate::FSlateRecordedText& t : f.recorder.Texts)
        if (t.Text.find(needle) != std::string::npos)
            return &t;
    return nullptr;
}

ZSlate::Vector2 Center(const ZSlate::UIRect& r)
{
    return ZSlate::Vector2(r.x + r.w * 0.5f, r.y + r.h * 0.5f);
}

// A real click = press + release at the same screen position.  OnClicked only
// fires if the release lands back over the button's cached geometry.
void Click(Frame& f, const ZSlate::Vector2& p)
{
    f.router.ProcessMouse(f.root, p, true, true, 0.0f);
    f.router.ProcessMouse(f.root, p, true, false, 0.0f);
}

void ClickText(Frame& f, const ZSlate::FSlateRecordedText& t)
{
    Click(f, Center(t.Rect));
}

bool QuadContains(const Frame& f, const ZSlate::Vector2& p)
{
    for (const ZSlate::UIRect& q : f.recorder.Quads)
        if (q.Contains(p.x, p.y))
            return true;
    return false;
}

PrefabOverrideSectionParams Params(FakeModel& model, const std::string& source = "Cube.prefab")
{
    PrefabOverrideSectionParams p;
    p.rows = model.rows;
    p.source_label = source;
    p.actions = model.Actions();
    return p;
}

// ---------------------------------------------------------------------------
// Scenario 1 -- no overrides: the header is painted but no button exists.
// ---------------------------------------------------------------------------
void ScenarioEmpty()
{
    FakeModel model;
    WithFrame(Params(model), [&](Frame& f) {
        Check(f.stats.override_rows == 0 && f.stats.buttons == 0 && !f.stats.revert_all_shown &&
                  !f.stats.apply_all_shown,
              "empty/stats_no_buttons");
        Check(f.recorder.HasText("Prefab  Cube.prefab") && f.recorder.HasText("0 overrides"),
              "empty/header_painted");
        Check(!f.recorder.HasText("Apply All") && !f.recorder.HasText("Revert All"),
              "empty/no_header_button_text");
        Check(CountText(f, "Apply") == 0 && CountText(f, "Revert") == 0, "empty/no_row_button_text");
        Check(f.recorder.Quads.empty(), "empty/no_button_background_quads");
        Check(f.recorder.IsClipBalanced(), "empty/clip_balanced");
    });
}

// ---------------------------------------------------------------------------
// Scenario 2 -- two property overrides: full button set, real clicks.
// ---------------------------------------------------------------------------
FakeModel MakePropertyModel()
{
    FakeModel m;
    m.rows.push_back(PropertyRow("Cube / Transform", "m_LocalPosition.x", 101));
    m.rows.push_back(PropertyRow("Cube / MeshRenderer", "m_Enabled", 102));
    return m;
}

void ScenarioPropertyPaint()
{
    FakeModel model = MakePropertyModel();
    WithFrame(Params(model), [&](Frame& f) {
        Check(f.stats.override_rows == 2 && f.stats.property_rows == 2 && f.stats.structural_rows == 0 &&
                  f.stats.buttons == 6 && f.stats.any_applicable,
              "property/stats_six_buttons");
        Check(f.stats.apply_all_shown && f.stats.revert_all_shown, "property/apply_all_revert_all_shown");
        Check(f.recorder.HasText("2 overrides"), "property/override_counter_painted");
        Check(f.recorder.HasText("m_LocalPosition.x") && f.recorder.HasText("m_Enabled"),
              "property/row_paths_painted");
        Check(CountText(f, "Revert") == 2 && CountText(f, "Apply") == 2, "property/per_row_buttons_painted");
        Check(f.recorder.HasText("Apply All") && f.recorder.HasText("Revert All"),
              "property/header_buttons_painted");
        Check(f.recorder.Quads.size() >= 6, "property/button_background_quads_drawn");
        Check(!f.recorder.Texts.empty(), "property/text_draws_recorded");
        bool all_rects_sized = true;
        for (const ZSlate::FSlateRecordedText& t : f.recorder.Texts)
            if (t.Rect.w <= 0.0f || t.Rect.h <= 0.0f)
                all_rects_sized = false;
        Check(all_rects_sized, "property/all_text_rects_laid_out");

        // Every button label must sit inside a real button background quad:
        // "被画出来" is a geometric claim, not just a string in the log.
        bool every_button_has_quad = true;
        for (const char* label : {"Apply All", "Revert All", "Apply", "Revert"})
        {
            const ZSlate::FSlateRecordedText* t = FindText(f, label);
            if (t == nullptr || !QuadContains(f, Center(t->Rect)))
                every_button_has_quad = false;
        }
        Check(every_button_has_quad, "property/button_labels_hit_button_quads");
        Check(f.recorder.IsClipBalanced(), "property/clip_balanced");
    });
}

void ScenarioPropertyClicks()
{
    {
        FakeModel model = MakePropertyModel();
        WithFrame(Params(model), [&](Frame& f) {
            const ZSlate::FSlateRecordedText* t = FindText(f, "Apply All");
            Check(t != nullptr, "click/apply_all_target_exists");
            if (t)
                ClickText(f, *t);
            Check(model.apply_all_calls == 1 && model.revert_all_calls == 0 && model.apply_field.empty() &&
                      model.revert_field.empty(),
                  "click/apply_all_fires_only_apply_all");
            Check(model.force_rebuild, "click/apply_all_requests_rebuild");
        });
    }
    {
        FakeModel model = MakePropertyModel();
        WithFrame(Params(model), [&](Frame& f) {
            const ZSlate::FSlateRecordedText* t = FindText(f, "Revert All");
            Check(t != nullptr, "click/revert_all_target_exists");
            if (t)
                ClickText(f, *t);
            Check(model.revert_all_calls == 1 && model.apply_all_calls == 0 && model.IdleExceptRevertAll(),
                  "click/revert_all_fires_only_revert_all");
        });
    }
    {
        FakeModel model = MakePropertyModel();
        WithFrame(Params(model), [&](Frame& f) {
            const ZSlate::FSlateRecordedText* t = FindText(f, "Apply", 0);
            Check(t != nullptr, "click/row_apply_target_exists");
            if (t)
                ClickText(f, *t);
            Check(model.apply_field.size() == 1 && model.apply_field[0] == "101:m_LocalPosition.x" &&
                      model.apply_all_calls == 0,
                  "click/row_apply_forwards_first_row_target_and_path");
        });
    }
    {
        FakeModel model = MakePropertyModel();
        WithFrame(Params(model), [&](Frame& f) {
            const ZSlate::FSlateRecordedText* t = FindText(f, "Apply", 1);
            Check(t != nullptr, "click/second_row_apply_target_exists");
            if (t)
                ClickText(f, *t);
            Check(model.apply_field.size() == 1 && model.apply_field[0] == "102:m_Enabled",
                  "click/row_apply_forwards_second_row_target_and_path");
        });
    }
    {
        FakeModel model = MakePropertyModel();
        WithFrame(Params(model), [&](Frame& f) {
            const ZSlate::FSlateRecordedText* t = FindText(f, "Revert", 0);
            Check(t != nullptr, "click/row_revert_target_exists");
            if (t)
                ClickText(f, *t);
            Check(model.revert_field.size() == 1 && model.revert_field[0] == "101:m_LocalPosition.x" &&
                      model.apply_field.empty() && model.revert_structural.empty(),
                  "click/row_revert_forwards_field_path");
        });
    }
    {
        FakeModel model = MakePropertyModel();
        WithFrame(Params(model), [&](Frame& f) {
            const ZSlate::FSlateRecordedText* t = FindTextContaining(f, "m_LocalPosition.x");
            Check(t != nullptr, "click/label_target_exists");
            if (t)
                ClickText(f, *t);
            Check(model.Idle(), "click/label_click_fires_nothing");
        });
    }
    {
        FakeModel model = MakePropertyModel();
        WithFrame(Params(model), [&](Frame& f) {
            Click(f, ZSlate::Vector2(2000.0f, 2000.0f));  // outside the painted root
            Check(model.Idle(), "click/offscreen_click_fires_nothing");
        });
    }
}

// ---------------------------------------------------------------------------
// Scenario 3 -- plain prefab with structural overrides only.  This is the
// exact §8 / :518 gap: Apply All must be hidden, and the row's Revert must
// go through the STRUCTURAL action (not the field action).
// ---------------------------------------------------------------------------
FakeModel MakeStructuralModel()
{
    FakeModel m;
    m.rows.push_back(StructuralRow(OverrideRow::Kind::AddedComponent, "Cube / BoxCollider"));
    m.rows.push_back(StructuralRow(OverrideRow::Kind::RemovedComponent, "Cube / AudioSource"));
    return m;
}

void ScenarioStructural()
{
    FakeModel model = MakeStructuralModel();
    WithFrame(Params(model), [&](Frame& f) {
        Check(!f.stats.any_applicable && !f.stats.apply_all_shown, "structural/apply_all_hidden_in_stats");
        Check(f.stats.structural_rows == 2 && f.stats.property_rows == 0 && f.stats.buttons == 3,
              "structural/three_buttons_total");
        Check(!f.recorder.HasText("Apply All") && CountText(f, "Apply") == 0,
              "structural/no_apply_button_painted");
        Check(f.recorder.HasText("(added component)") && f.recorder.HasText("(removed component)"),
              "structural/row_kind_markers_painted");
        Check(CountText(f, "Revert") == 2 && f.recorder.HasText("Revert All"),
              "structural/revert_only_per_row");
        Check(f.recorder.Quads.size() >= 3, "structural/button_background_quads_drawn");
        Check(f.recorder.IsClipBalanced(), "structural/clip_balanced");
    });
    {
        FakeModel m = MakeStructuralModel();
        WithFrame(Params(m), [&](Frame& f) {
            const ZSlate::FSlateRecordedText* t = FindText(f, "Revert", 0);
            Check(t != nullptr, "structural/first_row_revert_target_exists");
            if (t)
                ClickText(f, *t);
            Check(m.revert_structural.size() == 1 && m.revert_structural[0] == "Cube / BoxCollider" &&
                      m.revert_field.empty() && m.apply_all_calls == 0,
                  "structural/row_revert_uses_structural_action");
        });
    }
    {
        FakeModel m = MakeStructuralModel();
        WithFrame(Params(m), [&](Frame& f) {
            const ZSlate::FSlateRecordedText* t = FindText(f, "Revert", 1);
            Check(t != nullptr, "structural/second_row_revert_target_exists");
            if (t)
                ClickText(f, *t);
            Check(m.revert_structural.size() == 1 && m.revert_structural[0] == "Cube / AudioSource",
                  "structural/second_row_revert_uses_structural_action");
        });
    }
    {
        FakeModel m = MakeStructuralModel();
        WithFrame(Params(m), [&](Frame& f) {
            const ZSlate::FSlateRecordedText* t = FindText(f, "Revert All");
            Check(t != nullptr, "structural/revert_all_target_exists");
            if (t)
                ClickText(f, *t);
            Check(m.revert_all_calls == 1 && m.apply_all_calls == 0,
                  "structural/revert_all_fires_without_apply_all");
        });
    }
}

// ---------------------------------------------------------------------------
// Scenario 4 -- mixed: one applicable property makes Apply All appear even
// though the other row is structural and has no per-row Apply.
// ---------------------------------------------------------------------------
void ScenarioMixed()
{
    FakeModel m;
    m.rows.push_back(PropertyRow("Cube / Transform", "m_LocalScale.y", 103));
    m.rows.push_back(StructuralRow(OverrideRow::Kind::AddedComponent, "Cube / Rigidbody"));
    WithFrame(Params(m), [&](Frame& f) {
        Check(f.stats.any_applicable && f.stats.apply_all_shown && f.recorder.HasText("Apply All"),
              "mixed/apply_all_shown_when_any_row_applicable");
        Check(f.stats.buttons == 5 && f.stats.property_rows == 1 && f.stats.structural_rows == 1,
              "mixed/five_buttons_total");
        Check(CountText(f, "Apply") == 1 && CountText(f, "Revert") == 2,
              "mixed/structural_row_still_has_no_apply");
        Check(f.recorder.IsClipBalanced(), "mixed/clip_balanced");
    });
}

// ---------------------------------------------------------------------------
// Scenario 5 -- "点完状态变了": Apply All mutates the model, the Inspector
// rebuilds (m_ForceRebuild), and the button is actually gone afterwards.
// ---------------------------------------------------------------------------
void ScenarioRebuildAfterApplyAll()
{
    FakeModel model = MakePropertyModel();
    model.apply_all_clears_rows = true;

    ZSlate::UIRect old_apply_rect(0.0f, 0.0f, 0.0f, 0.0f);
    bool had_target = false;
    {
        Frame frame;
        frame.Paint(Params(model));
        const ZSlate::FSlateRecordedText* t = FindText(frame, "Apply All");
        had_target = t != nullptr;
        if (t)
        {
            old_apply_rect = t->Rect;
            ClickText(frame, *t);
        }
    }
    Check(had_target && model.apply_all_calls == 1 && model.rows.empty() && model.force_rebuild,
          "rebuild/apply_all_clears_overrides");

    // Rebuild from the mutated model, exactly like m_ForceRebuild does.
    Frame rebuilt;
    rebuilt.Paint(Params(model));
    Check(rebuilt.stats.buttons == 0 && rebuilt.stats.override_rows == 0, "rebuild/repainted_section_has_no_buttons");
    Check(rebuilt.recorder.HasText("0 overrides") && !rebuilt.recorder.HasText("Apply All"),
          "rebuild/repainted_header_shows_zero_overrides");

    const int before = model.apply_all_calls;
    Click(rebuilt, Center(old_apply_rect));  // old button's screen position is now inert
    Check(model.apply_all_calls == before, "rebuild/old_button_position_is_inert");
    Check(rebuilt.recorder.IsClipBalanced(), "rebuild/clip_balanced");
}
}  // namespace

int main()
{
    ScenarioEmpty();
    ScenarioPropertyPaint();
    ScenarioPropertyClicks();
    ScenarioStructural();
    ScenarioMixed();
    ScenarioRebuildAfterApplyAll();

    std::cout << "RESULT checks=" << g_checks << " failures=" << g_failures << "\n";
    return g_failures == 0 ? 0 : 1;
}
