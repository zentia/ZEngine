#include "ZSlateScriptPanelWindow.h"
#include "ScriptWindowContent.h"

#include "Editor/EditorLayout/EditorLayoutWindowIds.h"
#include "Editor/Scripting/EditorScriptHooks.h"
#include "Editor/Scripting/EditorScriptPanelModel.h"
#include "Editor/Scripting/EditorScriptWindowRegistry.h"
#include "Editor/ZSlate/Backend/EditorSlateHost.h"
#include "Editor/ZSlate/Backend/ZSlateEditorOverlay.h"

#include <string>

using namespace ZSlate;
using ZSlateScriptWindowContent::ButtonAction;
using ZSlateScriptWindowContent::Snapshot;

namespace
{
    /// Re-resolve the handler by label at click time. A re-push between layout
    /// and click may have replaced the callback; resolving by name is the same
    /// robustness argument EditorScriptHooks uses across script reloads.
    EditorScriptHooks::Callback FindCallback(const std::string& window_key, const std::string& label)
    {
        if (!window_key.empty())
        {
            if (const EditorScriptWindowRegistry::Button* button =
                    EditorScriptWindowRegistry::FindButton(window_key, label))
                return button->callback;
            return {};
        }
        for (const EditorScriptPanelModel::Button& button : EditorScriptPanelModel::GetButtons())
        {
            if (button.label == label)
                return button.callback;
        }
        return {};
    }
}  // namespace

ZSlateScriptPanelWindow::ZSlateScriptPanelWindow(EditorUI* editor_ui)
    : EditorWindow(editor_ui, EditorLayoutWindowIds::kScriptPanel)
{
}

ZSlateScriptPanelWindow::ZSlateScriptPanelWindow(EditorUI* editor_ui, const char* content_key)
    : EditorWindow(editor_ui, content_key), m_ContentKey(content_key ? content_key : "")
{
}

void ZSlateScriptPanelWindow::RebuildContent(float scale)
{
    Snapshot snapshot;
    if (m_ContentKey.empty())
    {
        const std::vector<std::string>& lines = EditorScriptPanelModel::GetLines();
        snapshot.lines = lines;
        for (const EditorScriptPanelModel::Button& button : EditorScriptPanelModel::GetButtons())
            snapshot.button_labels.push_back(button.label);
    }
    else
    {
        snapshot.lines = EditorScriptWindowRegistry::GetLines(m_ContentKey);
        for (const EditorScriptWindowRegistry::Button& button :
             EditorScriptWindowRegistry::GetButtons(m_ContentKey))
            snapshot.button_labels.push_back(button.label);
    }

    const std::string key = m_ContentKey;
    ButtonAction action = [key](const std::string& label) {
        const EditorScriptHooks::Callback callback = FindCallback(key, label);
        if (callback.IsValid())
            EditorScriptHooks::Invoke(callback);
    };
    m_Root = ZSlateScriptWindowContent::Build(snapshot, scale, action);
}

void ZSlateScriptPanelWindow::OnGUI()
{
    float ui_scale = ZSlate::EditorSlateHost::Get().GetUiScale();
    if (ui_scale < 0.5f)
        ui_scale = 1.0f;

    const uint64_t revision = m_ContentKey.empty()
                                  ? EditorScriptPanelModel::GetRevision()
                                  : EditorScriptWindowRegistry::GetRevision(m_ContentKey);
    if (m_Root == nullptr || ui_scale != m_BuiltScale || revision != m_BuiltRevision)
    {
        m_BuiltScale = ui_scale;
        m_BuiltRevision = revision;
        RebuildContent(ui_scale);
        m_Input.Reset();
    }

    // ---- Paint --------------------------------------------------------------
    const float* native_rect = NativeRect();
    ZSlate::Vector2 pos(native_rect[0], native_rect[1]);
    ZSlate::Vector2 avail(native_rect[2], native_rect[3]);
    if (avail.x < 1.0f)
        avail.x = 1.0f;
    if (avail.y < 1.0f)
        avail.y = 1.0f;

    const ZSlate::UIRect region(pos.x, pos.y, avail.x, avail.y);
    const FGeometry geometry(ZSlate::Vector2(pos.x, pos.y), ZSlate::Vector2(avail.x, avail.y));

    auto& overlay = ZSlate::ZSlateEditorOverlay::Get();
    {
        BatchedUIRenderer& renderer = overlay.GetRenderer();
        overlay.BeginWindowGroup(ZSlate::ZSlateEditorOverlay::kZPanel);
        m_Root->CacheDesiredSize();
        FPaintContext ctx;
        ctx.Renderer = &overlay;
        ctx.LayerId = 0;
        renderer.PushClipRect(region, true);
        m_Root->Paint(ctx, geometry);
        renderer.PopClipRect();
    }

    // ---- Input --------------------------------------------------------------
    ZSlate::EditorSlateHost& host = ZSlate::EditorSlateHost::Get();
    const int surface_id = ZSlate::EditorSlateHost::HashId(m_Title);
    host.BeginSurface(surface_id, region, ZSlate::ESurfaceLayer::Panels);
    const ZSlate::Vector2 mouse = host.GetPointerPos();
    const bool over_canvas = host.IsSurfaceHovered(surface_id, mouse);
    const bool left_down = host.IsLeftDown();
    const float wheel = over_canvas ? host.GetWheelDelta() : 0.0f;

    m_Input.ProcessMouse(m_Root, mouse, over_canvas, left_down, wheel);
}
