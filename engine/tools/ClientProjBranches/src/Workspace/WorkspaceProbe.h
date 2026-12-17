#pragma once
// ============================================================================
// Workspace/WorkspaceProbe.h
//
// The old UI had two independent views: "Branches" listed SVN working copies
// (paths.json) and "Git" listed hand-added git repos (git_repos.json). On this
// machine neither shape matches reality: every drive has an OSGame / OSGame1
// workspace directory containing BOTH a project (Client_proj, SVN) and an
// engine (unity-engine-source, Git), paired by construction.
//
// This probe makes the workspace directory the unit of a row. It discovers the
// workspaces, then reads the project's SVN branch/revision and the engine's
// git branch/HEAD with plain file IO where possible so a refresh stays fast.
// ============================================================================

#include "../Svn/SvnProbe.h"
#include "../Services/Paths.h"
#include "../Services/JsonConfig.h"
#include "../Services/BranchPathsStore.h"

#include <Windows.h>
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace ClientProj { namespace WorkspaceProbe {

namespace fs = std::filesystem;

// One row in the merged Workspaces table.
struct Row
{
    std::string Drive;          // "E"
    std::string Root;           // "E:\\OSGame1"  — the row's identity
    std::string ProjectPath;    // "E:\\OSGame1\\Client_proj"
    std::string EnginePath;     // "E:\\OSGame1\\unity-engine-source"

    std::string ProjType;       // trunk / branches / tags / unknown
    std::string ProjBranch;     // OSPub_S2_20261106
    std::string ProjRevision;   // 877950
    std::string ProjRelativeUrl;

    std::string EngineBranch;   // osgame/osgame_s2_tsf
    std::string EngineHead;     // short hash of HEAD

    bool HasProject = false;
    bool HasEngine  = false;

    // Everything the Filter box should be able to match.
    std::string FilterText() const
    {
        return Drive + " " + Root + " " + ProjectPath + " " + EnginePath + " "
             + ProjType + " " + ProjBranch + " " + ProjRevision + " "
             + ProjRelativeUrl + " " + EngineBranch + " " + EngineHead;
    }
};

inline std::string Lower(std::string s)
{
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

inline std::string Trim(std::string s)
{
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ' || s.back() == '\t'))
        s.pop_back();
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return {};
    return s.substr(b);
}

// OSGame, OSGame1, OSGame2 … but not unity-engine-source-backup style folders.
inline bool IsWorkspaceName(const std::string& name)
{
    const std::string lower = Lower(name);
    return lower.rfind("osgame", 0) == 0 && lower.find("backup") == std::string::npos;
}

inline std::string NormalizeRoot(const std::string& path)
{
    std::error_code ec;
    fs::path p = fs::absolute(fs::path(path), ec);
    if (ec) return path;
    p = p.lexically_normal();
    std::string s = p.string();
    while (s.size() > 3 && (s.back() == '\\' || s.back() == '/')) s.pop_back();
    return s;
}

inline void AppendUnique(std::vector<std::string>& out, const std::string& path)
{
    if (path.empty()) return;
    const std::string norm  = NormalizeRoot(path);
    const std::string lower = Lower(norm);
    for (const auto& existing : out)
        if (Lower(existing) == lower) return;
    out.push_back(norm);
}

inline void SortRoots(std::vector<std::string>& roots)
{
    std::sort(roots.begin(), roots.end(), [](const std::string& a, const std::string& b) {
        return Lower(a) < Lower(b);
    });
}

// Enumerate OSGame* workspace folders in the root of every logical drive.
inline std::vector<std::string> AutoDiscover()
{
    std::vector<std::string> found;
    const DWORD drives = GetLogicalDrives();
    for (char d = 'C'; d <= 'Z'; ++d)
    {
        if (!(drives & (1u << (d - 'A')))) continue;
        const fs::path root = std::string(1, d) + ":\\";
        std::error_code ec;
        fs::directory_iterator it(root, ec);
        if (ec) continue;
        for (const auto& entry : it)
        {
            if (!entry.is_directory(ec)) continue;
            const std::string name = entry.path().filename().string();
            if (IsWorkspaceName(name)) AppendUnique(found, entry.path().string());
        }
    }
    SortRoots(found);
    return found;
}

// Explicit workspaces.json (bare JSON array of strings). When it exists it is
// authoritative: Auto-Detect is then the only way to pull in new workspaces.
inline bool HasExplicitConfig()
{
    std::error_code ec;
    return fs::exists(Paths::Workspaces(), ec);
}

inline std::vector<std::string> LoadConfigured()
{
    std::vector<std::string> roots;
    if (HasExplicitConfig())
    {
        for (const auto& value : Json::LoadArrayFromFile(Paths::Workspaces()))
            if (value && value->IsString()) AppendUnique(roots, value->AsString());
        SortRoots(roots);
        return roots;
    }

    // Legacy paths.json holds Client_proj directories. Their parent is exactly
    // the workspace root this view is based on.
    for (const std::string& path : BranchPathsStore::Load())
    {
        fs::path p(path);
        if (Lower(p.filename().string()) == "client_proj") p = p.parent_path();
        AppendUnique(roots, p.string());
    }
    SortRoots(roots);
    return roots;
}

inline void SaveConfigured(const std::vector<std::string>& roots)
{
    Json::Array array;
    array.reserve(roots.size());
    std::vector<std::string> ordered = roots;
    SortRoots(ordered);
    for (const auto& root : ordered)
        array.push_back(std::make_shared<Json::Value>(root));
    Json::SaveArrayToFile(Paths::Workspaces(), array);
}

// Roots to scan: explicit config wins, otherwise legacy config + auto-discovery.
inline std::vector<std::string> Roots()
{
    std::vector<std::string> roots = LoadConfigured();
    if (!HasExplicitConfig())
        for (const auto& found : AutoDiscover()) AppendUnique(roots, found);
    SortRoots(roots);

    std::vector<std::string> existing;
    std::error_code ec;
    for (const auto& root : roots)
        if (fs::is_directory(root, ec)) existing.push_back(root);
    return existing;
}

// Case-insensitive child-directory lookup (F:\\OSGame1 uses "Client_Proj").
inline std::string FindChildDir(const std::string& root, const std::string& lowerName)
{
    std::error_code ec;
    fs::directory_iterator it(root, ec);
    if (ec) return {};
    for (const auto& entry : it)
    {
        if (!entry.is_directory(ec)) continue;
        if (Lower(entry.path().filename().string()) == lowerName)
            return entry.path().string();
    }
    return {};
}

inline std::string ReadFirstLine(const fs::path& file)
{
    std::ifstream in(file);
    std::string line;
    if (!in) return {};
    std::getline(in, line);
    return Trim(std::move(line));
}

// Resolve .git (directory, or a "gitdir: ..." file used by worktrees/submodules).
inline fs::path ResolveGitDir(const std::string& repoPath)
{
    const fs::path dot = fs::path(repoPath) / ".git";
    std::error_code ec;
    if (fs::is_directory(dot, ec)) return dot;
    if (!fs::is_regular_file(dot, ec)) return {};

    const std::string line = ReadFirstLine(dot);
    const std::string prefix = "gitdir:";
    if (Lower(line).rfind(prefix, 0) != 0) return {};
    std::string target = Trim(line.substr(prefix.size()));
    fs::path p(target);
    if (p.is_relative()) p = fs::path(repoPath) / p;
    return p.lexically_normal();
}

// Pure file IO: no git.exe process, no 15s timeouts. Returns the branch name
// and a short HEAD hash (also works for a detached HEAD).
inline void ReadGitHead(const std::string& repoPath, std::string& outBranch, std::string& outHead)
{
    outBranch.clear();
    outHead.clear();
    const fs::path gitDir = ResolveGitDir(repoPath);
    if (gitDir.empty()) return;

    const std::string head = ReadFirstLine(gitDir / "HEAD");
    if (head.empty()) return;

    const std::string refPrefix = "ref: refs/heads/";
    if (head.rfind(refPrefix, 0) == 0)
    {
        outBranch = head.substr(refPrefix.size());
        const std::string hash = ReadFirstLine(gitDir / "refs" / "heads" / fs::path(outBranch));
        if (!hash.empty()) outHead = hash.substr(0, 8);
        else
        {
            // Packed refs: "<hash> refs/heads/<branch>".
            std::ifstream in(gitDir / "packed-refs");
            std::string line;
            const std::string wanted = "refs/heads/" + outBranch;
            while (std::getline(in, line))
            {
                const std::string t = Trim(line);
                if (t.size() > 41 && t.substr(41) == wanted)
                {
                    outHead = t.substr(0, 8);
                    break;
                }
            }
        }
    }
    else
    {
        outBranch = "(detached HEAD)";
        outHead = head.substr(0, 8);
    }
}

inline Row Probe(const std::string& root)
{
    Row row;
    row.Root  = NormalizeRoot(root);
    row.Drive = row.Root.empty() ? std::string() : row.Root.substr(0, 1);

    // ---- Project: Client_proj (SVN) ----
    row.ProjectPath = FindChildDir(row.Root, "client_proj");
    std::error_code ec;
    if (!row.ProjectPath.empty())
    {
        row.HasProject = true;
        if (fs::is_directory(fs::path(row.ProjectPath) / ".svn", ec))
        {
            const Svn::SvnItem info = Svn::GetSvnInfo(row.ProjectPath);
            row.ProjType        = info.BranchType;
            row.ProjBranch      = info.BranchName;
            row.ProjRevision    = info.Revision;
            row.ProjRelativeUrl = info.RelativeUrl;
            if (row.ProjBranch.empty()) row.ProjBranch = "(svn info failed)";
        }
        else
        {
            row.ProjType   = "-";
            row.ProjBranch = "(not an SVN working copy)";
        }
    }

    // ---- Engine: unity-engine-source (Git) ----
    row.EnginePath = FindChildDir(row.Root, "unity-engine-source");
    if (!row.EnginePath.empty())
    {
        row.HasEngine = true;
        if (!ResolveGitDir(row.EnginePath).empty())
            ReadGitHead(row.EnginePath, row.EngineBranch, row.EngineHead);
        if (row.EngineBranch.empty()) row.EngineBranch = "(not a git repo)";
    }

    return row;
}

inline std::vector<Row> Scan(const std::vector<std::string>& roots)
{
    std::vector<Row> rows;
    rows.reserve(roots.size());
    for (const auto& root : roots) rows.push_back(Probe(root));
    return rows;
}

} } // namespace ClientProj::WorkspaceProbe
