#pragma once

#include "Runtime/UMG/Core/UUserWidget.h"

// C++-authored HUD for the Wandering Blade game line. Unlike UMGDemoWidget,
// every child that the game's TypeScript rules drive has a designer Name
// (Title / Status / Hint / Health / Qi), so UMG.SetText / UMG.SetProgress can
// address it. Shown by the `umg.game` console command; the command also injects
// the widget into ScriptUMG's single-HUD slot so BladeDirector.Hud() can update
// it every frame.
namespace ZUMG
{
class UWanderingBladeHud : public UUserWidget
{
public:
    void Build() override;
};
}  // namespace ZUMG
