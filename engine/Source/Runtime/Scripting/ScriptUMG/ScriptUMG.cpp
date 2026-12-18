#include "Runtime/Scripting/ScriptUMG/ScriptUMG.h"

#include "Runtime/UMG/Asset/UMGAssetIO.h"
#include "Runtime/UMG/Core/UMGViewport.h"
#include "Runtime/UMG/Core/UUserWidget.h"
#include "Runtime/UMG/Core/UWidget.h"
#include "Runtime/UMG/Widgets/UProgressBar.h"
#include "Runtime/UMG/Widgets/UTextBlock.h"

#include <memory>
#include <string>

namespace
{
    // The single loaded HUD. Function-local static (same discipline as
    // ScriptResources.cpp); shared_ptr keeps the UUserWidget tree alive.
    std::shared_ptr<ZUMG::UUserWidget>& Hud()
    {
        static std::shared_ptr<ZUMG::UUserWidget> hud;
        return hud;
    }

    std::shared_ptr<ZUMG::UWidget> FindByName(const std::shared_ptr<ZUMG::UWidget>& node,
                                              const std::string& name)
    {
        if (!node)
        {
            return nullptr;
        }
        if (node->Name == name)
        {
            return node;
        }
        for (int i = 0; i < node->GetChildCount(); ++i)
        {
            std::shared_ptr<ZUMG::UWidget> found = FindByName(node->GetChildAt(i), name);
            if (found)
            {
                return found;
            }
        }
        return nullptr;
    }
}  // namespace

void UMG::SetHudForScripting(const std::shared_ptr<ZUMG::UUserWidget>& hud)
{
    Hud() = hud;
}

bool UMG::LoadFromAsset(const eastl::string& asset_url)
{
    if (asset_url.empty())
    {
        return false;
    }
    std::shared_ptr<ZUMG::UUserWidget> hud = ZUMG::LoadUserWidgetFromAsset(asset_url.c_str());
    if (!hud)
    {
        return false;
    }
    Hud() = std::move(hud);
    return true;
}

bool UMG::AddToViewport(int zorder)
{
    std::shared_ptr<ZUMG::UUserWidget>& hud = Hud();
    if (!hud)
    {
        return false;
    }
    if (!hud->IsInViewport())
    {
        hud->AddToViewport(zorder);
    }
    return true;
}

bool UMG::RemoveFromViewport()
{
    std::shared_ptr<ZUMG::UUserWidget>& hud = Hud();
    if (!hud)
    {
        return false;
    }
    if (hud->IsInViewport())
    {
        hud->RemoveFromViewport();
    }
    return true;
}

bool UMG::IsLoaded()
{
    return Hud() != nullptr;
}

bool UMG::SetText(const eastl::string& child_name, const eastl::string& text)
{
    const std::shared_ptr<ZUMG::UUserWidget>& hud = Hud();
    if (!hud)
    {
        return false;
    }
    std::shared_ptr<ZUMG::UWidget> node = FindByName(hud->GetRootWidget(), child_name.c_str());
    if (!node)
    {
        return false;
    }
    if (std::strcmp(node->GetWidgetClassName(), "TextBlock") != 0)
    {
        return false;
    }
    auto* text_block = static_cast<ZUMG::UTextBlock*>(node.get());
    text_block->SetText(text.c_str());
    return true;
}

bool UMG::SetProgress(const eastl::string& child_name, float value)
{
    const std::shared_ptr<ZUMG::UUserWidget>& hud = Hud();
    if (!hud)
    {
        return false;
    }
    std::shared_ptr<ZUMG::UWidget> node = FindByName(hud->GetRootWidget(), child_name.c_str());
    if (!node)
    {
        return false;
    }
    if (std::strcmp(node->GetWidgetClassName(), "ProgressBar") != 0)
    {
        return false;
    }
    auto* bar = static_cast<ZUMG::UProgressBar*>(node.get());
    bar->SetValue(value);
    return true;
}

eastl::string UMG::GetWidgetClass(const eastl::string& child_name)
{
    const std::shared_ptr<ZUMG::UUserWidget>& hud = Hud();
    if (!hud)
    {
        return {};
    }
    std::shared_ptr<ZUMG::UWidget> node = FindByName(hud->GetRootWidget(), child_name.c_str());
    if (!node)
    {
        return {};
    }
    return node->GetWidgetClassName();
}
