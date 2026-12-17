#pragma once

#include "ZSlate/Core/ZSlateTypes.h"
#include "ZSlate/Widgets/SWidget.h"
#include "Runtime/UMG/Core/UWidget.h"
#include "Runtime/UMG/Core/UMGTree.h"

#include <algorithm>
#include <memory>
#include <vector>

class UWidgetAsset;

namespace ZUMG
{
// UE UMG UUserWidget analogue: a composed widget whose tree is authored either in
// C++ (override Build() and SetRootWidget()) or, from P2 onward, loaded from a
// UWidgetTree asset. AddToViewport() realises the tree into Slate and stacks it
// into the process UMGViewport.
class UUserWidget : public std::enable_shared_from_this<UUserWidget>
{
public:
    virtual ~UUserWidget();

    // Authoring hook. Subclasses construct their UWidget tree and call
    // SetRootWidget(). Runs once, lazily, on first TakeWidget()/AddToViewport().
    virtual void Build() {}

    void SetRootWidget(std::shared_ptr<UWidget> root) { m_Root = std::move(root); }
    std::shared_ptr<UWidget> GetRootWidget() const { return m_Root; }

    // P2: install an already-built tree (e.g. from a UWidgetAsset) and mark this
    // user widget as built so AddToViewport() won't re-run Build().
    void SetPrebuiltRoot(std::shared_ptr<UWidget> root)
    {
        m_Root = std::move(root);
        m_Built = true;
    }

    // Build the tree from a serialized widget asset. Returns false if the asset
    // is empty / malformed.
    bool LoadFromAsset(const UWidgetAsset& asset);

    // Build (once) and return the realised ZSlate root (null if no tree built).
    std::shared_ptr<ZSlate::SWidget> TakeWidget();

    void AddToViewport(int zorder = 0);
    void RemoveFromViewport();

    // Alignment of this widget inside the UMGViewport's full-screen SOverlay
    // slot. Fill (the default) keeps the legacy behaviour; non-Fill lets a
    // content-sized widget sit in a corner (UE's SetAlignmentInViewport).
    ZSlate::EHorizontalAlignment ViewportHAlign {ZSlate::EHorizontalAlignment::Fill};
    ZSlate::EVerticalAlignment ViewportVAlign {ZSlate::EVerticalAlignment::Fill};
    bool IsInViewport() const { return m_InViewport; }

    // --- Per-frame tick (P1, driven by UISystem::PreRender) ------------------
    // Depth-first NativeTick over the tree, skipping Collapsed subtrees. Safe to
    // call with no tree built (no-op). delta_time is the frame delta in seconds.
    void TickTree(float delta_time);

    // --- Keyboard focus / Tab navigation (P0) --------------------------------
    // Collect the focusable widgets (depth-first, Collapsed subtrees skipped),
    // stable-sorted by TabOrder. Returns the count. Used by the host input router
    // to move focus with Tab / Shift+Tab.
    int CollectFocusableWidgets(std::vector<std::shared_ptr<UWidget>>& out) const;

    // Move keyboard focus to the next (reverse=false) or previous (reverse=true)
    // focusable widget, wrapping around. Returns true if focus moved. index_hint
    // is the currently-focused index into the collected list (-1 = none yet).
    bool AdvanceFocus(int& index_hint, bool reverse);

protected:
    void EnsureBuilt();

    std::shared_ptr<UWidget> m_Root;
    bool m_Built {false};
    bool m_InViewport {false};
    int m_FocusIndex {-1};  // index into the last-collected focusable list
};
}  // namespace ZUMG
