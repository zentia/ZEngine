// =============================================================================
// TexPreview — standalone tool, ZSlate + D3D11, no ZRuntime
// =============================================================================
// The Win32 host, the message pump, DPI handling and font loading used to be
// ~120 lines of local code here -- a copy of what LuaMemPreview,
// ClientProjBranches and ZEnvironmentCollector each also carried, and the
// only copy with *no* DPI support at all (the process was DPI-virtualised, so
// the whole window was bitmap-stretched and the text came out soft).
//
// All of it now lives in ZSlate::FSlateStandaloneApp, so this file is only
// about what is actually TexPreview-specific: the texture widget and the
// command-line path.

#include <ZAppShell/AppMain.h>

#include "ZSlate/App/SlateStandaloneApp.h"
#include "TexPreviewWindow.h"

#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#ifdef _WIN32

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int)
{
    // UTF-8 argv from the wide command line: the CRT's __argv is in the ANSI
    // codepage, which mangles non-ASCII texture paths. Same source the other
    // ZEngine executables use.
    const std::vector<std::string> args = zengine::appshell::CommandLine::Acquire().Utf8();

    std::printf("=== TexPreview (ZSlate + D3D11) ===\n");

    auto window = std::make_shared<TexPreviewWindow>();
    window->Visibility = ZSlate::EVisibility::Visible;
    if (args.size() >= 2)
        window->SetTexture(std::filesystem::path(args[1]));

    ZSlate::FStandaloneAppDesc desc;
    desc.Title = "Texture Preview (ZSlate)";
    desc.Width  = 1024.0f;
    desc.Height = 768.0f;
    desc.Font   = ZSlate::Win32::ESystemFont::Sans;
    desc.AcceptFileDrops = true;
    // Window-class icons. Without them the title bar, Alt-Tab and the taskbar
    // show the system default even though the .rc that z_embed_app_icon() (see
    // CMakeLists.txt) attaches already gave Explorer an icon. IDI_ICON1 is only
    // defined when that .rc was actually embedded.
#ifdef IDI_ICON1
    desc.LargeIconResId = IDI_ICON1;
    desc.SmallIconResId = IDI_ICON1;
#endif

    ZSlate::FSlateStandaloneApp app;
    if (!app.Initialize(desc))
        return 1;

    // Give TexPreviewWindow access to the D3D11 device so it can create GPU
    // textures. Available only after Initialize() has brought the backend up.
    window->SetD3D11Device(app.GetDevice(), app.GetContext());
    window->SetDialogOwner(app.GetHwnd());
    app.SetRootContent(window);

    app.OnDropFile = [window](const std::string& path)
    {
        window->SetTexture(std::filesystem::path(path));
        return true;
    };

    // SlateInputRouter::SetKeyboardFocusWidget is a stub: it clears m_Focused
    // rather than storing a raw pointer. Only the left-button-down edge in
    // ProcessMouse can set focus, and an OnFrame callback calling that stub
    // clears it again on the very next frame. Deliver WM_CHAR to the widget
    // directly so the shortcuts work without any focus dance.
    app.OnChar = [window](unsigned codepoint)
    {
        window->OnKeyChar(codepoint);
        return true;
    };

    return app.Run();
}

#else
int main() { std::printf("TexPreview: Windows + D3D11 only\n"); return 1; }
#endif
