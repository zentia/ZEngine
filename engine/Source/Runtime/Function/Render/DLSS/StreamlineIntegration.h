#pragma once

// NVIDIA Streamline 2.14.16 (public DLSS 4.5 SDK) integration entry point.
// The SDK headers/libs live in external/streamline/SDK and are linked into
// ZRuntime only on Windows when that tree is present. Initialization is best
// effort: a missing plugin/runtime must never prevent the game from starting.
namespace ZEngine
{
namespace DLSS
{
/// Per-frame camera data in engine space (no SL headers in this header).
/// viewToClip is row-major [row][col], without TAA jitter.
struct CameraFrameInfo
{
    float viewToClip[16] {};
    float cameraPos[3] {};
    float cameraUp[3] {};
    float cameraRight[3] {};
    float cameraFwd[3] {};
    float jitterNdc[2] {};
    float nearPlane {0.1f};
    float farPlane {1000.0f};
    float fovYRadians {1.0f};
    float aspectRatio {1.0f};
    bool valid {false};
};

/// Call once after the D3D12 device exists. Returns true when slInit +
/// slSetD3DDevice succeeded. Logs SDK version, feature requirements and
/// DLSS Super Resolution support for the active adapter.
/// slInit must run BEFORE any DXGI/D3D API call (SDK hooks are installed there).
bool InitializeStreamlineEarly();
bool InitializeStreamline(void* d3d12Device, uint32_t outputWidth = 0, uint32_t outputHeight = 0);
/// Stage 2 of DLSS integration: query optimal render resolution and set DLSS options.
bool ConfigureDLSS(uint32_t outputWidth, uint32_t outputHeight);
/// DLSS stage 1: when ZENGINE_DLSS_RENDER_RES is set, returns the SDK's
/// recommended low-resolution render extent (from slDLSSGetOptimalSettings).
bool GetDLSSRenderExtent(uint32_t& width, uint32_t& height);
/// DLSS stage 3: set common constants and tag depth / motion vectors /
/// scaling input / scaling output for the current frame. Native pointers are
/// ID3D12Resource* (passed as void* to keep SL headers out of this header).
/// Returns true when slSetTagForFrame succeeds; caches the frame token for
/// the stage-4 slEvaluateFeature call.
/// DLSS stage 4: inject the DLSS SR upscale at the tagged frame/viewport.
/// Must use the same frame token and viewport handle as TagDLSSFrame().
bool EvaluateDLSS(void* commandList);
bool IsFrameTokenReady();
/// Upgrade a native DXGI/D3D interface to its Streamline proxy in place
/// (slUpgradeInterface). Present must reach slHookPresent -> presentCommon()
/// every frame for the common plugin's frame bookkeeping; the SDK manual
/// hooking guide requires this immediately after the swapchain is created.
/// Returns true only when the pointer was actually replaced by a proxy.
bool UpgradeInterface(void** baseInterface);
bool TagDLSSFrame(void* commandList, void* depth, void* motionVectors,
                  void* colorIn, void* colorOut,
                  uint32_t renderWidth, uint32_t renderHeight,
                  uint32_t outputWidth, uint32_t outputHeight,
                  const CameraFrameInfo* cameraInfo = nullptr);
}  // namespace DLSS
}  // namespace ZEngine
