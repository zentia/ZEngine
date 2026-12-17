#include "Runtime/UMG/Core/UMGCaptureWidget.h"

#include "Runtime/UMG/Widgets/UBorder.h"
#include "Runtime/UMG/Widgets/UBoxPanel.h"
#include "Runtime/UMG/Widgets/UButton.h"
#include "Runtime/UMG/Widgets/USizeBox.h"
#include "Runtime/UMG/Widgets/UTextBlock.h"

#include <memory>

namespace ZUMG
{
void UMGCaptureWidget::Build()
{
    auto column = std::make_shared<UVerticalBox>();

    auto button = std::make_shared<UButton>();
    auto label = std::make_shared<UTextBlock>();
    label->Text = "Capture Frame";
    label->FontSize = 24.0f;
    button->SetContent(label);
    // Named event: UISystem binds it to the TS-side OnCaptureButtonClicked.
    button->OnClickEvent = "OnCaptureFrameClicked";
    column->AddSlot(button).AutoSize();

    auto border = std::make_shared<UBorder>();
    border->BackgroundColor = ZSlate::UIColor(0.10f, 0.11f, 0.13f, 0.96f);
    border->Padding = ZSlate::FMargin(12.0f);
    border->HAlign = ZSlate::EHorizontalAlignment::Left;
    border->VAlign = ZSlate::EVerticalAlignment::Top;
    border->SetContent(column);

    // Viewport stretches slots full-screen; a top-right SizeBox keeps the
    // button at content size instead of filling the display.
    auto anchor = std::make_shared<USizeBox>();
    // The viewport overlay stretches its slots full-screen. Without explicit
    // size overrides the border (and thus the button) fills the whole display.
    // Keep in sync with UISystem.cpp's kCaptureButtonWidth/Height (display hit rect).
    anchor->WidthOverride = 320.0f;
    anchor->HeightOverride = 120.0f;
    anchor->HAlign = ZSlate::EHorizontalAlignment::Left;
    anchor->VAlign = ZSlate::EVerticalAlignment::Top;
    anchor->SetContent(border);

    SetRootWidget(anchor);
}
}  // namespace ZUMG
