#pragma once

// ============================================================================
// EditorScriptWindowRegistry -- runtime-registrable editor windows (#1)
// ============================================================================
//
// Before this, EditorWindowRegistry.cpp held a `const` compile-time table of
// built-in panels: adding a window meant editing engine C++ and rebuilding.
// EditorScriptPanel was explicitly documented as "ONE built-in panel scripts
// fill, not a general create-N-windows API".  This registry is the missing
// second table: editor TypeScript calls
//
//     EditorScriptPanel.RegisterWindow("My Tool", true);
//     EditorScriptPanel.SetWindowLines("My Tool", ["hello"]);
//     EditorScriptPanel.AddWindowButton("My Tool", "Run", "Bootstrap", "OnRun");
//
// and a real dockable EditorWindow appears, with its OWN content (not the
// shared Script Panel model).
//
// Design rules (the same ones that keep EditorScriptHooks testable):
//
//   * Pure C++ data.  No EditorUI / ZSlate / ScriptEnv include, so a headless
//     test links this file alone.  The editor attaches itself through
//     SetHost(); a test attaches a recorder instead.
//   * Callbacks are (module, function) NAMES, not closures -- ScriptEnv can
//     only invoke `module.exports.<fn>()` by name, and a name survives a
//     script reload.
//   * Registration is IDEMPOTENT: re-registering a title refreshes
//     default_open and keeps the content, so OnEditorLoad running twice after
//     a reload cannot duplicate a window.
//   * Built-in titles are reserved.  They are injected by the editor via
//     SetReservedTitles() (which is why this header does not include the
//     built-in registry); a script cannot shadow "Inspector" or "Scene".
//   * Mount/Unmount is delivered to the host BEFORE the entry is erased, so
//     the host can safely use Entry::title.c_str() as a dock title.
//
// Threading: main thread only, like EditorScriptHooks.
// ============================================================================

#include "Editor/Scripting/EditorScriptHooks.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace EditorScriptWindowRegistry
{
    struct Button
    {
        std::string label;
        EditorScriptHooks::Callback callback;
    };

    struct Entry
    {
        std::string title;
        bool default_open {true};
        int window_id {0};  ///< stable id, assigned in registration order
        std::vector<std::string> lines;
        std::vector<Button> buttons;
        std::uint64_t revision {0};  ///< bumped on every content mutation
        bool hosted {false};         ///< Mount was delivered to the host
    };

    enum class HostAction
    {
        Mount,
        Unmount,
    };

    /// The editor attaches here to turn registry rows into real EditorUI
    /// windows.  A headless test attaches a recorder.  `title` is valid for
    /// the duration of the call; Entry::title is stable until Unmount returns.
    using Host = std::function<void(HostAction action, const std::string& title)>;

    // ---- host / reserved titles -------------------------------------------
    void SetReservedTitles(std::vector<std::string> titles);
    void SetHost(Host host);
    void ClearHost();
    /// Number of Mount + Unmount deliveries (diagnostics / headless tests).
    int GetHostCallCount();
    /// Re-issues Mount for rows registered before a host existed (e.g. editor
    /// scripts that initialised before EditorUI).  Returns how many were
    /// mounted.  Idempotent: already-hosted rows are skipped.
    int MountPending();

    // ---- registration ------------------------------------------------------
    /// Rejects an empty or reserved title.  Re-registering an existing title
    /// refreshes default_open and keeps the content (idempotent).
    bool Register(const std::string& title, bool default_open);
    bool Unregister(const std::string& title);
    void Clear();

    std::size_t GetCount();
    bool Has(const std::string& title);
    std::string GetTitleAt(std::size_t index);
    /// nullptr when not registered.  Pointer stays valid until that title is
    /// unregistered (std::map node stability).
    const Entry* Find(const std::string& title);

    // ---- per-window content ------------------------------------------------
    bool SetLines(const std::string& title, std::vector<std::string> lines);
    bool AddButton(const std::string& title, const std::string& label,
                   const EditorScriptHooks::Callback& callback);
    int ClearButtons(const std::string& title);
    bool ClearContent(const std::string& title);
    std::vector<std::string> GetLines(const std::string& title);
    std::vector<Button> GetButtons(const std::string& title);
    std::uint64_t GetRevision(const std::string& title);

    /// nullptr when the window or button does not exist.  Deliberately does
    /// NOT invoke the handler: invoking needs EditorScriptHooks.cpp (which
    /// pulls in ScriptEnv / EditorScriptingManager) and would make a headless
    /// registry test link the whole editor VM.  The script facade does the
    /// Invoke() instead.
    const Button* FindButton(const std::string& title, const std::string& label);
}  // namespace EditorScriptWindowRegistry
