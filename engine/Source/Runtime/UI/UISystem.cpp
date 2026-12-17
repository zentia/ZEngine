#include "Runtime/UI/UISystem.h"

#include "Runtime/Core/Math/Vector2.h"

#include <cmath>
#include "Runtime/Function/Render/RenderSystem.h"
#include "Runtime/Function/Render/Interface/RHI.h"
#include "Runtime/Function/Render/WindowSystem.h"
#include "ZSlate/Application/SlateApplication.h"
#include "ZSlate/Backend/SlateUIRendererBackend.h"
#include "ZSlate/Backend/ZEngineSlateRenderer.h"
#include "Runtime/UI/Render/UIRenderer.h"
#include "Runtime/Function/Input/EnhancedInputSystem.h"
#include "Runtime/Function/Input/InputSystem.h"
#include "Runtime/Function/Input/KeyCodes.h"
#include "Runtime/Function/Framework/Component/Script/TypeScriptComponent.h"
#include "Runtime/UMG/Core/UMGCaptureWidget.h"
#include "Runtime/UMG/Core/UMGDelegates.h"
#include "Runtime/UMG/Core/UMGViewport.h"

namespace
{
    ZSlate::EKey MapKeyToSlate(int key)
    {
        // Letter keys A-Z (KEY_A=65 .. KEY_Z=90, contiguous)
        if (key >= KeyCodes::KEY_A && key <= KeyCodes::KEY_Z)
        {
            return static_cast<ZSlate::EKey>(
                static_cast<int>(ZSlate::EKey::A) + (key - KeyCodes::KEY_A));
        }

        switch (key)
        {
            case KeyCodes::KEY_Backspace: return ZSlate::EKey::Backspace;
            case KeyCodes::KEY_Delete:    return ZSlate::EKey::Delete;
            case KeyCodes::KEY_Enter:
            case KeyCodes::KEY_KPEnter:  return ZSlate::EKey::Enter;
            case KeyCodes::KEY_Escape:    return ZSlate::EKey::Escape;
            case KeyCodes::KEY_Left:      return ZSlate::EKey::Left;
            case KeyCodes::KEY_Right:     return ZSlate::EKey::Right;
            case KeyCodes::KEY_Home:      return ZSlate::EKey::Home;
            case KeyCodes::KEY_End:       return ZSlate::EKey::End;
            case KeyCodes::KEY_Space:     return ZSlate::EKey::Space;
            default:                       return ZSlate::EKey::Unknown;
        }
    }

    // Vulkan applies the swapchain preTransform at present time, so UIPass
    // pre-rotates UI clip-space by the inverse (UIPass::UploadBatch) to keep the
    // UI upright. Touch coordinates from the host arrive in that same DISPLAY
    // space, while ZSlate's cached widget geometry is recorded in the LOGICAL
    // surface space (UIRenderer::getDisplaySize). Convert the touch NDC back
    // with the exact inverse of UIPass's rotation before hit-testing; otherwise
    // a tap on a visible button never lands on its cached geometry.
    Vector2 DisplayTouchToSlate(float x, float y, const Vector2& display, uint32_t pre_transform)
    {
        if (display.x <= 0.0f || display.y <= 0.0f)
        {
            return Vector2(x, y);
        }

        float nx = 2.0f * x / display.x - 1.0f;
        float ny = 1.0f - 2.0f * y / display.y;
        float lx = nx;
        float ly = ny;
        switch (pre_transform & ~0x10u)  // strip the mirror bit, same as UIPass
        {
            case 0x2u: lx = ny;  ly = -nx; break;  // inverse of (-ny, nx)
            case 0x4u: lx = -nx; ly = -ny; break;
            case 0x8u: lx = -ny; ly = nx;  break;  // inverse of (ny, -nx)
            default: break;                        // identity
        }
        return Vector2((lx + 1.0f) * display.x * 0.5f,
                       (1.0f - ly) * display.y * 0.5f);
    }

    // Exact forward of UIPass::UploadBatch (inverse of DisplayTouchToSlate):
    // logical ZSlate surface position -> display / touch position.
    Vector2 SlateToDisplay(float x, float y, const Vector2& display, uint32_t pre_transform)
    {
        if (display.x <= 0.0f || display.y <= 0.0f)
        {
            return Vector2(x, y);
        }

        float lx = 2.0f * x / display.x - 1.0f;
        float ly = 1.0f - 2.0f * y / display.y;
        float nx = lx;
        float ny = ly;
        switch (pre_transform & ~0x10u)
        {
            case 0x2u: nx = -ly; ny = lx;   break;  // (-b, a)
            case 0x4u: nx = -lx; ny = -ly;  break;
            case 0x8u: nx = ly;  ny = -lx;  break;  // (b, -a)
            default: break;
        }
        return Vector2((nx + 1.0f) * display.x * 0.5f,
                       (1.0f - ny) * display.y * 0.5f);
    }

    // Keep in sync with UMGCaptureWidget's SizeBox overrides.
    constexpr float kCaptureButtonWidth  = 320.0f;
    constexpr float kCaptureButtonHeight = 120.0f;

    struct FDisplayRect
    {
        float min_x, min_y, max_x, max_y;
    };

    // The button sits in the logical bottom-right corner; map its corners with
    // the very same rotation UIPass uses so the hit rect covers what is drawn.
    FDisplayRect CaptureButtonDisplayRect(const Vector2& display, uint32_t pre_transform)
    {
        const Vector2 a = SlateToDisplay(display.x - kCaptureButtonWidth,
                                         display.y - kCaptureButtonHeight,
                                         display,
                                         pre_transform);
        const Vector2 b = SlateToDisplay(display.x, display.y, display, pre_transform);
        return {a.x < b.x ? a.x : b.x,
                a.y < b.y ? a.y : b.y,
                a.x > b.x ? a.x : b.x,
                a.y > b.y ? a.y : b.y};
    }
}  // namespace

#if defined(__ANDROID__)
// VulkanRHI.cpp: sets an atomic flag consumed on the render thread; safe to
// call from the Android input callback (any thread).
void RequestRenderDocCapture();
#endif

std::vector<std::type_index> UISystem::GetDependencies() const
{
    return {GET_SYSTEM_TYPE(RenderSystem), GET_SYSTEM_TYPE(WindowSystem)};
}

bool UISystem::Initialize()
{
    InitializeUIRenderer();

    // Hand ourselves over to RenderSystem as the WindowUI driver. UIPass calls
    // our PreRender() once per frame, which is where we paint the ZSlate root.
    GET_SYSTEM(RenderSystem)->InitializeUIRenderBackend(this);

    if (auto window = GET_SYSTEM(WindowSystem))
    {
        window->RegisterOnCursorPosFunc([this](double x, double y) {
            m_PointerPos = Vector2(static_cast<float>(x), static_cast<float>(y));
        });

        window->RegisterOnMouseButtonFunc([this](int button, int action, int /*mods*/) {
            if (button == static_cast<int>(KeyCodes::MouseButtonLeft))
            {
                m_SlateLeftDown = (action != KeyCodes::RELEASE);
            }
        });

        window->RegisterOnScrollFunc([this](double /*xoff*/, double yoff) {
            m_SlateWheelAccum += static_cast<float>(yoff);
        });

        // Android has no GenericWindow to hang mouse callbacks on; the host
        // pushes touches straight through WindowSystem::OnTouch. Without this
        // bridge m_PointerPos / m_SlateLeftDown never update and the UMG
        // capture button (and any other ZSlate widget) cannot be clicked.
        window->RegisterOnTouchFunc([this](int /*pointer_id*/, int action, float x, float y) {
            const auto touch_action = static_cast<WindowSystem::TouchAction>(action);

            const Vector2 display = m_UiRenderer != nullptr ? m_UiRenderer->getDisplaySize() : Vector2(0.0f, 0.0f);
            uint32_t pre_transform = 0;
            if (auto* rhi = GET_SYSTEM(RHI))
            {
                pre_transform = rhi->GetSwapchainPreTransform();
            }
            m_PointerPos = DisplayTouchToSlate(x, y, display, pre_transform);
            m_SlateLeftDown = (touch_action == WindowSystem::TouchAction::Down ||
                               touch_action == WindowSystem::TouchAction::Move);

            // Touch callbacks run immediately (between frames) while Slate's
            // press/release edges are sampled once per frame. A quick tap can
            // deliver Down and Up before RenderSlateRoot ever sees a pressed
            // boolean; hold the press for at least one frame so SButton gets a
            // real down -> up gesture.
            if (touch_action == WindowSystem::TouchAction::Down)
            {
                m_PendingTouchPress = true;
                const FDisplayRect rect = CaptureButtonDisplayRect(display, pre_transform);
                constexpr float kHitMargin = 16.0f;
                const bool button_hit = x >= rect.min_x - kHitMargin && x <= rect.max_x + kHitMargin &&
                                        y >= rect.min_y - kHitMargin && y <= rect.max_y + kHitMargin;
                LOG_INFO(ZEditor,
                         "ZTouchDown raw=({:.1f},{:.1f}) slate=({:.1f},{:.1f}) display=({:.0f}x{:.0f}) pre={} button_rect=({:.0f},{:.0f},{:.0f},{:.0f}) button_hit={}",
                         x, y, m_PointerPos.x, m_PointerPos.y, display.x, display.y, pre_transform,
                         rect.min_x, rect.min_y, rect.max_x, rect.max_y, button_hit);
#if defined(__ANDROID__)
                // ZSlate samples its press edge once per frame against the
                // previous frame's cached geometry; on Android that path has
                // never delivered a click. Arming the capture from the exact
                // display-space button rect is symmetric with UIPass and still
                // means "tap the button", never "tap anywhere".
                if (button_hit)
                {
                    RequestRenderDocCapture();
                    LOG_INFO(ZEditor, "ZCaptureButtonHit: RenderDoc capture armed");
                }
#endif
            }
        });

        window->RegisterOnKeyFunc([this](int key, int /*scan*/, int action, int /*mods*/) {
            if (action == KeyCodes::PRESS || action == KeyCodes::REPEAT)
            {
                const ZSlate::EKey slate_key = MapKeyToSlate(key);
                if (slate_key != ZSlate::EKey::Unknown)
                {
                    m_SlateKeys.push_back(slate_key);
                }
            }
        });

        window->RegisterOnCharFunc([this](unsigned int codepoint) {
            m_SlateChars.push_back(codepoint);
        });
    }

    // UMG capture button: the click is a named UMG event, and the handler
    // forwards into TypeScript (CaptureUI.OnCaptureButtonClicked), which calls
    // RenderDoc.TriggerCapture(). No C++ game logic in the widget.
    ZUMG::GetUMGEventRegistry().Bind("OnCaptureFrameClicked", []() {
        UMG_InvokeCaptureUI();
    });
    m_CaptureWidget = std::make_shared<ZUMG::UMGCaptureWidget>();
    // Bottom-right in logical surface space maps to the display's top-right
    // corner under ROTATE_90, away from the RenderDoc overlay text (top-left)
    // and the touch stick (bottom-left).
    m_CaptureWidget->ViewportHAlign = ZSlate::EHorizontalAlignment::Right;
    m_CaptureWidget->ViewportVAlign = ZSlate::EVerticalAlignment::Bottom;
    m_CaptureWidget->AddToViewport(10);

    m_Initialized = true;
    return true;
}

void UISystem::PreRender()
{
    if (!m_Initialized)
        return;

    RenderSlateRoot();
    DrawTouchStickOverlay();
}

void UISystem::DrawTouchStickOverlay()
{
    if (m_UiRenderer == nullptr)
    {
        return;
    }
    InputSystem* input = GET_SYSTEM(InputSystem);
    if (input == nullptr || input->GetEnhancedInput() == nullptr)
    {
        return;
    }
    const EnhancedInputSystem& enhanced = *input->GetEnhancedInput();
    const Vector2 display = m_UiRenderer->getDisplaySize();
    if (display.x <= 0.0f || display.y <= 0.0f)
    {
        return;
    }

    float cx, cy, tx, ty, radius;
    const bool active = enhanced.GetTouchStickState(cx, cy, tx, ty, radius);
    if (!active)
    {
        // Idle hint on the left half so the player knows where to put a thumb.
        cx = display.x * 0.22f;
        cy = display.y * 0.62f;
        tx = cx;
        ty = cy;
        radius = enhanced.GetTouchStickRadius();
    }

    // Ring as a filled convex polygon plus an inner hole via another polygon
    // is not supported by the batch, so draw a translucent disc and a knob.
    const int segments = 32;
    Vector2 ring[32];
    for (int i = 0; i < segments; ++i)
    {
        const float a = 2.0f * 3.14159265f * i / segments;
        ring[i] = Vector2(cx + radius * std::cos(a), cy + radius * std::sin(a));
    }
    const float alpha = active ? 0.24f : 0.10f;
    m_UiRenderer->DrawConvexPoly(ring, segments, ZSlate::UIColor(0.85f, 0.90f, 1.0f, alpha));

    Vector2 knob[16];
    for (int i = 0; i < 16; ++i)
    {
        const float a = 2.0f * 3.14159265f * i / 16;
        knob[i] = Vector2(tx + radius * 0.32f * std::cos(a), ty + radius * 0.32f * std::sin(a));
    }
    m_UiRenderer->DrawConvexPoly(knob, 16,
                                 ZSlate::UIColor(0.55f, 0.80f, 1.0f, active ? 0.55f : 0.20f));

    // Four small arrows marking forward / backward / left / right.
    const float arrow_len = radius * 0.22f;
    const float arrow_half = radius * 0.10f;
    for (int dir = 0; dir < 4; ++dir)
    {
        const float ang = dir * 3.14159265f * 0.5f;
        const float dx = std::cos(ang), dy = std::sin(ang);
        const float px = -dy, py = dx;
        const float base = radius * 0.78f;
        Vector2 tri[3] = {
            Vector2(cx + dx * (base + arrow_len), cy + dy * (base + arrow_len)),
            Vector2(cx + dx * base + px * arrow_half, cy + dy * base + py * arrow_half),
            Vector2(cx + dx * base - px * arrow_half, cy + dy * base - py * arrow_half),
        };
        m_UiRenderer->DrawConvexPoly(tri, 3, ZSlate::UIColor(0.95f, 0.97f, 1.0f, active ? 0.5f : 0.28f));
    }
}

void UISystem::Shutdown()
{
    if (m_SlateRenderer)
    {
        delete m_SlateRenderer;
        m_SlateRenderer = nullptr;
    }
    if (m_UiRenderer)
    {
        DestroyUIRenderer(m_UiRenderer);
        m_UiRenderer = nullptr;
    }
    m_Initialized = false;
}

void UISystem::InitializeUIRenderer()
{
    if (!m_UiRenderer)
    {
        m_UiRenderer = CreateDefaultUIRenderer();
        m_SlateRenderer = new ZSlate::ZEngineSlateRenderer(nullptr, m_UiRenderer);
    }
}

void UISystem::RenderSlateRoot()
{
    if (!m_UiRenderer)
    {
        LOG_ERROR(ZEditor, "RenderSlateRoot: m_UiRenderer is null");
        return;
    }

    // Slate samples the pointer once per frame against the PREVIOUS frame's
    // cached geometry; a pending press from a same-frame down/up tap is held
    // here so the router always observes the press edge before the release.
    const bool left_down = m_SlateLeftDown || m_PendingTouchPress;
    m_PendingTouchPress = false;

    if (!m_UiRenderer->BeginFrame())
    {
        LOG_ERROR(ZEditor, "RenderSlateRoot: BeginFrame() failed");
        return;
    }

    // Paint the retained-mode ZSlate root (installed via SetRootContent, i.e.
    // UMGViewport's overlay) through the same batched renderer, so ZSlate/UMG
    // share UIPass, the font atlas, the clip stack and the display size.
    auto slate_root = ZSlate::SlateApplication::Get().GetRootContent();
    if (slate_root)
    {
        // Route input first -- hit-tests against the PREVIOUS frame's cached
        // widget geometry (standard retained-mode order), then paint to refresh
        // geometry for next frame. is_over_host is always true here because the
        // ZSlate surface owns the whole display in the runtime path.
        // Convert Vector2 to ZSlate::Vector2
        ZSlate::Vector2 slate_pos(m_PointerPos.x, m_PointerPos.y);
        m_SlateInput.ProcessMouse(slate_root, slate_pos, /*is_over_host=*/true, left_down, m_SlateWheelAccum);
        m_SlateWheelAccum = 0.0f;
        if (m_SlateInput.HasKeyboardFocus())
        {
            for (unsigned int codepoint : m_SlateChars)
                m_SlateInput.ProcessChar(codepoint);
            for (ZSlate::EKey key : m_SlateKeys)
                m_SlateInput.ProcessKey(key);
        }
        m_SlateChars.clear();
        m_SlateKeys.clear();

        static ZSlate::SlateUIRendererTextMeasurer s_Slate_measurer(m_SlateRenderer);
        ZSlate::SlateApplication::Get().SetTextMeasurer(&s_Slate_measurer);

        // Install native clipboard callbacks for runtime ZSlate text boxes.
        static auto SlateGetClipboard = [](void* userdata) -> const char* {
            static std::string s_Text;
            if (auto* ws = GET_SYSTEM(WindowSystem))
                if (auto* app = ws->GetApplication())
                    s_Text = app->GetClipboardText();
            return s_Text.c_str();
        };
        static auto SlateSetClipboard = [](const char* text, void* userdata) {
            if (auto* ws = GET_SYSTEM(WindowSystem))
                if (auto* app = ws->GetApplication())
                    app->SetClipboardText(text);
        };
        ZSlate::SlateApplication::Get().SetClipboardCallbacks(
            SlateGetClipboard, SlateSetClipboard, nullptr);

        const Vector2 display_size = m_UiRenderer->getDisplaySize();
        ZSlate::SlateApplication::Get().PaintInto(m_SlateRenderer, ZSlate::UIRect(0.0f, 0.0f, display_size.x, display_size.y));
    }
    else
    {
        // No ZSlate surface this frame -- drop queued input so it doesn't
        // accumulate unbounded while nothing is showing.
        m_SlateChars.clear();
        m_SlateKeys.clear();
        m_SlateWheelAccum = 0.0f;
    }

    m_UiRenderer->EndFrame();
}
