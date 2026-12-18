#include "Runtime/UMG/Demo/UWanderingBladeHud.h"

#include "Runtime/UMG/Widgets/UBorder.h"
#include "Runtime/UMG/Widgets/UBoxPanel.h"
#include "Runtime/UMG/Widgets/UProgressBar.h"
#include "Runtime/UMG/Widgets/USizeBox.h"
#include "Runtime/UMG/Widgets/UTextBlock.h"

#include <memory>
#include <string>

namespace ZUMG
{
void UWanderingBladeHud::Build()
{
    auto column = std::make_shared<UVerticalBox>();

    auto add_text = [&column](const char* name, const std::string& text, float font_size,
                              const ZSlate::UIColor& color)
    {
        auto label = std::make_shared<UTextBlock>();
        label->Name = name;
        label->Text = text;
        label->FontSize = font_size;
        label->Color = color;
        column->AddSlot(label).AutoSize().SetPadding(ZSlate::FMargin(0.0f, 0.0f, 0.0f, 6.0f));
    };
    auto add_bar = [&column](const char* name, const ZSlate::UIColor& fill)
    {
        auto bar = std::make_shared<UProgressBar>();
        bar->Name = name;
        bar->Value = 1.0f;
        bar->FillColor = fill;
        column->AddSlot(bar).AutoSize().SetPadding(ZSlate::FMargin(0.0f, 0.0f, 0.0f, 8.0f));
    };

    add_text("Title", "WANDERING BLADE", 20.0f, ZSlate::UIColor(0.94f, 0.86f, 0.66f, 1.0f));
    add_text("Status", "HP 140/140  QI 60  HARD  CH 1", 15.0f,
             ZSlate::UIColor(0.90f, 0.93f, 0.96f, 1.0f));
    add_bar("Health", ZSlate::UIColor(0.72f, 0.24f, 0.20f, 1.0f));
    add_bar("Qi", ZSlate::UIColor(0.24f, 0.55f, 0.51f, 1.0f));
    add_text("Hint", "WASD move | SHIFT sprint | 1/2/3 stance | SPACE strike | Q gather qi", 12.0f,
             ZSlate::UIColor(0.66f, 0.70f, 0.74f, 1.0f));

    auto border = std::make_shared<UBorder>();
    border->BackgroundColor = ZSlate::UIColor(0.08f, 0.09f, 0.11f, 0.88f);
    border->Padding = ZSlate::FMargin(14.0f);
    border->HAlign = ZSlate::EHorizontalAlignment::Left;
    border->VAlign = ZSlate::EVerticalAlignment::Top;
    border->SetContent(column);

    auto anchor = std::make_shared<USizeBox>();
    anchor->HAlign = ZSlate::EHorizontalAlignment::Left;
    anchor->VAlign = ZSlate::EVerticalAlignment::Top;
    anchor->SetContent(border);

    SetRootWidget(anchor);
}
}  // namespace ZUMG
