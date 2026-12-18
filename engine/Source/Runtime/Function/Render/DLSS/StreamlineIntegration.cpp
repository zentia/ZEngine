#include "Runtime/Function/Render/DLSS/StreamlineIntegration.h"

#include "Runtime/Core/Log/LogSystem.h"

#if defined(_WIN32) && defined(ZENGINE_HAS_STREAMLINE)
    #include <d3d12.h>
    #include "sl.h"
    #include "sl_consts.h"
    #include "sl_helpers.h"
    #include "sl_matrix_helpers.h"
    #include "sl_dlss.h"
    #include "sl_core_api.h"
    #include "sl_core_types.h"
    #include "sl_result.h"
    #include "sl_version.h"
    #include <string>
    #include <cstdlib>
    #include <cmath>
#endif

namespace ZEngine
{
namespace DLSS
{
#if defined(_WIN32) && defined(ZENGINE_HAS_STREAMLINE)
namespace
{
    uint32_t g_dlssRenderWidth = 0;
    uint32_t g_dlssRenderHeight = 0;
    sl::FrameToken* g_frameToken = nullptr;
    bool g_slInitialized = false;
    bool g_outputSupportsUav = false;
}
#endif
bool InitializeStreamlineEarly()
{
#if defined(_WIN32) && defined(ZENGINE_HAS_STREAMLINE)
    if (g_slInitialized) return true;
    // Only DLSS SR is integrated. sl.dlss_g (frame generation) attaches to
    // any swapchain by default and needs HUDLess/UI tags we do not provide;
    // loading it here only adds present hooks that interfere with this path.
    sl::Feature features[] = {sl::kFeatureDLSS};
    sl::Preferences pref{};
    pref.featuresToLoad = features;
    pref.numFeaturesToLoad = 1;
    pref.engine = sl::EngineType::eCustom;
    pref.engineVersion = "0.1.0";
    pref.projectId = "5c1f4f10-7f5a-4a3e-9b93-2f9a0f7c6b21";
    pref.renderAPI = sl::RenderAPI::eD3D12;
    pref.flags = pref.flags | sl::PreferenceFlags::eUseFrameBasedResourceTagging;
    // Without an explicit log path SL never opens sl.log, which hides the
    // interposer/Present bookkeeping diagnostics (presentCommon, NGX errors).
    // A relative path means the engine's working directory, next to ZGame.exe.
    pref.pathToLogsAndData = L".";
    const sl::Result initResult = slInit(pref, sl::kSDKVersion);
    LOG_INFO(ZRender,
             "Streamline(DLSS 4.5): slInit EARLY result={} SDK={}.{}.{}",
             static_cast<int>(initResult), SL_VERSION_MAJOR, SL_VERSION_MINOR, SL_VERSION_PATCH);
    g_slInitialized = (initResult == sl::Result::eOk);
    return g_slInitialized;
#else
    return false;
#endif
}

bool InitializeStreamline(void* d3d12Device, uint32_t outputWidth, uint32_t outputHeight)
{
#if defined(_WIN32) && defined(ZENGINE_HAS_STREAMLINE)
    if (d3d12Device == nullptr || !g_slInitialized)
    {
        return false;
    }

    const sl::Result deviceResult = slSetD3DDevice(d3d12Device);
    LOG_INFO(ZRender, "Streamline(DLSS 4.5): slSetD3DDevice result={}", static_cast<int>(deviceResult));
    if (deviceResult != sl::Result::eOk)
    {
        return false;
    }

    for (sl::Feature feature : {sl::kFeatureDLSS, sl::kFeatureDLSS_G, sl::kFeatureDLSS_RR})
    {
        sl::FeatureRequirements req{};
        const sl::Result rr = slGetFeatureRequirements(feature, req);
        std::string tags;
        if (rr == sl::Result::eOk)
        {
            for (uint32_t i = 0; i < req.numRequiredTags && req.requiredTags != nullptr; ++i)
            {
                tags += sl::getBufferTypeAsStr(req.requiredTags[i]);
                tags += ",";
            }
        }
        LOG_INFO(ZRender,
                 "Streamline(DLSS 4.5): feature={} ({}) requirements result={} flags={} requiredTags=[{}] "
                 "maxCPUThreads={} maxViewports={}",
                 static_cast<int>(feature), sl::getFeatureAsStr(feature), static_cast<int>(rr),
                 static_cast<uint32_t>(req.flags), tags,
                 req.maxNumCPUThreads, req.maxNumViewports);
    }

    LUID luid = static_cast<ID3D12Device*>(d3d12Device)->GetAdapterLuid();
    sl::AdapterInfo adapter{};
    adapter.deviceLUID = reinterpret_cast<uint8_t*>(&luid);
    adapter.deviceLUIDSizeInBytes = sizeof(luid);
    const sl::Result sr = slIsFeatureSupported(sl::kFeatureDLSS, adapter);
    const sl::Result fg = slIsFeatureSupported(sl::kFeatureDLSS_G, adapter);
    LOG_INFO(ZRender,
             "Streamline(DLSS 4.5): DLSS SR supported result={} | Frame Generation supported result={}",
             static_cast<int>(sr), static_cast<int>(fg));
    if (sr == sl::Result::eOk && outputWidth > 0 && outputHeight > 0)
    {
        ConfigureDLSS(outputWidth, outputHeight);
    }
    return sr == sl::Result::eOk;
#else
    (void)d3d12Device;
    LOG_INFO(ZRender, "Streamline(DLSS 4.5): SDK not linked into this build");
    return false;
#endif
}
bool ConfigureDLSS(uint32_t outputWidth, uint32_t outputHeight)
{
#if defined(_WIN32) && defined(ZENGINE_HAS_STREAMLINE)
    sl::DLSSOptions options {};
    // Quality is the highest-fidelity preset available in the public SDK;
    // the engine's RP1 render extent follows slDLSSGetOptimalSettings.
    options.mode = sl::DLSSMode::eMaxQuality;
    options.outputWidth = outputWidth;
    options.outputHeight = outputHeight;
    options.colorBuffersHDR = sl::Boolean::eTrue;
    options.useAutoExposure = sl::Boolean::eTrue;
    sl::DLSSOptimalSettings settings {};
    const sl::Result optimal = slDLSSGetOptimalSettings(options, settings);
    const sl::ViewportHandle viewport(0);
    const sl::Result set = slDLSSSetOptions(viewport, options);
    sl::DLSSState state {};
    const sl::Result stateResult = slDLSSGetState(viewport, state);
    LOG_INFO(ZRender,
             "Streamline(DLSS 4.5): configure optimal={} setOptions={} getState={} "
             "output={}x{} recommendedRender={}x{}",
             static_cast<int>(optimal), static_cast<int>(set), static_cast<int>(stateResult),
             outputWidth, outputHeight, settings.optimalRenderWidth, settings.optimalRenderHeight);
    g_dlssRenderWidth = settings.optimalRenderWidth;
    g_dlssRenderHeight = settings.optimalRenderHeight;
    return optimal == sl::Result::eOk && set == sl::Result::eOk;
#else
    (void)outputWidth; (void)outputHeight;
    return false;
#endif
}

bool GetDLSSRenderExtent(uint32_t& width, uint32_t& height)
{
#if defined(_WIN32) && defined(ZENGINE_HAS_STREAMLINE)
    if ((std::getenv("ZENGINE_DLSS") != nullptr ||
         std::getenv("ZENGINE_DLSS_RENDER_RES") != nullptr) &&
        g_dlssRenderWidth > 0 && g_dlssRenderHeight > 0)
    {
        width = g_dlssRenderWidth;
        height = g_dlssRenderHeight;
        return true;
    }
#endif
    (void)width; (void)height;
    return false;
}

bool TagDLSSFrame(void* commandList, void* depth, void* motionVectors,
                  void* colorIn, void* colorOut,
                  uint32_t renderWidth, uint32_t renderHeight,
                  uint32_t outputWidth, uint32_t outputHeight,
                  const CameraFrameInfo* cameraInfo)
{
#if defined(_WIN32) && defined(ZENGINE_HAS_STREAMLINE)
    {
        static int s_probe = 0;
        if (s_probe++ < 3)
            LOG_INFO(ZRender,
                     "Streamline(DLSS 4.5): TagDLSSFrame entry cmd={} depth={} mvec={} in={} out={} render={}x{} output={}x{}",
                     commandList, depth, motionVectors, colorIn, colorOut,
                     renderWidth, renderHeight, outputWidth, outputHeight);
    }
    if (commandList == nullptr || depth == nullptr || motionVectors == nullptr ||
        colorIn == nullptr || colorOut == nullptr || renderWidth == 0 || renderHeight == 0)
    {
        return false;
    }

    sl::FrameToken* token = nullptr;
    const sl::Result tokenResult = slGetNewFrameToken(token);
    if (tokenResult != sl::Result::eOk || token == nullptr)
    {
        LOG_INFO(ZRender, "Streamline(DLSS 4.5): slGetNewFrameToken result={}", static_cast<int>(tokenResult));
        return false;
    }
    g_frameToken = token;
    const sl::ViewportHandle viewport(0);

    sl::Constants consts {};
    // A legal (non-singular) perspective projection: identity matrices make
    // NGX's reprojection divide by zero on the GPU and hang the device. The
    // real RenderCamera matrices are still TODO; this keeps the temporal math
    // well-defined with a static camera (clipToPrevClip = identity).
    const float aspect = static_cast<float>(renderWidth) / renderHeight;
    const float near_plane = 0.1f;
    const float far_plane = 1000.0f;
    const float focal = 1.0f / std::tan(1.0f * 0.5f);  // cameraFOV = 1 rad
    if (cameraInfo != nullptr && cameraInfo->valid)
    {
        for (uint32_t i = 0; i < 4; ++i)
        {
            const float* row = cameraInfo->viewToClip + i * 4;
            consts.cameraViewToClip.setRow(i, sl::float4(row[0], row[1], row[2], row[3]));
        }
    }
    else
    {
        consts.cameraViewToClip.setRow(0, sl::float4(focal / aspect, 0.0f, 0.0f, 0.0f));
        consts.cameraViewToClip.setRow(1, sl::float4(0.0f, focal, 0.0f, 0.0f));
        consts.cameraViewToClip.setRow(2, sl::float4(0.0f, 0.0f,
                                                    far_plane / (near_plane - far_plane),
                                                    near_plane * far_plane / (near_plane - far_plane)));
        consts.cameraViewToClip.setRow(3, sl::float4(0.0f, 0.0f, -1.0f, 0.0f));
    }
    sl::matrixFullInvert(consts.clipToCameraView, consts.cameraViewToClip);
    for (uint32_t i = 0; i < 4; ++i)
    {
        const sl::float4 row(i == 0 ? 1.0f : 0.0f, i == 1 ? 1.0f : 0.0f,
                             i == 2 ? 1.0f : 0.0f, i == 3 ? 1.0f : 0.0f);
        consts.clipToPrevClip.setRow(i, row);
        consts.prevClipToClip.setRow(i, row);
    }
    consts.jitterOffset = {0.0f, 0.0f};
    // SDK validateCommonConstants warns when this stays INVALID_FLOAT; the
    // engine has no off-centre (tilt-shift) projection, so the principal point
    // is the centre of the render target.
    consts.cameraPinholeOffset = {0.0f, 0.0f};
    consts.mvecScale = {1.0f / renderWidth, 1.0f / renderHeight};
    if (cameraInfo != nullptr && cameraInfo->valid)
    {
        consts.cameraPos = sl::float3(cameraInfo->cameraPos[0], cameraInfo->cameraPos[1], cameraInfo->cameraPos[2]);
        consts.cameraUp = sl::float3(cameraInfo->cameraUp[0], cameraInfo->cameraUp[1], cameraInfo->cameraUp[2]);
        consts.cameraRight = sl::float3(cameraInfo->cameraRight[0], cameraInfo->cameraRight[1], cameraInfo->cameraRight[2]);
        consts.cameraFwd = sl::float3(cameraInfo->cameraFwd[0], cameraInfo->cameraFwd[1], cameraInfo->cameraFwd[2]);
        consts.cameraNear = cameraInfo->nearPlane;
        consts.cameraFar = cameraInfo->farPlane;
        consts.cameraFOV = cameraInfo->fovYRadians;
        consts.cameraAspectRatio = cameraInfo->aspectRatio;
        // jitterNdc is a fraction of NDC; DLSS expects the offset in render pixels.
        consts.jitterOffset = {cameraInfo->jitterNdc[0] * renderWidth * 0.5f,
                               cameraInfo->jitterNdc[1] * renderHeight * 0.5f};
    }
    else
    {
        consts.cameraPos = sl::float3(0.0f, 0.0f, 0.0f);
        consts.cameraUp = sl::float3(0.0f, 1.0f, 0.0f);
        consts.cameraRight = sl::float3(1.0f, 0.0f, 0.0f);
        consts.cameraFwd = sl::float3(0.0f, 0.0f, 1.0f);
        consts.cameraNear = 0.1f;
        consts.cameraFar = 1000.0f;
        consts.cameraFOV = 1.0f;
        consts.cameraAspectRatio = static_cast<float>(renderWidth) / renderHeight;
    }
    consts.depthInverted = sl::Boolean::eFalse;
    consts.cameraMotionIncluded = sl::Boolean::eTrue;
    consts.motionVectors3D = sl::Boolean::eFalse;
    consts.reset = sl::Boolean::eFalse;
    const sl::Result constantsResult = slSetConstants(consts, *token, viewport);

    // slSetTagForFrame returns eErrorMissingResourceState (18) unless each
    // D3D12 resource carries its current D3D12_RESOURCE_STATES value.
    constexpr uint32_t psr = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    sl::Resource resDepth(sl::ResourceType::eTex2d, depth, psr | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    sl::Resource resMvec(sl::ResourceType::eTex2d, motionVectors, psr);
    sl::Resource resColorIn(sl::ResourceType::eTex2d, colorIn, psr);
    sl::Resource resColorOut(sl::ResourceType::eTex2d, colorOut,
                             D3D12_RESOURCE_STATE_RENDER_TARGET);
    {
        // NGX's DLSS SR writes its output through a UAV, so the tagged
        // scaling-output resource must carry ALLOW_UNORDERED_ACCESS. A DXGI
        // swapchain backbuffer only has ALLOW_RENDER_TARGET, which makes
        // NVSDK_NGX_D3D12_EvaluateFeature fail with FAIL_RWFlagMissing
        // (0xBAD00009) and suspends the device on the first evaluate.
        const D3D12_RESOURCE_DESC desc = static_cast<ID3D12Resource*>(colorOut)->GetDesc();
        g_outputSupportsUav = (desc.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) != 0;
        static int s_out_probe = 0;
        if (s_out_probe++ < 3)
        {
            LOG_INFO(ZRender,
                     "Streamline(DLSS 4.5): colorOut flags=0x{:X} uav={} rtv={} format={} {}x{}",
                     static_cast<uint32_t>(desc.Flags), g_outputSupportsUav,
                     (desc.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) != 0,
                     static_cast<int>(desc.Format), desc.Width, desc.Height);
        }
        if (g_outputSupportsUav)
        {
            // The declared state is the state the host expects *after* SL is
            // done (SL transitions to UAV for NGX and restores it). In tonemap
            // mode color grading samples this image, so declare PSR; in copy
            // mode the RHI copies from UAV.
            resColorOut.state = std::getenv("ZENGINE_DLSS_TONEMAP") != nullptr
                                    ? D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE
                                    : D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        }
    }
    const sl::Extent renderExtent{0, 0, renderWidth, renderHeight};
    const sl::Extent outputExtent{0, 0, outputWidth, outputHeight};
    sl::ResourceTag tags[4] = {
        sl::ResourceTag(&resColorIn, sl::kBufferTypeScalingInputColor, sl::ResourceLifecycle::eOnlyValidNow, &renderExtent),
        sl::ResourceTag(&resColorOut, sl::kBufferTypeScalingOutputColor, sl::ResourceLifecycle::eOnlyValidNow, &outputExtent),
        sl::ResourceTag(&resDepth, sl::kBufferTypeDepth, sl::ResourceLifecycle::eValidUntilPresent, &renderExtent),
        sl::ResourceTag(&resMvec, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eOnlyValidNow, &renderExtent),
    };
    const sl::Result tagResult = slSetTagForFrame(*token, viewport, tags, 4,
                                                  static_cast<sl::CommandBuffer*>(commandList));
    {
        static int s_logged = 0;
        if (s_logged++ < 3)
            LOG_INFO(ZRender,
                     "Streamline(DLSS 4.5): tag frame token={} constants={} tags={} "
                     "render={}x{} output={}x{}",
                     static_cast<int>(tokenResult), static_cast<int>(constantsResult),
                     static_cast<int>(tagResult), renderWidth, renderHeight,
                     outputWidth, outputHeight);
    }
    return tagResult == sl::Result::eOk;
#else
    (void)commandList; (void)depth; (void)motionVectors; (void)colorIn; (void)colorOut;
    (void)renderWidth; (void)renderHeight; (void)outputWidth; (void)outputHeight;
    (void)cameraInfo;
    return false;
#endif
}

bool EvaluateDLSS(void* commandList)
{
#if defined(_WIN32) && defined(ZENGINE_HAS_STREAMLINE)
    if (commandList == nullptr || g_frameToken == nullptr)
    {
        return false;
    }
    // Guard against a known-bad integration shape: calling NGX with an output
    // that has no UAV capability returns FAIL_RWFlagMissing and suspends the
    // device, which used to turn the whole diagnostic run into a single frame.
    if (!g_outputSupportsUav)
    {
        static bool s_logged = false;
        if (!s_logged)
        {
            s_logged = true;
            LOG_WARNING(ZRender,
                        "Streamline(DLSS 4.5): skipping slEvaluateFeature -- scaling output lacks "
                        "D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS (NVSDK_NGX_Result_FAIL_RWFlagMissing)");
        }
        return false;
    }
    const sl::ViewportHandle viewport(0);
    const sl::BaseStructure* inputs[] = {&viewport};
    const sl::Result result = slEvaluateFeature(sl::kFeatureDLSS, *g_frameToken, inputs, 1,
                                                static_cast<sl::CommandBuffer*>(commandList));
    {
        static int s_logged = 0;
        if (s_logged++ < 3)
            LOG_INFO(ZRender, "Streamline(DLSS 4.5): slEvaluateFeature(kFeatureDLSS) result={}",
                     static_cast<int>(result));
    }
    return result == sl::Result::eOk;
#else
    (void)commandList;
    return false;
#endif
}

bool IsFrameTokenReady()
{
#if defined(_WIN32) && defined(ZENGINE_HAS_STREAMLINE)
    return g_frameToken != nullptr;
#else
    return false;
#endif
}

bool UpgradeInterface(void** baseInterface)
{
#if defined(_WIN32) && defined(ZENGINE_HAS_STREAMLINE)
    if (baseInterface == nullptr || *baseInterface == nullptr || !g_slInitialized)
    {
        return false;
    }
    void* before = *baseInterface;
    // Distinguish "interposer disabled, native chain" from "already an SL
    // proxy": slGetNativeInterface returns the underlying base only for a
    // proxy, otherwise it hands back the same pointer.
    void* native = nullptr;
    const sl::Result nativeResult = slGetNativeInterface(before, &native);
    const bool already_proxy = (nativeResult == sl::Result::eOk && native != before);
    if (native != nullptr) static_cast<IUnknown*>(native)->Release();
    const sl::Result result = slUpgradeInterface(baseInterface);
    LOG_INFO(ZRender,
             "Streamline(DLSS 4.5): slUpgradeInterface result={} nativeResult={} "
             "alreadyProxy={} upgraded={} interface={}",
             static_cast<int>(result), static_cast<int>(nativeResult), already_proxy,
             *baseInterface != before, *baseInterface);
    // When the interposer is disabled (or the chain was already a proxy)
    // slUpgradeInterface is eOk but leaves the pointer untouched.
    return result == sl::Result::eOk && *baseInterface != before;
#else
    (void)baseInterface;
    return false;
#endif
}

}  // namespace DLSS
}  // namespace ZEngine
