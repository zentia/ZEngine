#pragma once

// ============================================================================
// PrefabOverrideSection -- the ZSlate Inspector's prefab-override widget tree
// ============================================================================
//
// Shared, header-only builder.  ZSlateInspectorWindow.cpp AND the headless
// ZSlateInspectorSectionTests executable compile *this same* tree-building
// code.  The test paints the tree with FSlateRecordingRenderer (a CPU-only
// ISlateRenderer, no GPU/window/font file) and injects real mouse press /
// release through SlateInputRouter, so "按钮被画出来 / 点得到 / 点完状态变了"
// is checked against the product's widget tree rather than a copy of it.
//
// Why not a screenshot: the editor's DXGI flip-model swapchain hands GDI
// (PrintWindow) a blank surface, so a captured bitmap proves nothing.  The
// recorder sees the exact draw calls the real backend would receive.
//
// Only ACTIONS are injected (PrefabOverrideSectionActions).  Everything that
// decides what the user sees lives here and is therefore covered by the test:
//
//   * the "Prefab  <source>" + "N overrides" header,
//   * row label formatting ("  (added component)" / "(removed component)" /
//     "  <property path>"),
//   * the `can_apply` gate that hides "Apply All" for a plain prefab whose
//     only overrides are structural (doc/PrefabSystem_Design.md §8, :518),
//   * the per-row split: structural rows get Revert only, property rows get
//     Revert + Apply,
//   * the actual SButton::OnClicked wiring.
//
// The editor supplies actions that call PrefabOverrideModel / EditorUndo /
// m_ForceRebuild; the test supplies actions that record calls and mutate a
// fake model.  Do NOT add a second copy of this tree anywhere.
// ============================================================================

#include "Editor/Prefab/PrefabOverrideModel.h"

#include "ZSlate/Widgets/Input/SButton.h"
#include "ZSlate/Widgets/Layout/SBoxPanel.h"
#include "ZSlate/Widgets/Text/STextBlock.h"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace ZSlateInspectorPrefab
{
    // Palette shared with the rest of the Inspector (see the aliases in
    // ZSlateInspectorWindow.cpp's anonymous namespace).  Kept here so a
    // headless build has no dependency on the editor window TU.
    inline const ZSlate::UIColor kLabelColor(0.74f, 0.78f, 0.84f, 1.0f);
    inline const ZSlate::UIColor kValueColor(0.85f, 0.87f, 0.92f, 1.0f);
    inline const ZSlate::UIColor kDimColor(0.50f, 0.52f, 0.58f, 1.0f);
    inline const ZSlate::UIColor kOverrideColor(0.45f, 0.70f, 1.0f, 1.0f);

    inline std::shared_ptr<ZSlate::STextBlock> MakeText(const char* text, float font_size,
                                                        const ZSlate::UIColor& color)
    {
        auto t = std::make_shared<ZSlate::STextBlock>();
        t->Text = text;
        t->FontSize = font_size;
        t->Color = color;
        t->Alignment = ZSlate::TextAnchor::MiddleLeft;
        return t;
    }

    // One std::function per distinct product action.  Field actions carry the
    // (target, property_path) pair the Inspector captured; structural actions
    // carry the whole row.
    struct PrefabOverrideSectionActions
    {
        std::function<void()> revert_all;
        std::function<void()> apply_all;
        std::function<void(const PrefabOverrideModel::OverrideRow&)> revert_structural_row;
        std::function<void(const PPtr<Object>&, const eastl::string&)> revert_field;
        std::function<void(const PPtr<Object>&, const eastl::string&)> apply_field;
    };

    struct PrefabOverrideSectionParams
    {
        std::string source_label = "<unsaved prefab>";
        std::vector<PrefabOverrideModel::OverrideRow> rows;
        float scale = 1.0f;
        PrefabOverrideSectionActions actions;
    };

    // What the builder decided to show.  The editor mirrors override_rows into
    // m_BuiltPrefabOverrideCount (the rebuild trigger); the test uses the rest
    // to assert the visibility rules directly.
    struct PrefabOverrideSectionStats
    {
        std::size_t override_rows = 0;
        std::size_t property_rows = 0;
        std::size_t structural_rows = 0;
        bool any_applicable = false;
        std::size_t buttons = 0;
        bool revert_all_shown = false;
        bool apply_all_shown = false;
    };

    // Appends the whole prefab section to `column`.  Pure widget construction:
    // no editor globals, no AssetManager, no window.  SAFE TO CALL HEADLESS.
    inline PrefabOverrideSectionStats AppendPrefabOverrideSection(
        const std::shared_ptr<ZSlate::SVerticalBox>& column,
        const PrefabOverrideSectionParams& params)
    {
        using Kind = PrefabOverrideModel::OverrideRow::Kind;
        const float scale = params.scale;
        const std::vector<PrefabOverrideModel::OverrideRow>& rows = params.rows;
        const PrefabOverrideSectionActions& actions = params.actions;

        PrefabOverrideSectionStats stats;
        stats.override_rows = rows.size();
        for (const PrefabOverrideModel::OverrideRow& r : rows)
        {
            if (r.can_apply)  // MUTATION-SEAM: can_apply gate
                stats.any_applicable = true;
        }

        auto make_button = [scale](const char* text, std::function<void()> on_click) {
            auto button = std::make_shared<ZSlate::SButton>();
            button->Padding = ZSlate::FMargin(8.0f * scale, 3.0f * scale);
            button->SetContent(MakeText(text, 13.0f * scale, kValueColor));
            button->OnClicked = std::move(on_click);  // MUTATION-SEAM: click wiring
            return button;
        };

        auto header = std::make_shared<ZSlate::SHorizontalBox>();
        header->AddSlot(MakeText(("Prefab  " + params.source_label).c_str(), 15.0f * scale, kOverrideColor))
            .Fill(1.0f)
            .SetVAlign(ZSlate::EVerticalAlignment::Center);
        header->AddSlot(MakeText((std::to_string(rows.size()) + (rows.size() == 1 ? " override" : " overrides")).c_str(),
                                 13.0f * scale, kDimColor))
            .AutoSize()
            .SetVAlign(ZSlate::EVerticalAlignment::Center)
            .SetPadding(ZSlate::FMargin(0.0f, 0.0f, 8.0f * scale, 0.0f));
        if (!rows.empty())
        {
            ++stats.buttons;
            stats.revert_all_shown = true;
            header->AddSlot(make_button("Revert All", actions.revert_all))
                .AutoSize()
                .SetPadding(ZSlate::FMargin(0.0f, 0.0f, 6.0f * scale, 0.0f));
            // Apply writes the source prefab file and refreshes the level's
            // other instances; like Unity, that part is not undoable. Hidden
            // when nothing can be applied (a plain prefab whose only overrides
            // are component rows -- it has no structural Apply).
            if (stats.any_applicable)
            {
                ++stats.buttons;
                stats.apply_all_shown = true;
                header->AddSlot(make_button("Apply All", actions.apply_all)).AutoSize();
            }
        }
        column->AddSlot(header).AutoSize().SetPadding(ZSlate::FMargin(0.0f, 0.0f, 0.0f, 4.0f * scale));

        for (const PrefabOverrideModel::OverrideRow& row : rows)
        {
            const PPtr<Object> target = row.target;
            const eastl::string path = row.property_path;
            std::string text = row.label.c_str();
            if (row.kind == Kind::AddedComponent)
                text += "  (added component)";
            else if (row.kind == Kind::RemovedComponent)
                text += "  (removed component)";
            else
            {
                ++stats.property_rows;
                text += std::string("  ") + path.c_str();
            }

            auto line = std::make_shared<ZSlate::SHorizontalBox>();
            line->AddSlot(MakeText(text.c_str(), 13.0f * scale, kLabelColor))
                .Fill(1.0f)
                .SetVAlign(ZSlate::EVerticalAlignment::Center)
                .SetPadding(ZSlate::FMargin(12.0f * scale, 0.0f, 0.0f, 0.0f));

            if (row.kind != Kind::Property)
            {
                // Component rows: Revert only per row (Apply All commits them on
                // a Variant). Revert is undoable via the structure record.
                ++stats.structural_rows;
                ++stats.buttons;
                line->AddSlot(make_button("Revert", [actions, row]() {
                                 if (actions.revert_structural_row)
                                     actions.revert_structural_row(row);
                             }))
                    .AutoSize();
                column->AddSlot(line).AutoSize().SetPadding(ZSlate::FMargin(0.0f, 0.0f, 0.0f, 2.0f * scale));
                continue;
            }

            ++stats.buttons;
            line->AddSlot(make_button("Revert", [actions, target, path]() {
                              if (actions.revert_field)
                                  actions.revert_field(target, path);
                          }))
                .AutoSize()
                .SetPadding(ZSlate::FMargin(0.0f, 0.0f, 6.0f * scale, 0.0f));
            ++stats.buttons;
            line->AddSlot(make_button("Apply", [actions, target, path]() {
                              if (actions.apply_field)
                                  actions.apply_field(target, path);
                          }))
                .AutoSize();
            column->AddSlot(line).AutoSize().SetPadding(ZSlate::FMargin(0.0f, 0.0f, 0.0f, 2.0f * scale));
        }
        column->AddSlot(MakeText("", 6.0f * scale, kDimColor)).AutoSize();
        return stats;
    }
}  // namespace ZSlateInspectorPrefab
