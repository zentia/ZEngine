#pragma once

#include "Runtime/UMG/Core/UUserWidget.h"

namespace ZUMG
{
/// Minimal UMG UserWidget: one "Capture Frame" button in the top-right corner.
/// Its click is a *named* UMG event ("OnCaptureFrameClicked") so the logic
/// lives in TypeScript instead of a C++ subclass (see UISystem::Initialize).
class UMGCaptureWidget : public UUserWidget
{
public:
    void Build() override;
};
}  // namespace ZUMG
