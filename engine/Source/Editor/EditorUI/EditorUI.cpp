#include "EditorUI.h"

#include "Editor/EditorInputManager/EditorInputManager.h"
#include "Editor/EditorLayout/DefaultLayout/DefaultLayout.h"
#include "Editor/EditorLayout/EditorLayoutWindowIds.h"
#include "Editor/EditorSceneManager/EditorSceneManager.h"
#include "Editor/EditorScenePlacement/EditorScenePlacement.h"
#include "Editor/FloatingPanel/FloatingPanelManager.h"
#include "Editor/EditorUI/EditorWindowRegistry.h"
#include "Editor/Scripting/EditorScriptWindowRegistry.h"  // runtime script windows (#1)
#include "Editor/EditorWindow/EditorWindow.h"
#include "Editor/EditorWindow/ZSlateConsoleWindow/ZSlateConsoleWindow.h"
#include "Editor/EditorWindow/ZSlateScriptPanelWindow/ZSlateScriptPanelWindow.h"
#include "Editor/EditorWindow/ZSlateContentBrowserWindow/ZSlateContentBrowserWindow.h"
#include "Editor/Menu/MenuController.h"
#include "Editor/Platform/Interface/GUIView.h"
#include "Editor/Render/Pass/EditorUIPass.h"
#include "Runtime/Core/Base/Factory.h"
#include "Runtime/Core/Base/Macro.h"
#include "Runtime/Function/Framework/Component/Mesh/MeshRenderer.h"
#include "Runtime/Function/Framework/Component/Transform/Transform.h"
#include "Runtime/Function/Framework/Level/Level.h"
#include "Runtime/Function/Input/InputSystem.h"
#include "Runtime/Function/Render/RenderCamera.h"
#include "Runtime/Function/Render/RenderPass.h"
#include "Runtime/Function/Render/RenderPipelineBase.h"
#include "Runtime/Function/Render/RenderSystem.h"
#include "Runtime/Function/Render/RenderingThread/RenderingThread.h"
#include "Runtime/Function/Render/WindowSystem.h"
#include "Runtime/Platform/Path/Path.h"
#include "Runtime/Project/ProjectInfo.h"
#include "Runtime/Resource/Asset/AssetManager.h"
#include "ZSlate/Widgets/SMenu.h"
#include "Runtime/Resource/Config/ConfigManager.h"

#include <stb_image.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace
{
    EditorUIPass* AsEditorUIPass(RenderPassBase* pass)
    {
        return static_cast<EditorUIPass*>(pass);
    }

#ifdef _WIN32
    // Box filter down to an icon-sized square. stb_image only decodes; the sizes
    // Windows wants for a window icon (SM_CXICON / SM_CXSMICON) are far smaller
    // than the source PNG, and handing CreateIconIndirect a 512x512 bitmap would
    // build a 1 MB icon that the shell then has to scale itself.
    std::vector<unsigned char> ResizeRgba(const unsigned char* source,
                                          int source_width,
                                          int source_height,
                                          int size)
    {
        std::vector<unsigned char> out(static_cast<size_t>(size) * size * 4);
        for (int y = 0; y < size; ++y)
        {
            const int top = y * source_height / size;
            const int bottom = std::max(top + 1, (y + 1) * source_height / size);
            for (int x = 0; x < size; ++x)
            {
                const int left = x * source_width / size;
                const int right = std::max(left + 1, (x + 1) * source_width / size);
                unsigned int sum[4] = {0, 0, 0, 0};
                unsigned int count = 0;
                for (int sy = top; sy < bottom; ++sy)
                {
                    for (int sx = left; sx < right; ++sx)
                    {
                        const unsigned char* pixel = source + (static_cast<size_t>(sy) * source_width + sx) * 4;
                        sum[0] += pixel[0];
                        sum[1] += pixel[1];
                        sum[2] += pixel[2];
                        sum[3] += pixel[3];
                        ++count;
                    }
                }
                unsigned char* target = &out[(static_cast<size_t>(y) * size + x) * 4];
                for (int channel = 0; channel < 4; ++channel)
                {
                    target[channel] = static_cast<unsigned char>(sum[channel] / count);
                }
            }
        }
        return out;
    }

    // Wrap RGBA pixels in an HICON. Windows icons are 32bpp BGRA, hence the swap.
    HICON MakeIcon(const unsigned char* rgba, int size)
    {
        // Negative height = top-down rows, so stb_image's order needs no flip.
        BITMAPV5HEADER header = {};
        header.bV5Size = sizeof(header);
        header.bV5Width = size;
        header.bV5Height = -size;
        header.bV5Planes = 1;
        header.bV5BitCount = 32;
        header.bV5Compression = BI_RGB;

        void* bits = nullptr;
        HBITMAP colour = CreateDIBSection(nullptr, reinterpret_cast<BITMAPINFO*>(&header), DIB_RGB_COLORS, &bits, nullptr, 0);
        if (colour == nullptr || bits == nullptr)
        {
            if (colour != nullptr) DeleteObject(colour);
            return nullptr;
        }

        const size_t pixels = static_cast<size_t>(size) * size;
        auto* target = static_cast<unsigned char*>(bits);
        for (size_t i = 0; i < pixels; ++i)
        {
            target[i * 4 + 0] = rgba[i * 4 + 2];  // B
            target[i * 4 + 1] = rgba[i * 4 + 1];  // G
            target[i * 4 + 2] = rgba[i * 4 + 0];  // R
            target[i * 4 + 3] = rgba[i * 4 + 3];  // A
        }

        // A 1bpp mask of zeroes: every pixel opaque, alpha from the colour bitmap.
        HBITMAP mask = CreateBitmap(size, size, 1, 1, nullptr);
        ICONINFO info = {};
        info.fIcon = TRUE;
        info.hbmMask = mask;
        info.hbmColor = colour;
        HICON icon = CreateIconIndirect(&info);
        DeleteObject(mask);
        DeleteObject(colour);
        return icon;
    }

    // LoadImage() cannot decode a PNG -- IMAGE_ICON reads .ico/.cur only -- so the
    // two PNGs named by BigIconFile/SmallIconFile in ZEditor.ini never loaded and
    // this path always fell through to the warning below. Decode with stb_image,
    // which the editor already links for its texture previews.
    HICON LoadIconFromPngFile(const std::string& path, int size)
    {
        int width = 0;
        int height = 0;
        unsigned char* pixels = stbi_load(path.c_str(), &width, &height, nullptr, 4);
        if (pixels == nullptr) return nullptr;
        const std::vector<unsigned char> scaled = ResizeRgba(pixels, width, height, size);
        stbi_image_free(pixels);
        return MakeIcon(scaled.data(), size);
    }
#endif

    void LoadWindowIcons(void* nativeWindowHandle, const std::string& big_icon_path, const std::string& small_icon_path)
    {
#ifdef _WIN32
        HWND hwnd = static_cast<HWND>(nativeWindowHandle);
        if (hwnd == nullptr) return;

        // ICON_BIG wants SM_CXICON (32 by default) and ICON_SMALL wants SM_CXSMICON
        // (16). Asking for 0 -- which LoadImage took as "system default" -- handed
        // the same size to both, so the two files were never actually distinct.
        HICON bigIcon = LoadIconFromPngFile(big_icon_path, GetSystemMetrics(SM_CXICON));
        HICON smallIcon = LoadIconFromPngFile(small_icon_path, GetSystemMetrics(SM_CXSMICON));

        if (bigIcon)
        {
            SendMessage(hwnd, WM_SETICON, ICON_BIG, (LPARAM)bigIcon);
        }
        if (smallIcon)
        {
            SendMessage(hwnd, WM_SETICON, ICON_SMALL, (LPARAM)smallIcon);
        }

        if (!bigIcon && !smallIcon)
        {
            LOG_WARNING(ZEditor,
                        "EditorUI: failed to load window icons (big='{}' small='{}'); continuing without custom icon",
                        big_icon_path,
                        small_icon_path);
        }
#else
        (void)nativeWindowHandle; (void)big_icon_path; (void)small_icon_path;
        LOG_INFO(ZEditor, "EditorUI: window icon loading not implemented on this platform");
#endif
    }

    // ------------------------------------------------------------------------
    // Runtime script windows (#1): turn EditorScriptWindowRegistry rows into
    // REAL dockable EditorUI windows.  Before this, the built-in descriptor
    // table was compile-time const and editor scripts could only push content
    // into one shared "Script Panel".
    //
    // The dock title is Entry::title.c_str() -- a stable pointer into the
    // registry's std::map node.  Unmount destroys the window BEFORE the host
    // erases that node, so the raw const char* never dangles while in use.
    // ------------------------------------------------------------------------
    void InstallScriptWindowHost(EditorUI& ui)
    {
        using namespace EditorScriptWindowRegistry;

        std::vector<std::string> reserved;
        for (const EditorWindowDescriptor& descriptor : EditorWindowRegistry::GetBuiltinDescriptors())
        {
            if (descriptor.dock_title != nullptr)
                reserved.emplace_back(descriptor.dock_title);
        }
        SetReservedTitles(std::move(reserved));

        SetHost([&ui](HostAction action, const std::string& title) {
            if (action == HostAction::Mount)
            {
                const Entry* entry = Find(title);
                if (entry == nullptr)
                    return;
                EditorWindowDescriptor descriptor;
                descriptor.dock_title = entry->title.c_str();
                descriptor.default_open = entry->default_open;
                descriptor.category = EditorWindowCategory::General;
                // type_id stays typeid(void): a script window is addressed by
                // title, never by C++ type.
                const char* key = entry->title.c_str();
                descriptor.factory = [key](EditorUI* owner) -> EditorWindow* {
                    return MemoryManager::CreateObject<ZSlateScriptPanelWindow>(owner, key);
                };
                ui.RegisterEditorWindow(descriptor);
            }
            else
            {
                ui.UnregisterEditorWindow(title.c_str());
            }
        });

        // Scripts that registered before EditorUI existed still get a window.
        MountPending();
    }
}  // namespace

EditorUI::EditorUI()
{
    m_MenuController = std::make_shared<MenuController>(this);
    m_EditorLayout = MemoryManager::CreateObject<DefaultLayout>(this);
}

EditorUI::~EditorUI()
{
    FloatingPanelManager::Get().Shutdown();
    UnregisterAllEditorWindow();
    if (m_EditorLayout != nullptr)
    {
        MemoryManager::DestroyObject(m_EditorLayout);
        m_EditorLayout = nullptr;
    }
}

void EditorUI::ShowEditorUI()
{
    m_MenuController->BeginGUI();
    m_MenuController->OnGUI();
    m_MenuController->EndGUI();

    if (m_EditorLayout != nullptr)
    {
        m_EditorLayout->DrawDialogs();
    }

    for (const auto& editor_window : m_EditorWindows)
    {
        auto state = editor_window->BeginGUI();
        if (state == EditorWindowState::Closed)
            continue;
        if (state == EditorWindowState::Opened)
            editor_window->OnGUI();
        editor_window->EndGUI();
    }
    GUIView::RepaintAll(true);
}

void EditorUI::BuildEditorWindowZSlateMenu(ZSlate::SMenu& parent, bool exclude_package_manager, float scale)
{
    auto category_for_title = [](const char* title) -> EditorWindowCategory {
        for (const EditorWindowDescriptor& descriptor : EditorWindowRegistry::GetBuiltinDescriptors())
        {
            if (title != nullptr && descriptor.dock_title != nullptr && std::string(title) == descriptor.dock_title)
            {
                return descriptor.category;
            }
        }
        return EditorWindowCategory::General;
    };

    static constexpr EditorWindowCategory kCategoryOrder[] = {EditorWindowCategory::General,
                                                              EditorWindowCategory::Scene,
                                                              EditorWindowCategory::Animation,
                                                              EditorWindowCategory::Package};

    auto category_label = [](EditorWindowCategory category) -> const char* {
        switch (category)
        {
            case EditorWindowCategory::Scene: return "Scene";
            case EditorWindowCategory::Animation: return "Animation";
            case EditorWindowCategory::Package: return "Package";
            case EditorWindowCategory::General:
            default: return "General";
        }
    };

    auto editor_windows = GetEditorWindows();
    std::sort(editor_windows.begin(),
              editor_windows.end(),
              [](const EditorWindow* lhs, const EditorWindow* rhs) { return std::string(lhs->m_Title) < std::string(rhs->m_Title); });

    for (const EditorWindowCategory category : kCategoryOrder)
    {
        std::vector<EditorWindow*> windows_in_category;
        for (EditorWindow* editor_window : editor_windows)
        {
            if (exclude_package_manager &&
                std::string(editor_window->m_Title) == EditorLayoutWindowIds::kPackageManager)
            {
                continue;
            }
            if (category_for_title(editor_window->m_Title) != category)
            {
                continue;
            }
            windows_in_category.push_back(editor_window);
        }

        if (windows_in_category.empty())
        {
            continue;
        }

        std::shared_ptr<ZSlate::SMenu> sub = parent.AddSubMenu(category_label(category), scale);
        for (EditorWindow* editor_window : windows_in_category)
        {
            sub->AddCheckItem(editor_window->m_Title, editor_window->m_Open,
                              [editor_window]() { editor_window->m_Open = !editor_window->m_Open; }, scale);
        }
    }
}

void EditorUI::ShowEditorWindowDock()
{
    if (m_EditorLayout != nullptr)
    {
        m_EditorLayout->OnGUI();
    }
}

bool EditorUI::Initialize()
{
    // The editor no longer creates an ImGui context on any platform: the dock
    // host, panels and overlay are native ZSlate, and the macOS render path
    // (EditorUIPassMacOS.mm) no longer rasterizes ImGui draw data either. Text
    // (including CJK) is rasterized by the native ZFontAtlas. The Profiler tool
    // still uses ImGui, but owns its own context independently.

    // setup window icon
    LoadWindowIcons(GET_SYSTEM(WindowSystem)->GetNativeWindowHandle(),
                    GET_SYSTEM(ConfigManager)->GetEditorBigIconPath().generic_string(),
                    GET_SYSTEM(ConfigManager)->GetEditorSmallIconPath().generic_string());
    RegisterAllEditorWindow();

    // Editor tear-off (true OS multi-window): the manager detaches panels into
    // their own swapchain-backed OS windows. Resolve the EditorUI now so menu /
    // drag entry points can request a float.
    FloatingPanelManager::Get().Initialize(this);

    // 创建 Editor 专属的 ImGui UI Pass
    auto render_system = GET_SYSTEM(RenderSystem);
    auto render_pipeline = render_system ? render_system->getRenderPipeline() : nullptr;
    if (render_pipeline == nullptr)
    {
        LOG_WARNING(ZEditor, "Render pipeline is unavailable; editor UI render pass is disabled.");
        GET_SYSTEM(WindowSystem)->ShowWindow();
        return true;
    }

    // 使用工厂模式创建 EditorUIPass
    m_EditorUiPass = CREATE_FROM_FACTORY(RenderPass, "EditorUIPass");
    if (m_EditorUiPass == nullptr)
    {
        LOG_WARNING(ZEditor, "Failed to create EditorUIPass; editor UI render pass is disabled.");
        GET_SYSTEM(WindowSystem)->ShowWindow();
        return true;
    }

    // 设置 common info
    RenderPassCommonInfo pass_common_info;
    pass_common_info.rhi = render_pipeline->GetRHI();
    pass_common_info.render_resource = render_pipeline->GetRenderResource();
    if (pass_common_info.rhi == nullptr)
    {
        LOG_WARNING(ZEditor, "RHI is unavailable; editor UI render pass is disabled.");
        m_EditorUiPass.reset();
        GET_SYSTEM(WindowSystem)->ShowWindow();
        return true;
    }
    m_EditorUiPass->SetCommonInfo(pass_common_info);

    // 初始化 EditorUIPass
    EditorUIPassInitInfo editor_ui_init_info;
    editor_ui_init_info.render_pass = render_pipeline->GetUIRenderPass();
    editor_ui_init_info.ui_layer_color_view = render_pipeline->GetUiLayerColorView();
    EditorUIPass* editor_ui_pass = AsEditorUIPass(m_EditorUiPass.get());
    editor_ui_pass->Initialize(&editor_ui_init_info);

    // 初始化 ImGui 渲染后端
    editor_ui_pass->InitializeUIRenderBackend(this);
    if (!editor_ui_pass->isBackendInitialized())
    {
        LOG_WARNING(ZEditor, "Failed to initialize editor UI render backend; editor UI render pass is disabled.");
        m_EditorUiPass.reset();
        GET_SYSTEM(WindowSystem)->ShowWindow();
        return true;
    }

    // Post-UI callback: editor ImGui draws after runtime UI.
    render_pipeline->registerPostUIRenderCallback([this]() {
        EditorUIPass* pass = AsEditorUIPass(m_EditorUiPass.get());
        if (pass != nullptr)
        {
            pass->Draw();
        }
    });

    render_pipeline->registerSkippedFrameCallback([editor_ui_pass]() {
        if (editor_ui_pass != nullptr)
        {
            editor_ui_pass->NotifySkippedRHIFrame();
        }
    });

    // Refresh RP2 UI layer RTV after framebuffer resize.
    render_pipeline->registerFramebufferRecreateCallback([editor_ui_pass, render_pipeline]() {
        if (editor_ui_pass != nullptr)
        {
            editor_ui_pass->RefreshUiLayerTarget(render_pipeline->GetUiLayerColorView());
        }
    });

    GET_SYSTEM(WindowSystem)->ShowWindow();
    return true;
}

void EditorUI::RegisterEditorWindow(const EditorWindowDescriptor& descriptor)
{
    if (!descriptor.factory || descriptor.dock_title == nullptr)
    {
        return;
    }

    EditorWindow* editor_window = descriptor.factory(this);
    if (editor_window == nullptr)
    {
        return;
    }

    editor_window->m_Open = descriptor.default_open;
    m_EditorWindows.insert(editor_window);
    if (descriptor.type_id != std::type_index(typeid(void)))
    {
        m_WindowMap[descriptor.type_id] = editor_window;
    }
}

void EditorUI::RegisterAllEditorWindow()
{
    EditorWindowRegistry::RegisterBuiltinWindows(*this);
    InstallScriptWindowHost(*this);
}

void EditorUI::UnregisterAllEditorWindow()
{
    // The host captures `this`; clear it before the object goes away so a
    // later EditorScriptingManager::Shutdown() cannot call into a dead UI.
    EditorScriptWindowRegistry::ClearHost();
    for (const auto& it : m_EditorWindows)
    {
        MemoryManager::DestroyObject(it);
    }
    m_EditorWindows.clear();
    m_WindowMap.clear();
}

void EditorUI::UnregisterEditorWindow(const char* title)
{
    if (title == nullptr)
        return;
    for (auto it = m_EditorWindows.begin(); it != m_EditorWindows.end(); ++it)
    {
        EditorWindow* window = *it;
        if (window == nullptr || window->m_Title == nullptr || std::strcmp(window->m_Title, title) != 0)
            continue;
        for (auto map_it = m_WindowMap.begin(); map_it != m_WindowMap.end();)
        {
            if (map_it->second == window)
                map_it = m_WindowMap.erase(map_it);
            else
                ++map_it;
        }
        m_EditorWindows.erase(it);
        MemoryManager::DestroyObject(window);
        return;
    }
}

std::vector<EditorWindow*> EditorUI::GetEditorWindows() const
{
    return {m_EditorWindows.begin(), m_EditorWindows.end()};
}

std::unordered_map<std::string, bool> EditorUI::GetEditorWindowOpenStates() const
{
    std::unordered_map<std::string, bool> states;
    for (const auto& editor_window : m_EditorWindows)
    {
        states[editor_window->m_Title] = editor_window->m_Open;
    }
    return states;
}

void EditorUI::ApplyEditorWindowOpenStates(const std::unordered_map<std::string, bool>& states)
{
    for (const auto& editor_window : m_EditorWindows)
    {
        auto iter = states.find(editor_window->m_Title);
        // Only touch windows explicitly listed in the layout snapshot. Newer panels
        // (e.g. Package Manager) must not be forced closed when absent from the map.
        if (iter != states.end())
        {
            editor_window->m_Open = iter->second;
        }
    }
}

EditorWindow* EditorUI::FindEditorWindow(const std::string& title) const
{
    for (const auto& editor_window : m_EditorWindows)
    {
        if (title == editor_window->m_Title)
        {
            return editor_window;
        }
    }
    return nullptr;
}

void EditorUI::UnregisterEditorWindow(EditorWindow* editor_window)
{
    const auto& iter = m_EditorWindows.find(editor_window);
    if (iter == m_EditorWindows.end())
        return;
    m_EditorWindows.erase(iter);
    m_WindowMap.clear();
}

void EditorUI::PreRender()
{
    ShowEditorUI();
}

void EditorUI::ProcessDeferredWork()
{
    ZSlateConsoleWindow::PumpBufferedLogsIfOpen();

    if (ZSlateContentBrowserWindow* content_browser_window = GetWindow<ZSlateContentBrowserWindow>())
    {
        content_browser_window->ExecutePendingImportDialog();
    }

    // Scene/Hierarchy drag-drop must drain here (before Application::TickOneFrame
    // -> SwapLogicRenderData -> ProcessSwapData). If we only ExecutePendingDrop at
    // the tail of SceneWindow::onGUI, placement runs after RendererTick and the
    // new GameObjectDesc sits on the logic buffer until the next frame -- one frame
    // late and easy to mistake for "UpsertGameObject never runs" while debugging
    // ProcessSwapData in the same frame as the drop.
    EditorScenePlacement::ExecutePendingDrop();
}

void EditorUI::FinalizePendingImGuiPlatformFrame()
{
    if (!RenderingThread::IsParallelRenderingEnabled() || m_EditorUiPass == nullptr ||
        !m_ImGuiAwaitingPlatformUpdate)
    {
        return;
    }

    EditorUIPass* editor_ui_pass = AsEditorUIPass(m_EditorUiPass.get());
    if (editor_ui_pass == nullptr || !editor_ui_pass->isBackendInitialized())
    {
        m_ImGuiAwaitingPlatformUpdate = false;
        return;
    }

    if (!editor_ui_pass->WaitForImGuiRenderCompleteFor(std::chrono::milliseconds(500)))
    {
        LOG_WARNING(ZEditor,
                    "EditorUI: ImGui RHI frame timed out; releasing game-thread wait (skipped RHI draw?)");
        editor_ui_pass->NotifySkippedRHIFrame();
    }

    editor_ui_pass->ConsumeImGuiFrameRendered();
    m_ImGuiAwaitingPlatformUpdate = false;
}

void EditorUI::PrepareGameThreadImGuiFrame()
{
    if (!RenderingThread::IsParallelRenderingEnabled() || m_EditorUiPass == nullptr)
    {
        return;
    }

    EditorUIPass* editor_ui_pass = AsEditorUIPass(m_EditorUiPass.get());
    if (editor_ui_pass != nullptr && editor_ui_pass->isBackendInitialized())
    {
        editor_ui_pass->PrepareGameThreadFrame();
        m_ImGuiAwaitingPlatformUpdate = true;
    }
}
