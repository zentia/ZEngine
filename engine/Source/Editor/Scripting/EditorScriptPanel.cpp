#include "EditorScriptPanel.h"

#include "Editor/Scripting/EditorScriptHooks.h"
#include "Editor/Scripting/EditorScriptPanelModel.h"
#include "Editor/Scripting/EditorScriptWindowRegistry.h"

#include <string>
#include <utility>
#include <vector>

namespace
{
    std::string ToStd(const eastl::string& text)
    {
        return std::string(text.c_str(), text.size());
    }

    eastl::string ToEastl(const std::string& text)
    {
        return eastl::string(text.c_str(), text.size());
    }
}  // namespace

void EditorScriptPanel::SetLines(const std::vector<eastl::string>& lines)
{
    std::vector<std::string> converted;
    converted.reserve(lines.size());
    for (const eastl::string& line : lines)
    {
        converted.push_back(ToStd(line));
    }
    EditorScriptPanelModel::SetLines(std::move(converted));
}

bool EditorScriptPanel::AddButton(const eastl::string& label,
                                  const eastl::string& module,
                                  const eastl::string& function_name)
{
    EditorScriptHooks::Callback callback;
    callback.module = ToStd(module);
    callback.function = ToStd(function_name);
    return EditorScriptPanelModel::AddButton(ToStd(label), callback);
}

int EditorScriptPanel::ClearButtons()
{
    return static_cast<int>(EditorScriptPanelModel::ClearButtons());
}

void EditorScriptPanel::Clear()
{
    EditorScriptPanelModel::Clear();
}

std::vector<eastl::string> EditorScriptPanel::GetLines()
{
    const std::vector<std::string>& lines = EditorScriptPanelModel::GetLines();
    std::vector<eastl::string> out;
    out.reserve(lines.size());
    for (const std::string& line : lines)
    {
        out.push_back(ToEastl(line));
    }
    return out;
}

int EditorScriptPanel::GetButtonCount()
{
    return static_cast<int>(EditorScriptPanelModel::GetButtons().size());
}

bool EditorScriptPanel::InvokeButton(const eastl::string& label)
{
    const std::string wanted = ToStd(label);
    for (const EditorScriptPanelModel::Button& button : EditorScriptPanelModel::GetButtons())
    {
        if (button.label == wanted)
            return EditorScriptHooks::Invoke(button.callback);
    }
    return false;
}

// ---- P6: runtime-registrable script EditorWindows ---------------------------

bool EditorScriptPanel::RegisterWindow(const eastl::string& title, bool default_open)
{
    return EditorScriptWindowRegistry::Register(ToStd(title), default_open);
}

bool EditorScriptPanel::UnregisterWindow(const eastl::string& title)
{
    return EditorScriptWindowRegistry::Unregister(ToStd(title));
}

bool EditorScriptPanel::HasWindow(const eastl::string& title)
{
    return EditorScriptWindowRegistry::Has(ToStd(title));
}

int EditorScriptPanel::GetWindowCount()
{
    return static_cast<int>(EditorScriptWindowRegistry::GetCount());
}

eastl::string EditorScriptPanel::GetWindowTitleAt(int index)
{
    if (index < 0)
        return eastl::string {};
    return ToEastl(EditorScriptWindowRegistry::GetTitleAt(static_cast<size_t>(index)));
}

bool EditorScriptPanel::SetWindowLines(const eastl::string& title, const std::vector<eastl::string>& lines)
{
    std::vector<std::string> converted;
    converted.reserve(lines.size());
    for (const eastl::string& line : lines)
        converted.push_back(ToStd(line));
    return EditorScriptWindowRegistry::SetLines(ToStd(title), std::move(converted));
}

bool EditorScriptPanel::AddWindowButton(const eastl::string& title, const eastl::string& label,
                                        const eastl::string& module, const eastl::string& function_name)
{
    EditorScriptHooks::Callback callback;
    callback.module = ToStd(module);
    callback.function = ToStd(function_name);
    return EditorScriptWindowRegistry::AddButton(ToStd(title), ToStd(label), callback);
}

int EditorScriptPanel::ClearWindowButtons(const eastl::string& title)
{
    return EditorScriptWindowRegistry::ClearButtons(ToStd(title));
}

bool EditorScriptPanel::ClearWindow(const eastl::string& title)
{
    return EditorScriptWindowRegistry::ClearContent(ToStd(title));
}

std::vector<eastl::string> EditorScriptPanel::GetWindowLines(const eastl::string& title)
{
    const std::vector<std::string> lines = EditorScriptWindowRegistry::GetLines(ToStd(title));
    std::vector<eastl::string> out;
    out.reserve(lines.size());
    for (const std::string& line : lines)
        out.push_back(ToEastl(line));
    return out;
}

int EditorScriptPanel::GetWindowButtonCount(const eastl::string& title)
{
    return static_cast<int>(EditorScriptWindowRegistry::GetButtons(ToStd(title)).size());
}

bool EditorScriptPanel::InvokeWindowButton(const eastl::string& title, const eastl::string& label)
{
    const EditorScriptWindowRegistry::Button* button =
        EditorScriptWindowRegistry::FindButton(ToStd(title), ToStd(label));
    return button != nullptr && EditorScriptHooks::Invoke(button->callback);
}
