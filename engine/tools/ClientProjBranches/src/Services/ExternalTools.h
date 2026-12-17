#pragma once
#include <string>
#include <cstdlib>
#include <filesystem>
#include <Windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <cctype>
#include <string>
#include <vector>
#include "IdeSettings.h"
namespace fs = std::filesystem;

namespace ClientProj { namespace Tools {

// ---- Integrity-level diagnostics -------------------------------------------
// A Low Mandatory Level label on the exe (or an inherited one from a parent
// directory) makes Windows launch this process with a low-integrity token.
// UIPI then blocks DDE/COM requests to the desktop's Explorer (normally
// medium/high integrity): every ShellExecute/SHOpenFolderAndSelectItems call
// returns ERROR_ACCESS_DENIED (5 / 0x80070005), and an explorer.exe child
// started from here fails DLL initialisation with 0xc0000142.
inline bool IsLowIntegrity() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    DWORD needed = 0;
    GetTokenInformation(token, TokenIntegrityLevel, nullptr, 0, &needed);
    bool low = false;
    if (needed) {
        std::vector<unsigned char> buffer(needed);
        DWORD written = 0;
        if (GetTokenInformation(token, TokenIntegrityLevel, buffer.data(), needed, &written)) {
            auto* label = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(buffer.data());
            if (label->Label.Sid) {
                DWORD rid = *GetSidSubAuthority(label->Label.Sid, 0);
                low = rid < SECURITY_MANDATORY_MEDIUM_RID;
            }
        }
    }
    CloseHandle(token);
    return low;
}

// Last ShellExecute error code, for a truthful status-bar message.
inline int& LastShellError() { static int code = 0; return code; }

// Resolve an exe on PATH
inline std::string ResolveOnPath(const std::string& exeName) {
    char pathEnv[32768]; size_t len;
    if (getenv_s(&len, pathEnv, sizeof(pathEnv), "PATH") != 0) return "";
    std::string path(pathEnv);
    size_t pos = 0;
    while (pos < path.size()) {
        auto next = path.find(';', pos);
        std::string dir = path.substr(pos, next - pos);
        pos = (next == std::string::npos) ? path.size() : next + 1;
        if (dir.empty()) continue;
        auto cand = (fs::path(dir) / exeName).string();
        if (fs::exists(cand)) return cand;
    }
    return "";
}

inline std::string ResolveSvn() {
    auto f = ResolveOnPath("svn.exe");
    if (!f.empty()) return f;
    auto fb = "C:\\Program Files\\TortoiseSVN\\bin\\svn.exe";
    return fs::exists(fb) ? fb : "";
}

inline std::string ResolveGit() {
    auto f = ResolveOnPath("git.exe");
    if (!f.empty()) return f;
    const char* fb[] = {
        "C:\\Program Files\\Git\\cmd\\git.exe",
        "C:\\Program Files\\Git\\bin\\git.exe",
    };
    for (auto p : fb) if (fs::exists(p)) return p;
    return "";
}

inline std::string ResolveUgit() {
    char localAppData[32768]; size_t len;
    if (getenv_s(&len, localAppData, sizeof(localAppData), "LOCALAPPDATA") != 0)
        localAppData[0] = 0;
    std::string local(localAppData);
    for (auto& s : {local + "\\UGit\\bin\\ugit.bat", local + "\\UGit\\bin\\ugit.exe"}) {
        if (fs::exists(s)) return s;
    }
    for (auto s : {"C:\\Program Files\\UGit\\bin\\ugit.bat", "C:\\Program Files\\UGit\\bin\\ugit.exe"}) {
        if (fs::exists(s)) return s;
    }
    return ResolveOnPath("ugit.bat");
}

// VS Code (the real Code.exe, not the CodeBuddy CN fork).
inline std::string ResolveVSCode() {
    // UCRT on this machine (10.0.26100.9711) treats a null required_size as an
    // invalid parameter: getenv_s(nullptr, ...) raises
    // FAST_FAIL_INVALID_ARG (0xc0000409/5) via invoke_watson. Always pass
    // &len and check the result before using the buffer.
    char localAppData[32768]; size_t len;
    if (getenv_s(&len, localAppData, sizeof(localAppData), "LOCALAPPDATA") != 0)
        localAppData[0] = 0;
    std::string local(localAppData);
    const std::vector<std::string> candidates = {
        local + "\\Programs\\Microsoft VS Code\\Code.exe",
        "C:\\Program Files\\Microsoft VS Code\\Code.exe",
        "C:\\Program Files (x86)\\Microsoft VS Code\\Code.exe",
    };
    for (const auto& s : candidates) {
        if (fs::exists(s)) return s;
    }
    auto onPath = ResolveOnPath("Code.exe");
    if (!onPath.empty()) return onPath;
    return ResolveOnPath("code.cmd");
}

inline std::string ResolveTortoiseProc() {
    auto f = ResolveOnPath("TortoiseProc.exe");
    if (!f.empty()) return f;
    auto fb = "C:\\Program Files\\TortoiseSVN\\bin\\TortoiseProc.exe";
    return fs::exists(fb) ? fb : "";
}

// Open a folder in Explorer. Returns false when the shell refused the request
// so callers can put a real error in the status bar instead of claiming success.
//
// Do NOT use ShellExecuteA("open", "explorer.exe", "\"path\"") here: that starts
// a *new* Explorer process in this tool's activation context. On some machines
// (this one included) that process fails DLL initialisation with 0xC0000142
// (STATUS_DLL_INIT_FAILED) and Windows shows an "explorer.exe - Application
// Error" dialog that looks like our tool crashed. Resolving the folder through
// the shell instead lets the existing Explorer session service the request.
inline bool OpenExplorer(const std::string& path) {
    if (path.empty()) return false;

    LastShellError() = 0;
    auto tryVerb = [&path](const char* verb) -> bool {
        HINSTANCE result = ShellExecuteA(nullptr, verb, path.c_str(),
                                         nullptr, nullptr, SW_SHOWNORMAL);
        // ShellExecute returns an error code <= 32 in the HINSTANCE on failure.
        if (reinterpret_cast<INT_PTR>(result) > 32) return true;
        LastShellError() = static_cast<int>(reinterpret_cast<INT_PTR>(result));
        return false;
    };

    if (tryVerb("open"))    return true;
    if (tryVerb("explore")) return true;
    return false;
}

inline void OpenUrl(const std::string& url) {
    ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOW);
}

inline std::string ResolveCursor() {
    // Same UCRT invalid-parameter rule as ResolveVSCode().
    char localAppData[32768]; size_t len;
    if (getenv_s(&len, localAppData, sizeof(localAppData), "LOCALAPPDATA") != 0)
        localAppData[0] = 0;
    std::string local(localAppData);
    for (auto s : {local + "\\Programs\\Cursor\\Cursor.exe",
                   local + "\\Programs\\cursor\\Cursor.exe"}) {
        if (fs::exists(s)) return s;
    }
    return ResolveOnPath("Cursor.exe");
}

// Open a folder in a *specific* IDE ("cursor" or "vscode"). The optional IDE
// preference only decides the default; callers can pass an explicit one so
// both IDEs stay reachable without changing the preference first.
inline bool OpenInIdeWith(const std::string& ide, const std::string& folderPath) {
    if (folderPath.empty()) return false;
    const bool cursor = IdeSettings::Normalize(ide) == "cursor";

    auto launch = [&folderPath](const std::string& exe) -> bool {
        if (exe.empty()) return false;
        HINSTANCE result = ShellExecuteA(nullptr, "open", exe.c_str(),
                                         ("\"" + folderPath + "\"").c_str(),
                                         nullptr, SW_SHOW);
        if (reinterpret_cast<INT_PTR>(result) > 32) return true;
        LastShellError() = static_cast<int>(reinterpret_cast<INT_PTR>(result));
        return false;
    };

    LastShellError() = 0;
    const std::string primary  = cursor ? ResolveCursor() : ResolveVSCode();
    const std::string fallback = cursor ? ResolveVSCode() : ResolveCursor();
    if (launch(primary))  return true;
    if (launch(fallback)) return true;   // chosen IDE missing — use the other

    // Neither IDE installed: at least show the folder.
    OpenExplorer(folderPath);
    return false;
}

inline bool OpenInIde(const std::string& folderPath) {
    // Single source of truth for the preference (C#-compatible storage).
    return OpenInIdeWith(IdeSettings::Load(), folderPath);
}

inline void OpenPowerShellConsole(const std::string& workingDir, const std::string& command, const std::string& title) {
    std::string escDir = workingDir;
    for (size_t p = 0; (p = escDir.find('\'', p)) != std::string::npos; p += 2)
        escDir.insert(p, "'");
    std::string escCmd = command;
    for (size_t p = 0; (p = escCmd.find('"', p)) != std::string::npos; p += 2)
        escCmd.insert(p, "\\");

    std::string args = "-NoExit -NoProfile -Command \"Set-Location -LiteralPath '" + escDir + "'; " + escCmd + "; Write-Host ''; Write-Host 'Done. Press Enter to close.' -ForegroundColor Yellow; [void](Read-Host)\"";
    ShellExecuteA(nullptr, "open", "powershell.exe", args.c_str(), nullptr, SW_SHOW);
}

inline bool IsExistingDirectory(const std::string& path) {
    if (path.empty()) return false;
    std::error_code ec;
    return fs::is_directory(path, ec);
}

inline std::string QuotePath(const std::string& path) { return "\"" + path + "\""; }

// Port of C# SvnActions.RunTortoiseVerb: TortoiseProc with /closeonend:0,
// falling back to a visible PowerShell console running svn.exe when
// TortoiseSVN is not installed (only update / cleanup / log have that
// fallback in the C# version too).
inline bool RunTortoiseVerb(const std::string& workingCopy,
                            const std::string& command,
                            const std::string& extraArgs = "",
                            const std::string& svnArgs   = "")
{
    if (!IsExistingDirectory(workingCopy)) return false;

    const std::string tortoise = ResolveTortoiseProc();
    if (!tortoise.empty() && fs::exists(tortoise)) {
        std::string args = "/command:" + command + " /path:" + QuotePath(workingCopy);
        if (!extraArgs.empty()) args += " " + extraArgs;
        args += " /closeonend:0";
        ShellExecuteA(nullptr, "open", tortoise.c_str(), args.c_str(), nullptr, SW_SHOW);
        return true;
    }

    const std::string svn = ResolveSvn();
    if (svn.empty()) return false;

    const std::string body = "& '" + svn + "' "
                           + (svnArgs.empty() ? command : svnArgs)
                           + " '" + workingCopy + "'";
    OpenPowerShellConsole(workingCopy, body, "SVN " + command);
    return true;
}

inline void OpenTortoiseProc(const std::string& command, const std::string& path) {
    RunTortoiseVerb(path, command);
}

inline void OpenTortoiseLog(const std::string& path) {
    RunTortoiseVerb(path, "log", "", "log -l 20");
}

// HEAD / BASE / PREV / COMMITTED, or a positive integer (C# UpdateToRevision).
inline bool IsValidSvnRevision(const std::string& revision) {
    if (revision.empty()) return false;

    std::string upper;
    upper.reserve(revision.size());
    for (char c : revision) upper += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (upper == "HEAD" || upper == "BASE" || upper == "PREV" || upper == "COMMITTED") return true;

    try {
        if (std::stoll(revision) > 0) return true;
    } catch (...) { /* not a number */ }
    return false;
}

inline void KillProcess(const std::string& name) {
    std::string cmd = "taskkill /f /im " + name + " 2>nul";
    system(cmd.c_str());
}

// ============================================================================
// Working-copy relative launchers (C# SvnActions)
// ============================================================================

// ShellExecute "open" with the working directory set to the file's folder —
// what C# does for .sln files and standalone tools alike.
inline bool LaunchFile(const std::string& file) {
    if (file.empty() || !fs::exists(file)) return false;

    const std::string directory = fs::path(file).parent_path().string();
    const HINSTANCE result = ShellExecuteA(nullptr, "open", file.c_str(), nullptr,
                                           directory.empty() ? nullptr : directory.c_str(), SW_SHOW);
    return reinterpret_cast<intptr_t>(result) > 32;
}

// Resolves <workingCopy>/<relative> and launches it.
inline bool LaunchInWorkingCopy(const std::string& workingCopy, const std::string& relative) {
    if (!IsExistingDirectory(workingCopy)) return false;
    return LaunchFile((fs::path(workingCopy) / relative).string());
}

// Visual Studio solution launchers were removed: the user works with Cursor
// and VS Code only.

// <wc>\Tools\ProtobufDatabin\Tools\DataTableConvGUI.exe
inline bool OpenDataBin(const std::string& workingCopy) {
    return LaunchInWorkingCopy(workingCopy, "Tools/ProtobufDatabin/Tools/DataTableConvGUI.exe");
}

// <wc>\Tools\PerfTools\PerfToolsPlus\perftools_gui.exe
inline bool OpenPerfTools(const std::string& workingCopy) {
    return LaunchInWorkingCopy(workingCopy, "Tools/PerfTools/PerfToolsPlus/perftools_gui.exe");
}

// <wc>\KillUnity.bat
inline bool RunKillUnityScript(const std::string& workingCopy) {
    return LaunchInWorkingCopy(workingCopy, "KillUnity.bat");
}

// The a_*Unity*Win*.bat launcher sitting in the working copy root.
inline bool OpenUnityLauncher(const std::string& workingCopy) {
    if (!IsExistingDirectory(workingCopy)) return false;

    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(workingCopy, ec)) {
        if (!entry.is_regular_file()) continue;

        const std::string name = entry.path().filename().string();
        if (name.size() < 4 || name.compare(name.size() - 4, 4, ".bat") != 0) continue;

        std::string lower;
        for (char c : name) lower += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

        // a_*unity*win*.bat
        if (lower.compare(0, 2, "a_") != 0) continue;
        if (lower.find("unity") == std::string::npos) continue;
        if (lower.rfind("win") == std::string::npos || lower.rfind("win") < lower.find("unity")) continue;

        return LaunchFile(entry.path().string());
    }
    return false;
}

// ============================================================================
// Shell context-menu verbs (C# ShellMenuInvoker)
// ============================================================================

// Builds the shell context menu for `path` and invokes the first entry whose
// display text matches one of `verbNames` (accelerator "&" and case ignored).
// This is how "Create CodeReview" is reached — it is a TortoiseSVN-style shell
// extension, not an executable.
inline bool InvokeShellVerb(const std::string& path,
                            const std::vector<std::string>& verbNames,
                            std::string* outError = nullptr) {
    if (path.empty() || verbNames.empty()) return false;

    const HRESULT coInit = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool    coOwned = SUCCEEDED(coInit);

    bool        invoked = false;
    std::string error;

    auto toLower = [](const std::string& value) {
        std::string out;
        out.reserve(value.size());
        for (char c : value) out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return out;
    };

    std::vector<std::string> wanted;
    for (const auto& name : verbNames) wanted.push_back(toLower(name));

    if (PIDLIST_ABSOLUTE pidl = ILCreateFromPathA(path.c_str()))
    {
        IShellFolder*  parent = nullptr;
        LPCITEMIDLIST  child  = nullptr;

        HRESULT hr = SHBindToParent(pidl, IID_IShellFolder,
                                    reinterpret_cast<void**>(&parent), &child);
        if (FAILED(hr) || !parent) error = "SHBindToParent failed.";

        IContextMenu* contextMenu = nullptr;
        if (parent)
        {
            hr = parent->GetUIObjectOf(nullptr, 1, &child, IID_IContextMenu, nullptr,
                                       reinterpret_cast<void**>(&contextMenu));
            if (FAILED(hr) || !contextMenu) error = "No shell context menu for this path.";
        }

        if (contextMenu)
        {
            if (HMENU menu = CreatePopupMenu())
            {
                constexpr UINT idFirst = 1;
                hr = contextMenu->QueryContextMenu(menu, 0, idFirst, 0x7FFF, CMF_NORMAL);

                if (SUCCEEDED(hr))
                {
                    const int count = GetMenuItemCount(menu);
                    for (int i = 0; i < count && !invoked; ++i)
                    {
                        wchar_t label[256] = {};
                        if (!GetMenuStringW(menu, i, label, 256, MF_BYPOSITION)) continue;
                        if (label[0] == L'\0') continue;

                        const int narrow = WideCharToMultiByte(CP_UTF8, 0, label, -1,
                                                               nullptr, 0, nullptr, nullptr);
                        if (narrow <= 1) continue;

                        std::string display(static_cast<size_t>(narrow) - 1, '\0');
                        WideCharToMultiByte(CP_UTF8, 0, label, -1,
                                            display.data(), narrow, nullptr, nullptr);

                        // Drop the "&" accelerator markers.
                        std::string plain;
                        for (char c : display) if (c != '&') plain += c;
                        const std::string plainLower = toLower(plain);

                        bool matched = false;
                        for (const auto& name : wanted)
                            if (plainLower == name) { matched = true; break; }
                        if (!matched) continue;

                        const UINT id = GetMenuItemID(menu, i);
                        if (id == static_cast<UINT>(-1)) continue;

                        CMINVOKECOMMANDINFO info = { sizeof(info) };
                        info.lpVerb = reinterpret_cast<LPCSTR>(MAKEINTRESOURCEA(id - idFirst));
                        info.nShow  = SW_SHOWNORMAL;

                        invoked = SUCCEEDED(contextMenu->InvokeCommand(&info));
                        if (!invoked) error = "The shell command refused to run.";
                    }
                }
                DestroyMenu(menu);
            }
            contextMenu->Release();
        }

        if (parent) parent->Release();
        CoTaskMemFree(pidl);
    }
    else
    {
        error = "Not a valid shell path: " + path;
    }

    if (coOwned) CoUninitialize();
    if (!invoked && outError) *outError = error;
    return invoked;
}

// C# SvnActions.CreateCodeReview.
inline bool CreateCodeReview(const std::string& workingCopy, std::string* outError = nullptr) {
    if (!IsExistingDirectory(workingCopy)) {
        if (outError) *outError = "Not an existing working copy: " + workingCopy;
        return false;
    }
    return InvokeShellVerb(workingCopy,
        { "Create CodeReview...", "Create CodeReview", "CreateCodeReview" }, outError);
}

} }
