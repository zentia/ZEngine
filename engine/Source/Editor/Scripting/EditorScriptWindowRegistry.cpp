#include "Editor/Scripting/EditorScriptWindowRegistry.h"

#include <algorithm>
#include <map>
#include <utility>

namespace EditorScriptWindowRegistry
{
namespace
{
    struct State
    {
        // std::map, NOT unordered_map / vector: Entry addresses must stay
        // stable, because the editor host hands Entry::title.c_str() to
        // EditorWindowDescriptor::dock_title (a raw const char* held by the
        // window until it is destroyed).
        std::map<std::string, Entry> entries;
        // Registration order, independent of the map's key sort.
        std::vector<std::string> order;
        std::vector<std::string> reserved;
        Host host;
        int host_calls {0};
        int next_id {1};
    };

    State& S()
    {
        static State state;
        return state;
    }

    bool Notify(HostAction action, const std::string& title)
    {
        State& state = S();
        if (!state.host)
            return false;
        ++state.host_calls;
        state.host(action, title);
        return true;
    }

    Entry* MutableFind(const std::string& title)
    {
        auto it = S().entries.find(title);
        return it == S().entries.end() ? nullptr : &it->second;
    }
}  // namespace

void SetReservedTitles(std::vector<std::string> titles)
{
    S().reserved = std::move(titles);
}

void SetHost(Host host)
{
    S().host = std::move(host);
}

void ClearHost()
{
    S().host = nullptr;
}

int GetHostCallCount()
{
    return S().host_calls;
}

int MountPending()
{
    State& state = S();
    if (!state.host)
        return 0;
    int mounted = 0;
    for (const std::string& title : state.order)
    {
        auto it = state.entries.find(title);
        if (it == state.entries.end() || it->second.hosted)
            continue;
        it->second.hosted = Notify(HostAction::Mount, title);
        ++mounted;
    }
    return mounted;
}

bool Register(const std::string& title, bool default_open)
{
    if (title.empty())
        return false;
    State& state = S();
    if (std::find(state.reserved.begin(), state.reserved.end(), title) != state.reserved.end())
        return false;  // a script must not shadow a built-in panel

    auto it = state.entries.find(title);
    if (it != state.entries.end())
    {
        // Idempotent: OnEditorLoad re-running after a script reload must not
        // produce a second window nor wipe the content the script just pushed.
        it->second.default_open = default_open;
        return true;
    }

    Entry entry;
    entry.title = title;
    entry.default_open = default_open;
    entry.window_id = state.next_id++;
    auto inserted = state.entries.emplace(title, std::move(entry));
    state.order.push_back(title);

    // Mount is delivered while the entry is alive and stable: the host reads
    // Find(title) and uses Entry::title.c_str() as the dock title.
    inserted.first->second.hosted = Notify(HostAction::Mount, title);
    return true;
}

bool Unregister(const std::string& title)
{
    State& state = S();
    auto it = state.entries.find(title);
    if (it == state.entries.end())
        return false;

    // Copy: the host may erase/invalidate nothing itself, but do not hand it
    // a reference into the node we are about to destroy.
    const std::string owned_title = it->second.title;
    Notify(HostAction::Unmount, owned_title);
    state.entries.erase(it);
    state.order.erase(std::remove(state.order.begin(), state.order.end(), owned_title), state.order.end());
    return true;
}

void Clear()
{
    State& state = S();
    const std::vector<std::string> titles = state.order;
    for (const std::string& title : titles)
        Notify(HostAction::Unmount, title);
    state.entries.clear();
    state.order.clear();
}

std::size_t GetCount()
{
    return S().order.size();
}

bool Has(const std::string& title)
{
    return S().entries.find(title) != S().entries.end();
}

std::string GetTitleAt(std::size_t index)
{
    const std::vector<std::string>& order = S().order;
    return index < order.size() ? order[index] : std::string {};
}

const Entry* Find(const std::string& title)
{
    auto it = S().entries.find(title);
    return it == S().entries.end() ? nullptr : &it->second;
}

bool SetLines(const std::string& title, std::vector<std::string> lines)
{
    Entry* entry = MutableFind(title);
    if (entry == nullptr)
        return false;
    entry->lines = std::move(lines);
    ++entry->revision;
    return true;
}

bool AddButton(const std::string& title, const std::string& label,
               const EditorScriptHooks::Callback& callback)
{
    if (label.empty() || !callback.IsValid())
        return false;
    Entry* entry = MutableFind(title);
    if (entry == nullptr)
        return false;

    // Same replacement rule as EditorScriptPanelModel: re-pushing after a
    // reload replaces the handler instead of stacking a second button.
    auto existing = std::find_if(entry->buttons.begin(), entry->buttons.end(),
                                 [&label](const Button& button) { return button.label == label; });
    if (existing != entry->buttons.end())
        existing->callback = callback;
    else
        entry->buttons.push_back(Button {label, callback});
    ++entry->revision;
    return true;
}

int ClearButtons(const std::string& title)
{
    Entry* entry = MutableFind(title);
    if (entry == nullptr)
        return 0;
    const int removed = static_cast<int>(entry->buttons.size());
    entry->buttons.clear();
    ++entry->revision;
    return removed;
}

bool ClearContent(const std::string& title)
{
    Entry* entry = MutableFind(title);
    if (entry == nullptr)
        return false;
    entry->lines.clear();
    entry->buttons.clear();
    ++entry->revision;
    return true;
}

std::vector<std::string> GetLines(const std::string& title)
{
    const Entry* entry = Find(title);
    return entry == nullptr ? std::vector<std::string> {} : entry->lines;
}

std::vector<Button> GetButtons(const std::string& title)
{
    const Entry* entry = Find(title);
    return entry == nullptr ? std::vector<Button> {} : entry->buttons;
}

std::uint64_t GetRevision(const std::string& title)
{
    const Entry* entry = Find(title);
    return entry == nullptr ? 0 : entry->revision;
}

const Button* FindButton(const std::string& title, const std::string& label)
{
    const Entry* entry = Find(title);
    if (entry == nullptr)
        return nullptr;
    auto it = std::find_if(entry->buttons.begin(), entry->buttons.end(),
                           [&label](const Button& button) { return button.label == label; });
    return it == entry->buttons.end() ? nullptr : &*it;
}
}  // namespace EditorScriptWindowRegistry
