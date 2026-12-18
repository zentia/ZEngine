// ============================================================================
// UMGWidgetBindingSmokeTest — UMG widget 语义层数据绑定链路的无头验证
// ----------------------------------------------------------------------------
// M0 立项冒烟（垂直切片: 俯视角波次防守）的目标之一: 验证 UMG 能支撑
// HUD/菜单的"按钮 / 文本 / 列表"数据绑定链路。本测试覆盖:
//
//   1. 按钮命名事件: UButton::OnClickEvent 序列化的事件名 -> SButton 点击
//      回调 -> UMGEventRegistry::Invoke -> 游戏按名绑定的 handler。这是
//      Designer 资产 -> 运行时的完整数据绑定链路 (P0)。
//   2. 代码直连 OnClicked 与命名事件并存; 空事件名只走代码 handler。
//   3. 文本绑定: UTextBlock::SetText 同时更新字段与已构建的 STextBlock。
//   4. 列表 (UScrollBox): 子项构建进 SScrollBox; ComputeDesiredSize /
//      OnArrangeChildren 的滚动钳制 / ScrollToBottom / OnMouseWheel。
//   5. HUD 组件: UProgressBar::SetValue / GetValue 与 SProgressBar 同步。
//   6. 属性序列化 round-trip: SerializeProperties -> DeserializeProperties
//      保留事件名 / 文本 / 字号 / 颜色 / 可见性 (Designer 资产持久化链路)。
//
// 链接 ZRuntime (GetUMGEventRegistry 单例与 ZSlate 库均在 ZRuntime 中),
// 纯 CPU 无窗口: UMG widget 是 retained-mode 对象模型, 实例化与回调不触
// RHI / 窗口 / 布局引擎。
//
// 构建 (Windows, VS 2022 多配置):
//   cmake -B build -DZENGINE_BUILD_UMG_WIDGET_BINDING_SMOKE_TEST=ON
//   cmake --build build --target UMGWidgetBindingSmokeTest --config Release
//   bin\Release\UMGWidgetBindingSmokeTest.exe
// ============================================================================

#include "Runtime/Core/Math/Vector2.h"
#include "Runtime/UMG/Core/UMGDelegates.h"
#include "Runtime/UMG/Widgets/UButton.h"
#include "Runtime/UMG/Widgets/UProgressBar.h"
#include "Runtime/UMG/Widgets/UScrollBox.h"
#include "Runtime/UMG/Widgets/UTextBlock.h"

#include "ZSlate/Widgets/Input/SButton.h"
#include "ZSlate/Widgets/Layout/SScrollBox.h"
#include "ZSlate/Widgets/SProgressBar.h"
#include "ZSlate/Widgets/Text/STextBlock.h"

#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace
{
    int g_Failures = 0;

    void Check(bool cond, const char* msg)
    {
        if (cond)
        {
            std::printf("  [ ok ] %s\n", msg);
        }
        else
        {
            std::printf("  [FAIL] %s\n", msg);
            ++g_Failures;
        }
    }

    bool Near(float a, float b, float eps = 1e-3f)
    {
        return std::fabs(a - b) <= eps;
    }
}  // namespace

int main()
{
    std::printf("UMGWidgetBindingSmokeTest (widget data-binding chain)\n");

    // ---- 1. 按钮命名事件链路: OnClickEvent -> registry -> game handler ----
    {
        ZUMG::UMGEventRegistry& reg = ZUMG::GetUMGEventRegistry();
        reg.Clear();

        bool clicked = false;
        const ZUMG::UMGEventToken token =
            reg.Bind("OnStartClicked", [&clicked]() { clicked = true; });

        auto btn = std::make_shared<ZUMG::UButton>();
        btn->OnClickEvent = "OnStartClicked";
        auto sbtn = btn->TakeWidget();  // rebuilds the SButton
        Check(sbtn != nullptr, "UButton::TakeWidget builds an SButton");

        auto* slate_btn = static_cast<ZSlate::SButton*>(sbtn.get());
        slate_btn->OnClicked();  // simulate a click (the wired callback)
        Check(clicked, "named event fires the game-bound handler through the registry");

        // Multiple listeners under one event all fire.
        bool second = false;
        reg.Bind("OnStartClicked", [&second]() { second = true; });
        clicked = false;
        slate_btn->OnClicked();
        Check(clicked && second, "multiple handlers under one event id all fire");

        // Unbind removes exactly that handler.
        reg.Unbind(token);
        clicked = false;
        slate_btn->OnClicked();
        Check(!clicked && second, "Unbind removes one handler without touching the others");

        reg.UnbindEvent("OnStartClicked");
        clicked = false;
        second = false;
        slate_btn->OnClicked();
        Check(!clicked && !second, "UnbindEvent removes every handler under the id");

        // An event id nobody bound is a no-op, not a crash.
        auto other = std::make_shared<ZUMG::UButton>();
        other->OnClickEvent = "NoHandlerBound";
        auto sother = other->TakeWidget();
        static_cast<ZSlate::SButton*>(sother.get())->OnClicked();
        Check(true, "clicking an unbound named event is a safe no-op");
    }

    // ---- 2. 代码直连 OnClicked 与命名事件并存; 空事件名只走代码 handler ----
    {
        ZUMG::UMGEventRegistry& reg = ZUMG::GetUMGEventRegistry();
        reg.Clear();

        bool code_called = false;
        bool event_called = false;
        reg.Bind("Evt", [&event_called]() { event_called = true; });

        auto btn = std::make_shared<ZUMG::UButton>();
        btn->OnClicked = [&code_called]() { code_called = true; };
        btn->OnClickEvent = "Evt";
        auto sbtn = static_cast<ZSlate::SButton*>(btn->TakeWidget().get());
        sbtn->OnClicked();
        Check(code_called && event_called, "code OnClicked and named event both fire on one click");

        auto code_only = std::make_shared<ZUMG::UButton>();
        code_only->OnClicked = [&code_called]() { code_called = true; };
        // OnClickEvent stays empty (Designer-agnostic C++ widget).
        auto scode = static_cast<ZSlate::SButton*>(code_only->TakeWidget().get());
        code_called = false;
        event_called = false;
        scode->OnClicked();
        Check(code_called && !event_called, "empty OnClickEvent fires only the code handler");
    }

    // ---- 3. 文本绑定: SetText 同步字段与已构建的 STextBlock ----
    {
        auto text = std::make_shared<ZUMG::UTextBlock>();
        text->SetText("Gold: 100");
        Check(text->Text == "Gold: 100", "SetText writes the UTextBlock field");

        auto slate_text = static_cast<ZSlate::STextBlock*>(text->TakeWidget().get());
        Check(slate_text != nullptr, "UTextBlock::TakeWidget builds an STextBlock");
        Check(slate_text->Text == "Gold: 100", "pre-built SetText reaches the STextBlock");

        text->SetText("Gold: 95");
        Check(slate_text->Text == "Gold: 95", "post-built SetText syncs into the live STextBlock");

        // Rebuild path: set text BEFORE building, then build fresh.
        auto text2 = std::make_shared<ZUMG::UTextBlock>();
        text2->Text = "Waves left: 3";
        auto slate_text2 = static_cast<ZSlate::STextBlock*>(text2->TakeWidget().get());
        Check(slate_text2->Text == "Waves left: 3", "RebuildWidget applies the current Text");
    }

    // ---- 4. 列表 (UScrollBox): 子项构建 + 布局 + 滚动钳制 ----
    {
        auto list = std::make_shared<ZUMG::UScrollBox>();
        for (int i = 0; i < 10; ++i)
        {
            auto row = std::make_shared<ZUMG::UTextBlock>();
            row->SetText("row");
            list->AddChildWidget(row);
        }
        Check(list->GetChildrenCount() == 10, "UScrollBox holds 10 children");

        auto sscroll = std::static_pointer_cast<ZSlate::SScrollBox>(list->TakeWidget());
        Check(sscroll != nullptr, "UScrollBox::TakeWidget builds an SScrollBox");
        Check(sscroll->GetNumChildren() == 10, "all children are slotted into the SScrollBox");

        // Fallback text metrics (no measurer installed): each 3-char row is
        // FontSize+4 = 18 px tall. SScrollBox::ComputeDesiredSize reports the
        // MAX child size along the scroll axis (not the sum); the per-child
        // sum that drives max-scroll only appears in OnArrangeChildren.
        const ZSlate::Vector2 desired = sscroll->ComputeDesiredSize();
        Check(Near(desired.y, 18.f, 1.f), "ComputeDesiredSize reports the max child height");

        // A 300x80 viewport -> max scroll = 180 - 80 = 100.
        const ZSlate::FGeometry viewport(ZSlate::Vector2(0.f, 0.f), ZSlate::Vector2(300.f, 80.f));
        std::vector<ZSlate::FArrangedChild> arranged;
        sscroll->OnArrangeChildren(viewport, arranged);
        Check(arranged.size() == 10, "arrange emits one slot per child");
        Check(Near(sscroll->GetMaxScroll(), 100.f, 1.f), "max scroll = content - viewport");

        // Out-of-range offset clamps to max on arrange.
        sscroll->ScrollOffset = 1000.f;
        sscroll->OnArrangeChildren(viewport, arranged);
        Check(Near(sscroll->ScrollOffset, 100.f, 1.f), "ScrollOffset clamps to max scroll");

        // ScrollToBottom pins to the end and IsAtBottom reports true.
        sscroll->ScrollToBottom();
        sscroll->OnArrangeChildren(viewport, arranged);
        Check(sscroll->IsAtBottom(), "ScrollToBottom pins the list at the bottom");

        // Mouse wheel scrolls up from the bottom.
        sscroll->OnMouseWheel(ZSlate::Vector2(0.f, 0.f), 10.f);  // delta 10 -> -400 px
        Check(Near(sscroll->ScrollOffset, 0.f, 1.f), "mouse wheel clamps at the top");

        // Removing a UMG child invalidates the widget; next TakeWidget rebuilds.
        list->RemoveChildAt(0);
        auto rebuilt = std::static_pointer_cast<ZSlate::SScrollBox>(list->TakeWidget());
        Check(rebuilt->GetNumChildren() == 9, "RemoveChildAt rebuilds the SScrollBox with 9 children");
    }

    // ---- 5. HUD 组件: UProgressBar 与 SProgressBar 同步 ----
    {
        auto bar = std::make_shared<ZUMG::UProgressBar>();
        bar->SetValue(0.25f);
        Check(Near(bar->GetValue(), 0.25f), "UProgressBar value round-trips before build");

        auto slate_bar = static_cast<ZSlate::SProgressBar*>(bar->TakeWidget().get());
        Check(slate_bar != nullptr, "UProgressBar::TakeWidget builds an SProgressBar");
        Check(Near(slate_bar->Percent, 0.25f), "built SProgressBar carries the value");

        bar->SetValue(0.75f);
        Check(Near(bar->GetValue(), 0.75f), "live value reads through the SProgressBar");
        Check(Near(slate_bar->Percent, 0.75f), "SetValue syncs into the SProgressBar");
    }

    // ---- 6. 属性序列化 round-trip (Designer 资产持久化链路) ----
    {
        auto btn = std::make_shared<ZUMG::UButton>();
        btn->OnClickEvent = "OnStartClicked";
        btn->NormalColor = ZSlate::UIColor(0.20f, 0.30f, 0.40f, 1.0f);

        auto text = std::make_shared<ZUMG::UTextBlock>();
        text->SetText("Start");
        text->FontSize = 18.0f;
        text->SetColor(ZSlate::UIColor(0.5f, 0.6f, 0.7f, 0.8f));

        ZUMG::UMGPropertyBag bag;
        btn->SerializeProperties(bag);
        text->SerializeProperties(bag);

        auto btn2 = std::make_shared<ZUMG::UButton>();
        btn2->DeserializeProperties(bag);
        auto text2 = std::make_shared<ZUMG::UTextBlock>();
        text2->DeserializeProperties(bag);

        Check(btn2->OnClickEvent == "OnStartClicked", "round-trip keeps the button event name");
        Check(Near(btn2->NormalColor.x, 0.20f) && Near(btn2->NormalColor.y, 0.30f) &&
                  Near(btn2->NormalColor.z, 0.40f),
              "round-trip keeps the button color");
        Check(text2->Text == "Start", "round-trip keeps the text string");
        Check(Near(text2->FontSize, 18.0f), "round-trip keeps the font size");
        Check(Near(text2->Color.x, 0.5f) && Near(text2->Color.y, 0.6f) &&
                  Near(text2->Color.z, 0.7f) && Near(text2->Color.w, 0.8f),
              "round-trip keeps the text color");
        Check(btn2->GetVisibility() == ZSlate::EVisibility::Visible,
              "round-trip keeps the visibility default");
    }

    if (g_Failures == 0)
    {
        std::printf("UMGWidgetBindingSmokeTest: ALL CHECKS PASSED\n");
        return 0;
    }
    std::printf("UMGWidgetBindingSmokeTest: %d CHECK(S) FAILED\n", g_Failures);
    return 1;
}
