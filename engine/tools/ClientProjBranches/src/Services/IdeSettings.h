#pragma once
// ============================================================================
// IdeSettings — port of ClientProjBranches.CSharp/Services/IdeSettings.cs
//
// %USERPROFILE%\.client_proj_branches\ide_preference.json holds a bare JSON
// string: "VSCode" or "Cursor". Older C++ builds wrote {"ide": "..."} and
// used "CodeBuddy" as the VS Code-flavoured option; both are accepted on load
// and map to "vscode". The C# bare-string shape is what gets written.
// ============================================================================
#include <string>
#include <algorithm>
#include <cctype>

#include "Paths.h"
#include "JsonConfig.h"

namespace ClientProj {
namespace IdeSettings {

inline std::string ToLower(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

// Canonical internal value: "vscode" | "cursor"
inline std::string Normalize(const std::string& raw)
{
    const std::string lower = ToLower(raw);
    if (lower == "cursor") return "cursor";
    // "vscode", "vs code", "code", legacy "codebuddy", "vs" — all VS Code.
    return "vscode";
}

// Display / on-disk value: "VSCode" | "Cursor"
inline std::string CanonicalName(const std::string& internal)
{
    return Normalize(internal) == "cursor" ? "Cursor" : "VSCode";
}

inline std::string Load()
{
    // Preferred (C#) shape: a bare string.
    if (auto value = Json::LoadValueFromFile(Paths::IdePreference()))
    {
        if (value->IsString()) return Normalize(value->AsString());
        if (value->IsObject()) return Normalize(Json::OptStringCI(value->AsObject(), "ide", "vscode"));
    }

    // Legacy object shape.
    const Json::Object legacy = Json::LoadFromFile(Paths::IdePreference());
    return Normalize(Json::OptStringCI(legacy, "ide", "vscode"));
}

inline void Save(const std::string& ide)
{
    // Bare string, same shape as the C# build: "VSCode" / "Cursor".
    Json::SaveStringToFile(Paths::IdePreference(), CanonicalName(ide));
}

} // namespace IdeSettings
} // namespace ClientProj
