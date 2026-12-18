// =============================================================================
// ZUnityRenderSmokeTest -- A3-render 离线验证
// -----------------------------------------------------------------------------
// 本机没有 Unity 编辑器，所以这里按 Unity 2023.1 SDK 的 ABI 构造一个 **假的**
// IUnityInterfaces（GUID 注册表），把真实的 WARP D3D12 设备 / command list
// 交给它，完整跑一遍：
//
//   UnityPluginLoad -> GUID 查询 IUnityGraphics + IUnityGraphicsD3D12v7
//   -> ZUnityBridge_FillHostDesc -> ZPluginLoad(Tier A)
//   -> InstallRenderCounter (C 升 A)
//   -> ZTexture_FromNative 借用宿主 RT
//   -> ZRender_GetEventAndDataFunc()(eventId, handle)
//   -> CommandRecordingState 借 Unity 当前 command list
//   -> ZUnityBridge_SetDrawCallback 注入的绘制回调追加 Clear + Copy
//   -> (harness 扮演 Unity) Close / Submit / fence / readback
//   -> 读回像素 == 预期颜色
//
// 这验证了「向宿主 command list 追加一次绘制」的整条链路，而不需要 Unity。
// 唯一仍未覆盖的是「由 Unity 渲染线程触发」那一步（见 UNITY_HOST_A3.md）。
//
// 若机器上没有 WARP 适配器，GPU 读回检查会打印 SKIP 并降级通过；GUID 查询、
// Tier A、设备捕获、纹理借用、回调计数等纯 CPU 检查仍然全部执行。
// =============================================================================

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "ZUnityBridge.h"
#include "ZUnityPluginInterface.h"

#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>

using Microsoft::WRL::ComPtr;

namespace
{
    int g_checks = 0;
    int g_failures = 0;

    void Check(bool in_condition, const char* in_name)
    {
        ++g_checks;
        if (in_condition)
        {
            std::fprintf(stdout, "  [ ok ] %s\n", in_name);
        }
        else
        {
            std::fprintf(stderr, "  [FAIL] %s\n", in_name);
            ++g_failures;
        }
    }

    // ---- 假 Unity 接口注册表 ------------------------------------------------
    ID3D12Device*                 g_device = nullptr;
    ID3D12CommandQueue*           g_queue = nullptr;
    ID3D12GraphicsCommandList*    g_current_list = nullptr;
    ZUnityGraphics*               g_fake_graphics = nullptr;
    ZUnityGraphicsD3D12v7*        g_fake_d3d12 = nullptr;

    int FakeGetRenderer()
    {
        return kZUnityGfxRendererD3D12;
    }
    void* FakeGetDevice()
    {
        return g_device;
    }
    void* FakeGetCommandQueue()
    {
        return g_queue;
    }
    unsigned char FakeCommandRecordingState(ZUnityGraphicsD3D12RecordingState* out_state)
    {
        out_state->commandList = g_current_list;
        return g_current_list != nullptr ? 1 : 0;
    }
    void* FakeGetInterfaceSplit(uint64_t in_high, uint64_t in_low)
    {
        if (in_high == kZUnityGraphicsGUID.high && in_low == kZUnityGraphicsGUID.low)
        {
            return g_fake_graphics;
        }
        if (in_high == kZUnityGraphicsD3D12v7GUID.high &&
            in_low == kZUnityGraphicsD3D12v7GUID.low)
        {
            return g_fake_d3d12;
        }
        return nullptr;  // 未知接口：宿主应降级，不应崩
    }

    // ---- WARP D3D12 上下文 --------------------------------------------------
    struct GpuContext
    {
        ComPtr<ID3D12Device> device;
        ComPtr<ID3D12CommandQueue> queue;
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> command_list;
        ComPtr<ID3D12Resource> render_target;
        ComPtr<ID3D12DescriptorHeap> rtv_heap;
        ComPtr<ID3D12Resource> readback;
        ComPtr<ID3D12Fence> fence;
        HANDLE fence_event = nullptr;
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = {};
        uint64_t row_pitch = 0;
    };

    constexpr uint32_t k_texture_size = 64;

    bool InitWarp(GpuContext& out_gpu)
    {
        ComPtr<IDXGIFactory4> factory;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))))
        {
            return false;
        }
        ComPtr<IDXGIAdapter> adapter;
        if (FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter))))
        {
            return false;
        }
        if (FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0,
                                     IID_PPV_ARGS(&out_gpu.device))))
        {
            return false;
        }

        D3D12_COMMAND_QUEUE_DESC queue_desc = {};
        queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        if (FAILED(out_gpu.device->CreateCommandQueue(&queue_desc,
                                                      IID_PPV_ARGS(&out_gpu.queue))))
        {
            return false;
        }
        if (FAILED(out_gpu.device->CreateCommandAllocator(
                D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&out_gpu.allocator))))
        {
            return false;
        }
        if (FAILED(out_gpu.device->CreateCommandList(
                0, D3D12_COMMAND_LIST_TYPE_DIRECT, out_gpu.allocator.Get(), nullptr,
                IID_PPV_ARGS(&out_gpu.command_list))))
        {
            return false;
        }

        D3D12_HEAP_PROPERTIES default_heap = {};
        default_heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC rt_desc = {};
        rt_desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        rt_desc.Width = k_texture_size;
        rt_desc.Height = k_texture_size;
        rt_desc.DepthOrArraySize = 1;
        rt_desc.MipLevels = 1;
        rt_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        rt_desc.SampleDesc.Count = 1;
        rt_desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        D3D12_CLEAR_VALUE clear = {};
        clear.Format = rt_desc.Format;
        if (FAILED(out_gpu.device->CreateCommittedResource(
                &default_heap, D3D12_HEAP_FLAG_NONE, &rt_desc,
                D3D12_RESOURCE_STATE_RENDER_TARGET, &clear,
                IID_PPV_ARGS(&out_gpu.render_target))))
        {
            return false;
        }

        D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {};
        heap_desc.NumDescriptors = 1;
        heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        if (FAILED(out_gpu.device->CreateDescriptorHeap(&heap_desc,
                                                        IID_PPV_ARGS(&out_gpu.rtv_heap))))
        {
            return false;
        }
        out_gpu.rtv = out_gpu.rtv_heap->GetCPUDescriptorHandleForHeapStart();
        out_gpu.device->CreateRenderTargetView(out_gpu.render_target.Get(), nullptr,
                                               out_gpu.rtv);

        out_gpu.row_pitch = (k_texture_size * 4 + D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1) &
                            ~static_cast<uint64_t>(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1);
        D3D12_HEAP_PROPERTIES readback_heap = {};
        readback_heap.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC readback_desc = {};
        readback_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        readback_desc.Width = out_gpu.row_pitch * k_texture_size;
        readback_desc.Height = 1;
        readback_desc.DepthOrArraySize = 1;
        readback_desc.MipLevels = 1;
        readback_desc.Format = DXGI_FORMAT_UNKNOWN;
        readback_desc.SampleDesc.Count = 1;
        readback_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(out_gpu.device->CreateCommittedResource(
                &readback_heap, D3D12_HEAP_FLAG_NONE, &readback_desc,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                IID_PPV_ARGS(&out_gpu.readback))))
        {
            return false;
        }

        if (FAILED(out_gpu.device->CreateFence(0, D3D12_FENCE_FLAG_NONE,
                                               IID_PPV_ARGS(&out_gpu.fence))))
        {
            return false;
        }
        out_gpu.fence_event = CreateEvent(nullptr, FALSE, FALSE, nullptr);
        return out_gpu.fence_event != nullptr;
    }

    // ---- 绘制回调：向宿主当前 command list 追加命令 -------------------------
    struct DrawContext
    {
        GpuContext* gpu = nullptr;
        bool invoked = false;
        void* received_list = nullptr;
    };

    void CountingDraw(void* in_command_list, void* in_userdata)
    {
        DrawContext* ctx = static_cast<DrawContext*>(in_userdata);
        ctx->invoked = true;
        ctx->received_list = in_command_list;
    }

    void RealDraw(void* in_command_list, void* in_userdata)
    {
        DrawContext* ctx = static_cast<DrawContext*>(in_userdata);
        ctx->invoked = true;
        ctx->received_list = in_command_list;
        GpuContext* gpu = ctx->gpu;
        ID3D12GraphicsCommandList* cl =
            static_cast<ID3D12GraphicsCommandList*>(in_command_list);

        const float color[4] = {0.1f, 0.6f, 0.9f, 1.0f};
        cl->ClearRenderTargetView(gpu->rtv, color, 0, nullptr);

        D3D12_RESOURCE_BARRIER barrier = {};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = gpu->render_target.Get();
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        cl->ResourceBarrier(1, &barrier);

        D3D12_TEXTURE_COPY_LOCATION src = {};
        src.pResource = gpu->render_target.Get();
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.SubresourceIndex = 0;
        D3D12_TEXTURE_COPY_LOCATION dst = {};
        dst.pResource = gpu->readback.Get();
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint.Offset = 0;
        dst.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        dst.PlacedFootprint.Footprint.Width = k_texture_size;
        dst.PlacedFootprint.Footprint.Height = k_texture_size;
        dst.PlacedFootprint.Footprint.Depth = 1;
        dst.PlacedFootprint.Footprint.RowPitch = static_cast<UINT>(gpu->row_pitch);
        cl->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    }

    ZHostDesc MakeDesc()
    {
        ZHostDesc desc = {};
        desc.struct_size = sizeof(ZHostDesc);
        desc.abi_version = ZHOST_ABI_VERSION;
        desc.host_id = "unity-d3d12-warp";
        desc.host_version = "2023.1";
        desc.plugin_version = "0.1.0";
        desc.caps.struct_size = sizeof(ZCapabilities);
        desc.caps.abi_version = ZHOST_ABI_VERSION;
        return desc;
    }
}  // namespace

int main()
{
    std::fprintf(stdout, "ZUnityRenderSmokeTest -- A3-render (WARP D3D12, offline)\n");

    ZUnityGraphics graphics = {};
    graphics.GetRenderer = &FakeGetRenderer;
    ZUnityGraphicsD3D12v7 d3d12 = {};
    d3d12.GetDevice = &FakeGetDevice;
    d3d12.GetCommandQueue = &FakeGetCommandQueue;
    d3d12.CommandRecordingState = &FakeCommandRecordingState;
    ZUnityInterfaces interfaces = {};
    interfaces.GetInterfaceSplit = &FakeGetInterfaceSplit;
    g_fake_graphics = &graphics;
    g_fake_d3d12 = &d3d12;

    GpuContext gpu;
    const bool has_gpu = InitWarp(gpu);
    if (has_gpu)
    {
        g_device = gpu.device.Get();
        g_queue = gpu.queue.Get();
        g_current_list = gpu.command_list.Get();
        std::fprintf(stdout, "  WARP adapter available: GPU readback checks enabled\n");
    }
    else
    {
        // 纯 CPU 路径：句柄只需非空且可比较，不调用任何 D3D12 方法。
        g_device = reinterpret_cast<ID3D12Device*>(static_cast<uintptr_t>(0xDEAD0001));
        g_queue = reinterpret_cast<ID3D12CommandQueue*>(static_cast<uintptr_t>(0xDEAD0002));
        g_current_list = reinterpret_cast<ID3D12GraphicsCommandList*>(static_cast<uintptr_t>(0xDEAD0003));
        std::fprintf(stdout, "  SKIP: WARP adapter unavailable, GPU readback checks skipped\n");
    }

    // ---- UnityPluginLoad：只查询接口，不捕获设备 ----------------------------
    UnityPluginLoad(&interfaces);
    Check(ZUnityBridge_GetRenderer() == kZUnityGfxRendererD3D12,
          "R1 IUnityGraphics GUID resolves and reports D3D12 renderer");
    Check(ZUnityBridge_HasD3D12() == 1,
          "R2 IUnityGraphicsD3D12v7 GUID resolves (version-locked, no guessing)");
    Check(ZUnityBridge_GetDevice() == nullptr,
          "R3 UnityPluginLoad does NOT call GetDevice (render-thread constraint)");

    ZHostDesc desc = MakeDesc();
    Check(ZUnityBridge_FillHostDesc(&desc) == ZResult_OK &&
              desc.graphics_api == ZGraphics_D3D12 && desc.requested_tier == ZTier_A &&
              (desc.caps.bits & ZCap_RenderPassInjection) != 0,
          "R4 FillHostDesc sets D3D12 / Tier A / injection capability");

    ZHandle host = nullptr;
    Check(ZPluginLoad(&desc, &host) == ZResult_OK && host != nullptr,
          "R5 ZPluginLoad succeeds with the Unity-filled host description");
    ZHostDiag diag = {};
    diag.struct_size = sizeof(ZHostDiag);
    (void)ZHost_GetDiagnostics(host, &diag);
    Check(diag.startup_audit_bits == 0,
          "R6 borrowing a Unity device still creates no engine systems (A2 holds)");
    Check(diag.selected_tier == ZTier_C,
          "R7 tier stays C until a render handler is actually registered");

    Check(ZUnityBridge_InstallRenderCounter(host) == ZResult_OK,
          "R8 render event handler registered");
    diag = {};
    diag.struct_size = sizeof(ZHostDiag);
    (void)ZHost_GetDiagnostics(host, &diag);
    Check(diag.selected_tier == ZTier_A,
          "R9 registering the handler with injection capabilities promotes to Tier A");

    // ---- ZTexture_* 所有权契约 ---------------------------------------------
    ZTextureDesc texture_desc = {};
    texture_desc.struct_size = sizeof(ZTextureDesc);
    texture_desc.width = k_texture_size;
    texture_desc.height = k_texture_size;
    texture_desc.mips = 1;
    texture_desc.layers = 1;
    texture_desc.format = ZTextureFormat_RGBA8_UNORM;
    texture_desc.share_kind = ZShared_DXGI;
    texture_desc.native_handle = has_gpu
        ? static_cast<void*>(gpu.render_target.Get())
        : static_cast<void*>(g_device);
    ZTextureHandle texture = nullptr;
    Check(ZTexture_FromNative(&texture_desc, &texture) == ZResult_OK && texture != nullptr,
          "R10 ZTexture_FromNative borrows the host render target");
    ZTextureDesc read_back = {};
    read_back.struct_size = sizeof(ZTextureDesc);
    Check(ZTexture_GetNative(texture, &read_back) == ZResult_OK &&
              read_back.native_handle == texture_desc.native_handle &&
              read_back.width == k_texture_size && read_back.share_kind == ZShared_DXGI,
          "R11 ZTexture_GetNative returns the exact borrowed handle");
    ZTexture_Release(texture);
    Check(ZTexture_GetNative(texture, &read_back) == ZResult_BadArgument,
          "R12 released handle is rejected instead of dereferencing freed memory");

    // ---- 渲染事件：借 command list 追加命令 ---------------------------------
    DrawContext draw = {};
    draw.gpu = &gpu;
    ZUnityBridge_SetDrawCallback(has_gpu ? &RealDraw : &CountingDraw, &draw);
    ZRender_GetEventAndDataFunc()(77, host);

    Check(ZUnityBridge_GetEventCount() == 1 && ZUnityBridge_GetLastEventId() == 77,
          "R13 render event reaches the native handler");
    Check(ZUnityBridge_CaptureDevice() == ZResult_OK &&
              ZUnityBridge_GetDevice() == g_device &&
              ZUnityBridge_GetCommandQueue() == g_queue,
          "R14 GetDevice / GetCommandQueue captured on the render-event path");
    Check(ZUnityBridge_GetDrawCallCount() == 1 && draw.invoked &&
              draw.received_list == g_current_list,
          "R15 CommandRecordingState supplied the host command list to the draw callback");

    // ---- GPU 读回：证明确实有绘制命令被执行 ---------------------------------
    if (has_gpu)
    {
        if (SUCCEEDED(gpu.command_list->Close()))
        {
            ID3D12CommandList* lists[] = {gpu.command_list.Get()};
            gpu.queue->ExecuteCommandLists(1, lists);
            gpu.queue->Signal(gpu.fence.Get(), 1);
            bool waited = false;
            if (SUCCEEDED(gpu.fence->SetEventOnCompletion(1, gpu.fence_event)))
            {
                waited = WaitForSingleObject(gpu.fence_event, 10000) == WAIT_OBJECT_0;
            }
            Check(waited, "R16 command list submitted and fence reached");
            if (waited)
            {
                void* mapped = nullptr;
                if (SUCCEEDED(gpu.readback->Map(0, nullptr, &mapped)) && mapped != nullptr)
                {
                    const uint8_t* pixel = static_cast<const uint8_t*>(mapped);
                    const int dr = std::abs(static_cast<int>(pixel[0]) - 26);
                    const int dg = std::abs(static_cast<int>(pixel[1]) - 153);
                    const int db = std::abs(static_cast<int>(pixel[2]) - 230);
                    Check(dr <= 2 && dg <= 2 && db <= 2 && pixel[3] == 255,
                          "R17 readback pixel matches the ClearRenderTargetView colour "
                          "(draw really executed on the borrowed command list)");
                    gpu.readback->Unmap(0, nullptr);
                }
                else
                {
                    Check(false, "R17 readback Map failed");
                }
            }
        }
        else
        {
            Check(false, "R16 command list Close failed");
        }
        CloseHandle(gpu.fence_event);
    }

    // ---- 卸载 --------------------------------------------------------------
    Check(ZPluginUnload(host) == ZResult_OK, "R18 session unloads");
    UnityPluginUnload();
    Check(ZUnityBridge_IsLoaded() == 0 && ZUnityBridge_HasD3D12() == 0,
          "R19 UnityPluginUnload clears device interfaces");
    diag = {};
    diag.struct_size = sizeof(ZHostDiag);
    (void)ZHost_GetDiagnostics(nullptr, &diag);
    Check(diag.live_instance_count == 0, "R20 no leaked plugin instances");

    std::fprintf(stdout, "\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
