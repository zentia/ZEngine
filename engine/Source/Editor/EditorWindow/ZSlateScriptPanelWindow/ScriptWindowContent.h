#pragma once

// ============================================================================
// ScriptWindowContent -- the widget tree of a script-owned editor window
// ============================================================================
//
// Shared, header-only builder, exactly like PrefabOverrideSection.h: the
// product window (ZSlateScriptPanelWindow, both its built-in "Script Panel"
// mode and its per-script-window mode) AND the headless
// EditorScriptWindowTests compile THIS SAME tree.  The test paints it with
// FSlateRecordingRenderer and injects real press/release through
// SlateInputRouter, so "内容被画出来 / 按钮点得到 / 点完回调对" is verified
// against the product's widgets, not a lookalike.
//
// Only the BUTTON ACTION is injected.  Everything that decides what the user
// sees -- the empty-state placeholder, line spacing, button row layout, the
// one-SButton-per-label rule -- lives here.  The product passes an action that
// resolves (module, function) and calls into the editor VM; the test passes a
// recorder.
//
// No EditorUI / ScriptEnv / EditorScriptHooks.cpp dependency: safe headless.
// ============================================================================

#include "ZSlate/Widgets/Input/SButton.h"
#include "ZSlate/Widgets/Layout/SBoxPanel.h"
#include "ZSlate/Widgets/Text/STextBlock.h"

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace ZSlateScriptWindowContent
{
    inline const ZSlate::UIColor kTextColor(0.86f, 0.88f, 0.92f, 1.0f);
    inline const ZSlate::UIColor kDimColor(0.55f, 0.57f, 0.62f, 1.0f);

    inline const char kEmptyHint[] =
        "Nothing pushed yet. An editor script fills this with "
        "EditorScriptPanel.SetLines([...]).";

    struct Snapshot
    {
        std::vector<std::string> lines;
        std::vector<std::string> button_labels;
    };

    using ButtonAction = std::function<void(const std::string& label)>;

    inline std::shared_ptr<ZSlate::STextBlock> MakeText(const std::string& text, float size,
                                                        const ZSlate::UIColor& color)
    {
        auto block = std::make_shared<ZSlate::STextBlock>();
        block->Text = text;
        block->FontSize = size;
        block->Color = color;
        return block;
    }

    inline std::shared_ptr<ZSlate::SVerticalBox> Build(const Snapshot& snapshot, float scale,
                                                       ButtonAction on_click)
    {
        auto root = std::make_shared<ZSlate::SVerticalBox>();

        if (snapshot.lines.empty() && snapshot.button_labels.empty())
        {
            // Says what to do rather than just being blank: an empty window is
            // otherwise indistinguishable from a broken one.
            root->AddSlot(MakeText(kEmptyHint, 13.0f * scale, kDimColor))
                .AutoSize()
                .SetPadding(ZSlate::FMargin(8.0f * scale, 8.0f * scale));
            return root;
        }

        for (const std::string& line : snapshot.lines)
        {
            root->AddSlot(MakeText(line, 14.0f * scale, kTextColor))
                .AutoSize()
                .SetPadding(ZSlate::FMargin(8.0f * scale, 2.0f * scale, 8.0f * scale, 2.0f * scale));
        }

        if (!snapshot.button_labels.empty())
        {
            auto row = std::make_shared<ZSlate::SHorizontalBox>();
            for (const std::string& label : snapshot.button_labels)
            {
                auto button = std::make_shared<ZSlate::SButton>();
                button->Padding = ZSlate::FMargin(10.0f * scale, 4.0f * scale);
                button->SetContent(MakeText(label, 14.0f * scale, kTextColor));
                // Carry the LABEL, not a callback object: a re-push between
                // layout and click can replace the handler, and the injected
                // action re-resolves by name anyway (same reasoning as the
                // original ZSlateScriptPanelWindow implementation).
                button->OnClicked = [on_click, label]() {  // MUTATION-SEAM: click wiring
                    if (on_click)
                        on_click(label);
                };
                row->AddSlot(button).AutoSize().SetPadding(
                    ZSlate::FMargin(0.0f, 0.0f, 6.0f * scale, 0.0f));
            }
            root->AddSlot(row).AutoSize().SetPadding(ZSlate::FMargin(8.0f * scale, 8.0f * scale));
        }
        return root;
    }
}  // namespace ZSlateScriptWindowContent
