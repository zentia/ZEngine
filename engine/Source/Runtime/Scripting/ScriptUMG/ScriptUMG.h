#pragma once

// =============================================================================
// ScriptUMG -- TS-side bridge to the runtime UMG viewport.
// -----------------------------------------------------------------------------
// UWidget / UUserWidget are C++-only (no pesapi binding), so scripts cannot
// load or drive HUD widgets. This static facade covers the M1 vertical-slice
// HUD needs (Unity UMG asset -> viewport + text/progress updates):
//
//   UMG.LoadFromAsset("HUDWidget.zasset");
//   UMG.AddToViewport(0);
//   UMG.SetText("gold_label", "Gold: 100");
//   UMG.SetProgress("life_bar", 0.75);
//   UMG.RemoveFromViewport();
//
// Child widgets are addressed by their designer Name. Only one user widget is
// held at a time (M1 has a single HUD).
// =============================================================================

#include "Runtime/BaseClasses/Object.h"
#include <memory>
#include "ScriptUMG.generated.h"

namespace ZUMG { class UUserWidget; }

ZCLASS()
class UMG : public Object
{
    ZGENERATED_BODY(UMG)

public:
    /// Loads the .zasset widget tree at `asset_url` (project-relative) into a
    /// ready-to-show user widget. Replaces any previously loaded HUD.
    ZFUNCTION()
    static bool LoadFromAsset(const eastl::string& asset_url);

    /// Stacks the loaded HUD into the runtime viewport (z-order 0 = bottom).
    ZFUNCTION()
    static bool AddToViewport(int zorder);

    /// Removes the loaded HUD from the viewport (keeps it loaded).
    ZFUNCTION()
    static bool RemoveFromViewport();

    /// True while a user widget is loaded.
    ZFUNCTION()
    static bool IsLoaded();

    /// Sets the text of the child widget named `child_name` (UTextBlock only).
    /// Returns false when the name is not found or the widget is not a text
    /// block.
    ZFUNCTION()
    static bool SetText(const eastl::string& child_name, const eastl::string& text);

    /// Sets the fill fraction (0..1) of the child widget named `child_name`
    /// (UProgressBar only). Returns false when not found / not a progress bar.
    ZFUNCTION()
    static bool SetProgress(const eastl::string& child_name, float value);

    /// Diagnostic: widget class name of the child named `child_name` ("" if
    /// not found).
    ZFUNCTION()
    static eastl::string GetWidgetClass(const eastl::string& child_name);

    /// C++-side entry: make a natively authored UserWidget the HUD that the TS
    /// facade above drives. Used by the `umg.game` console command so scripts
    /// do not need a .zasset widget tree just to set text / progress.
    /// Not a ZFUNCTION: UUserWidget has no pesapi binding.
    static void SetHudForScripting(const std::shared_ptr<ZUMG::UUserWidget>& hud);
};
