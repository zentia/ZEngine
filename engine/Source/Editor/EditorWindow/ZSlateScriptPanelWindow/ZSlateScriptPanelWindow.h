#pragma once

#include "Editor/EditorWindow/EditorWindow.h"
#include "ZSlate/Application/SlateInput.h"

#include <cstdint>
#include <memory>
#include <string>

namespace ZSlate
{
class SWidget;
class SVerticalBox;
}  // namespace ZSlate

// The "Script Panel" dock panel: renders whatever an editor TypeScript pushed
// through EditorScriptPanel (P5).  The SAME class also backs every window a
// script registers at runtime (EditorScriptPanel.RegisterWindow, #1): pass a
// non-empty content_key to bind it to that registry row instead of the shared
// P5 model.  One widget-tree implementation, N independent windows.
//
// Deliberately dumb -- it owns no state of its own. Content lives in
// EditorScriptPanelModel / EditorScriptWindowRegistry and this only rebuilds
// its widget tree when that model's revision changes (or the DPI scale does),
// so an untouched panel costs one integer compare per frame.
//
// The widget tree itself is built by ScriptWindowContent.h so the headless
// EditorScriptWindowTests paints and clicks the exact same widgets.
class ZSlateScriptPanelWindow : public EditorWindow
{
public:
    explicit ZSlateScriptPanelWindow(EditorUI* editor_ui);
    /// @param content_key empty = the legacy built-in "Script Panel" model;
    ///        non-empty = the title of a runtime-registered script window.
    ZSlateScriptPanelWindow(EditorUI* editor_ui, const char* content_key);
    void OnGUI() override;
    bool SupportsNativeHosting() const override { return true; }

private:
    void RebuildContent(float scale);

    std::shared_ptr<ZSlate::SVerticalBox> m_Root;
    std::string m_ContentKey;
    float m_BuiltScale {-1.0f};
    /// Model revision the current widget tree was built from. uint64 max forces
    /// a first build (revision 0 is a legitimate "nothing pushed yet" state and
    /// must still produce the placeholder text).
    uint64_t m_BuiltRevision {UINT64_MAX};

    ZSlate::SlateInputRouter m_Input;
};
