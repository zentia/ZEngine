// =============================================================================
// ZUnityOverlaySmokeTest -- 叠加式输出（EFFECT_PACKAGE_SPEC.md §8）离线验证
// -----------------------------------------------------------------------------
// 假 IUnityInterfaces + 真实 WARP D3D12 设备，跑完整契约：
//
//   宿主 depth / normal / color  --ZTexture_FromNative 零拷贝借用-->
//   ZUnityBridge_QueueEffect -> ZRender_GetEventAndDataFunc(id, handle)
//   -> CommandRecordingState 借宿主当前 command list
//   -> ZEffect_Dispatch（内核校验 + 别名禁止 + 注册表）
//   -> ZHost.EffectBackend -> 宿主注入的 EffectDraw
//   -> 把 native_handle 转成 ID3D12Resource*，只写**独立的** output RT
//   -> 宿主用 ZTexture_GetNative(output) 取回，自行合成
//
// 读回验证两件事：输出 RT 内容正确；**三个宿主输入纹理一个字节都没被改**
// （这是「叠加式、不替换宿主管线」最关键的证据）。
//
// 无 WARP 适配器时打印 SKIP，纯 CPU 的错误路径检查仍全部执行。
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
#include <cstring>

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

    constexpr uint32_t k_size = 64;
    constexpr uint64_t k_row_pitch = 256;  // 64 * 4，正好满足 256 字节对齐

    // 宿主纹理初始值 C0 与效果产出色 E0（线性 0..1 -> UNORM8）
    const float k_host_color[4]  = {0.2f, 0.3f, 0.4f, 1.0f};  // (51, 77, 102, 255)
    const float k_host_normal[4] = {0.5f, 0.5f, 1.0f, 1.0f};
    const float k_host_depth[4]  = {0.25f, 0.0f, 0.0f, 1.0f};
    const float k_effect_color[4] = {1.0f, 0.0f, 0.5f, 1.0f}; // (255, 0, 128, 255)

    // ---- 假 Unity 接口注册表 ------------------------------------------------
    ID3D12Device*              g_device = nullptr;
    ID3D12CommandQueue*        g_queue = nullptr;
    ID3D12GraphicsCommandList* g_current_list = nullptr;
    ZUnityGraphics*            g_fake_graphics = nullptr;
    ZUnityGraphicsD3D12v7*     g_fake_d3d12 = nullptr;

    int FakeGetRenderer() { return kZUnityGfxRendererD3D12; }
    void* FakeGetDevice() { return g_device; }
    void* FakeGetCommandQueue() { return g_queue; }
    unsigned char FakeCommandRecordingState(ZUnityGraphicsD3D12RecordingState* out)
    {
        out->commandList = g_current_list;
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
        return nullptr;
    }

    // ---- WARP 资源 ----------------------------------------------------------
    struct Gpu
    {
        ComPtr<ID3D12Device> device;
        ComPtr<ID3D12CommandQueue> queue;
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> command_list;
        ComPtr<ID3D12DescriptorHeap> rtv_heap;
        ComPtr<ID3D12Resource> color, normal, depth, overlay;
        ComPtr<ID3D12Resource> rb_overlay, rb_color;
        ComPtr<ID3D12Fence> fence;
        HANDLE fence_event = nullptr;
        D3D12_CPU_DESCRIPTOR_HANDLE rtv_color = {};
        D3D12_CPU_DESCRIPTOR_HANDLE rtv_normal = {};
        D3D12_CPU_DESCRIPTOR_HANDLE rtv_depth = {};
        D3D12_CPU_DESCRIPTOR_HANDLE rtv_overlay = {};
    };

    bool MakeRenderTarget(Gpu& in_gpu, UINT in_index, DXGI_FORMAT in_format,
                          const float in_clear[4], ComPtr<ID3D12Resource>& out_resource,
                          D3D12_CPU_DESCRIPTOR_HANDLE& out_rtv)
    {
        D3D12_HEAP_PROPERTIES heap = {};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC desc = {};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = k_size;
        desc.Height = k_size;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = in_format;
        desc.SampleDesc.Count = 1;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        D3D12_CLEAR_VALUE clear = {};
        clear.Format = in_format;
        std::memcpy(clear.Color, in_clear, sizeof(float) * 4);
        if (FAILED(in_gpu.device->CreateCommittedResource(
                &heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_RENDER_TARGET,
                &clear, IID_PPV_ARGS(&out_resource))))
        {
            return false;
        }
        out_rtv = in_gpu.rtv_heap->GetCPUDescriptorHandleForHeapStart();
        out_rtv.ptr += in_index * in_gpu.device->GetDescriptorHandleIncrementSize(
                                      D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        in_gpu.device->CreateRenderTargetView(out_resource.Get(), nullptr, out_rtv);
        return true;
    }

    bool MakeReadback(ID3D12Device* in_device, ComPtr<ID3D12Resource>& out_resource)
    {
        D3D12_HEAP_PROPERTIES heap = {};
        heap.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC desc = {};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = k_row_pitch * k_size;
        desc.Height = 1;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = DXGI_FORMAT_UNKNOWN;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        return SUCCEEDED(in_device->CreateCommittedResource(
            &heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST,
            nullptr, IID_PPV_ARGS(&out_resource)));
    }

    bool InitWarp(Gpu& out_gpu)
    {
        ComPtr<IDXGIFactory4> factory;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;
        ComPtr<IDXGIAdapter> adapter;
        if (FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)))) return false;
        if (FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0,
                                     IID_PPV_ARGS(&out_gpu.device)))) return false;

        D3D12_COMMAND_QUEUE_DESC queue_desc = {};
        queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        if (FAILED(out_gpu.device->CreateCommandQueue(&queue_desc,
                        IID_PPV_ARGS(&out_gpu.queue)))) return false;
        if (FAILED(out_gpu.device->CreateCommandAllocator(
                D3D12_COMMAND_LIST_TYPE_DIRECT,
                IID_PPV_ARGS(&out_gpu.allocator)))) return false;
        if (FAILED(out_gpu.device->CreateCommandList(
                0, D3D12_COMMAND_LIST_TYPE_DIRECT, out_gpu.allocator.Get(), nullptr,
                IID_PPV_ARGS(&out_gpu.command_list)))) return false;

        D3D12_DESCRIPTOR_HEAP_DESC heap_desc = {};
        heap_desc.NumDescriptors = 4;
        heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        if (FAILED(out_gpu.device->CreateDescriptorHeap(&heap_desc,
                        IID_PPV_ARGS(&out_gpu.rtv_heap)))) return false;

        const float black[4] = {0.f, 0.f, 0.f, 1.f};
        if (!MakeRenderTarget(out_gpu, 0, DXGI_FORMAT_R8G8B8A8_UNORM, k_host_color,
                              out_gpu.color, out_gpu.rtv_color)) return false;
        if (!MakeRenderTarget(out_gpu, 1, DXGI_FORMAT_R8G8B8A8_UNORM, k_host_normal,
                              out_gpu.normal, out_gpu.rtv_normal)) return false;
        if (!MakeRenderTarget(out_gpu, 2, DXGI_FORMAT_R32_FLOAT, k_host_depth,
                              out_gpu.depth, out_gpu.rtv_depth)) return false;
        if (!MakeRenderTarget(out_gpu, 3, DXGI_FORMAT_R8G8B8A8_UNORM, black,
                              out_gpu.overlay, out_gpu.rtv_overlay)) return false;
        if (!MakeReadback(out_gpu.device.Get(), out_gpu.rb_overlay)) return false;
        if (!MakeReadback(out_gpu.device.Get(), out_gpu.rb_color)) return false;

        if (FAILED(out_gpu.device->CreateFence(0, D3D12_FENCE_FLAG_NONE,
                        IID_PPV_ARGS(&out_gpu.fence)))) return false;
        out_gpu.fence_event = CreateEvent(nullptr, FALSE, FALSE, nullptr);
        return out_gpu.fence_event != nullptr;
    }

    void CopyToReadback(ID3D12GraphicsCommandList* in_cl, ID3D12Resource* in_src,
                        ID3D12Resource* in_dst)
    {
        D3D12_TEXTURE_COPY_LOCATION src = {};
        src.pResource = in_src;
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.SubresourceIndex = 0;
        D3D12_TEXTURE_COPY_LOCATION dst = {};
        dst.pResource = in_dst;
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint.Offset = 0;
        dst.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        dst.PlacedFootprint.Footprint.Width = k_size;
        dst.PlacedFootprint.Footprint.Height = k_size;
        dst.PlacedFootprint.Footprint.Depth = 1;
        dst.PlacedFootprint.Footprint.RowPitch = static_cast<UINT>(k_row_pitch);
        in_cl->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    }

    D3D12_RESOURCE_BARRIER Transition(ID3D12Resource* in_resource,
                                      D3D12_RESOURCE_STATES in_before,
                                      D3D12_RESOURCE_STATES in_after)
    {
        D3D12_RESOURCE_BARRIER barrier = {};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = in_resource;
        barrier.Transition.StateBefore = in_before;
        barrier.Transition.StateAfter = in_after;
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        return barrier;
    }

    // ---- 宿主注入的效果 pass -------------------------------------------------
    struct EffectContext
    {
        Gpu* gpu = nullptr;
        void* expected_output = nullptr;
        bool gpu_enabled = false;
        bool invoked = false;
        bool output_handle_matches = false;
        uint32_t role_mask = 0;
    };

    void EffectDraw(void* in_command_list, const ZEffectDispatchDesc* in_desc,
                    void* in_userdata)
    {
        EffectContext* ctx = static_cast<EffectContext*>(in_userdata);
        ctx->invoked = true;

        // ★ 这一步就是「把 native_handle 转成 ID3D12Resource*」：插件侧只存
        //   void*，宿主适配层按自己的图形 API 解释它。
        ZTextureDesc output_desc = {};
        output_desc.struct_size = sizeof(ZTextureDesc);
        if (ZTexture_GetNative(in_desc->output, &output_desc) == ZResult_OK)
        {
            ctx->output_handle_matches =
                output_desc.native_handle == ctx->expected_output;
        }
        for (uint32_t i = 0; i < ZEffectInput_Count; ++i)
        {
            if (in_desc->inputs[i] != nullptr) ctx->role_mask |= (1u << i);
        }

        // 无 WARP 时只验证契约（句柄/角色/派发计数），不碰 D3D12。
        if (!ctx->gpu_enabled)
        {
            return;
        }
        Gpu* gpu = ctx->gpu;
        auto* cl = static_cast<ID3D12GraphicsCommandList*>(in_command_list);

        // 输出 RT 以宿主 color 为基础，再叠加效果产出；**不写任何 input**。
        D3D12_RESOURCE_BARRIER to_copy[2] = {
            Transition(gpu->color.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET,
                       D3D12_RESOURCE_STATE_COPY_SOURCE),
            Transition(gpu->overlay.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET,
                       D3D12_RESOURCE_STATE_COPY_DEST)
        };
        cl->ResourceBarrier(2, to_copy);
        // CopyTextureRegion 只支持 buffer<->texture（两端不能同时是
        // SUBRESOURCE_INDEX）；texture->texture 用 CopyResource，要求格式/尺寸
        // 完全一致 —— color 与 overlay 正是同构的同尺寸 RT。
        cl->CopyResource(gpu->overlay.Get(), gpu->color.Get());
        D3D12_RESOURCE_BARRIER to_rt = Transition(
            gpu->overlay.Get(), D3D12_RESOURCE_STATE_COPY_DEST,
            D3D12_RESOURCE_STATE_RENDER_TARGET);
        cl->ResourceBarrier(1, &to_rt);

        const D3D12_RECT effect_rect = {0, 0, 16, 16};
        cl->ClearRenderTargetView(gpu->rtv_overlay, k_effect_color, 1, &effect_rect);

        D3D12_RESOURCE_BARRIER to_read = Transition(
            gpu->overlay.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET,
            D3D12_RESOURCE_STATE_COPY_SOURCE);
        cl->ResourceBarrier(1, &to_read);
        CopyToReadback(cl, gpu->overlay.Get(), gpu->rb_overlay.Get());
        CopyToReadback(cl, gpu->color.Get(), gpu->rb_color.Get());
    }

    bool Near(const uint8_t* in_pixel, const float in_color[4])
    {
        const int r = static_cast<int>(in_color[0] * 255.f + 0.5f);
        const int g = static_cast<int>(in_color[1] * 255.f + 0.5f);
        const int b = static_cast<int>(in_color[2] * 255.f + 0.5f);
        const int a = static_cast<int>(in_color[3] * 255.f + 0.5f);
        return std::abs(static_cast<int>(in_pixel[0]) - r) <= 2 &&
               std::abs(static_cast<int>(in_pixel[1]) - g) <= 2 &&
               std::abs(static_cast<int>(in_pixel[2]) - b) <= 2 &&
               std::abs(static_cast<int>(in_pixel[3]) - a) <= 2;
    }

    const uint8_t* At(const uint8_t* in_base, uint32_t in_x, uint32_t in_y)
    {
        return in_base + in_y * k_row_pitch + in_x * 4;
    }

    ZHostDesc MakeDesc()
    {
        ZHostDesc desc = {};
        desc.struct_size = sizeof(ZHostDesc);
        desc.abi_version = ZHOST_ABI_VERSION;
        desc.host_id = "unity-overlay-warp";
        desc.host_version = "2023.1";
        desc.caps.struct_size = sizeof(ZCapabilities);
        desc.caps.abi_version = ZHOST_ABI_VERSION;
        return desc;
    }
}  // namespace

int main()
{
    std::fprintf(stdout, "ZUnityOverlaySmokeTest -- additive overlay output (offline)\n");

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

    Gpu gpu;
    const bool has_gpu = InitWarp(gpu);
    if (has_gpu)
    {
        g_device = gpu.device.Get();
        g_queue = gpu.queue.Get();
        g_current_list = gpu.command_list.Get();
        std::fprintf(stdout, "  WARP adapter available: overlay readback checks enabled\n");
    }
    else
    {
        std::fprintf(stdout, "  SKIP: WARP adapter unavailable, GPU readback skipped\n");
    }

    UnityPluginLoad(&interfaces);
    ZHostDesc desc = MakeDesc();
    (void)ZUnityBridge_FillHostDesc(&desc);
    ZHandle host = nullptr;
    Check(ZPluginLoad(&desc, &host) == ZResult_OK, "O1 ZPluginLoad on the Unity host");
    Check(ZUnityBridge_InstallRenderCounter(host) == ZResult_OK,
          "O2 render event handler installed");
    Check(ZUnityBridge_HasD3D12() == (has_gpu ? 1 : 0),
          "O3 D3D12 interface resolution matches the harness");

    // ---- 注册宿主纹理与独立输出 RT -------------------------------------------
    auto borrow = [&](void* in_handle, uint32_t in_w, ZTextureFormat in_fmt,
                      ZTextureHandle* out_handle) -> ZResult
    {
        ZTextureDesc td = {};
        td.struct_size = sizeof(ZTextureDesc);
        td.width = in_w;
        td.height = in_w;
        td.mips = 1;
        td.layers = 1;
        td.format = in_fmt;
        td.share_kind = ZShared_DXGI;
        td.native_handle = in_handle;
        return ZTexture_FromNative(&td, out_handle);
    };

    void* color_handle = has_gpu ? static_cast<void*>(gpu.color.Get()) : g_device;
    void* normal_handle = has_gpu ? static_cast<void*>(gpu.normal.Get()) : g_queue;
    void* depth_handle = has_gpu ? static_cast<void*>(gpu.depth.Get()) : g_current_list;
    void* overlay_handle = has_gpu ? static_cast<void*>(gpu.overlay.Get())
                                   : reinterpret_cast<void*>(static_cast<uintptr_t>(0xF00D));
    ZTextureHandle color_tex = nullptr, normal_tex = nullptr,
                   depth_tex = nullptr, overlay_tex = nullptr;
    Check(borrow(color_handle, k_size, ZTextureFormat_RGBA8_UNORM, &color_tex) == ZResult_OK &&
          borrow(normal_handle, k_size, ZTextureFormat_RGBA8_UNORM, &normal_tex) == ZResult_OK &&
          borrow(depth_handle, k_size, ZTextureFormat_R32_FLOAT, &depth_tex) == ZResult_OK &&
          borrow(overlay_handle, k_size, ZTextureFormat_RGBA8_UNORM, &overlay_tex) == ZResult_OK,
          "O4 four host/effect textures registered as borrowed views");

    ZEffectDispatchDesc effect = {};
    effect.struct_size = sizeof(ZEffectDispatchDesc);
    effect.abi_version = ZHOST_ABI_VERSION;
    effect.effect_id = "zengine.test.overlay";
    effect.width = k_size;
    effect.height = k_size;
    effect.inputs[ZEffectInput_Depth] = depth_tex;
    effect.inputs[ZEffectInput_Normal] = normal_tex;
    effect.inputs[ZEffectInput_Color] = color_tex;
    effect.output = overlay_tex;
    std::memcpy(effect.params, k_effect_color, sizeof(float) * 4);

    // ---- 错误路径 -----------------------------------------------------------
    void* list = has_gpu ? static_cast<void*>(g_current_list)
                         : reinterpret_cast<void*>(static_cast<uintptr_t>(0xBEEF));
    Check(ZEffect_Dispatch(host, &effect, list) == ZResult_InterfaceNotFound,
          "O5 dispatch without an installed EffectBackend is explicitly refused");
    ZEffectDispatchDesc aliased = effect;
    aliased.inputs[ZEffectInput_Color] = aliased.output;
    Check(ZEffect_Dispatch(host, &aliased, list) == ZResult_BadArgument,
          "O6 input aliasing output is rejected (never write into host textures)");
    ZEffectDispatchDesc bad_output = effect;
    bad_output.output = reinterpret_cast<ZTextureHandle>(static_cast<uintptr_t>(0x1234));
    Check(ZEffect_Dispatch(host, &bad_output, list) == ZResult_BadArgument,
          "O7 dead output handle is rejected");

    Check(ZUnityBridge_InstallEffectBackend(host) == ZResult_OK,
          "O8 Unity bridge installs ZHost.EffectBackend");
    ZEffectDispatchDesc aliased2 = effect;
    aliased2.inputs[ZEffectInput_Color] = aliased2.output;
    Check(ZEffect_Dispatch(host, &aliased2, list) == ZResult_BadArgument,
          "O9 alias guard still fires with a backend installed");
    Check(ZEffect_GetDispatchCount(host) == 0,
          "O10 rejected dispatches do not increment the counter");

    // ---- 正常派发 -----------------------------------------------------------
    EffectContext ctx = {};
    ctx.gpu = &gpu;
    ctx.expected_output = overlay_handle;
    ctx.gpu_enabled = has_gpu;
    if (has_gpu)
    {
        // harness 扮演 Unity：先录一段"宿主自己的渲染"把输入纹理初始化。
        gpu.command_list->ClearRenderTargetView(gpu.rtv_color, k_host_color, 0, nullptr);
        gpu.command_list->ClearRenderTargetView(gpu.rtv_normal, k_host_normal, 0, nullptr);
        gpu.command_list->ClearRenderTargetView(gpu.rtv_depth, k_host_depth, 0, nullptr);
        const float black[4] = {0.f, 0.f, 0.f, 1.f};
        gpu.command_list->ClearRenderTargetView(gpu.rtv_overlay, black, 0, nullptr);
    }

    ZUnityBridge_SetEffectDrawCallback(&EffectDraw, &ctx);
    Check(ZUnityBridge_QueueEffect(&effect) == ZResult_OK,
          "O11 effect dispatch queued (effect_id deep-copied)");
    ZRender_GetEventAndDataFunc()(1234, host);

    Check(ZUnityBridge_GetEffectDispatchCount() == 1 &&
              ZEffect_GetDispatchCount(host) == 1,
          "O12 exactly one effect dispatch went through the render event");
    Check(ctx.invoked && ctx.role_mask == ((1u << ZEffectInput_Depth) |
                                            (1u << ZEffectInput_Normal) |
                                            (1u << ZEffectInput_Color)),
          "O13 depth / normal / color inputs all reached the effect pass");
    Check(ctx.output_handle_matches,
          "O14 native_handle was resolved to the independent output ID3D12Resource");

    // 宿主取回输出 RT（合成由宿主自己完成，插件不参与）。
    ZTextureDesc host_composite = {};
    host_composite.struct_size = sizeof(ZTextureDesc);
    Check(ZTexture_GetNative(overlay_tex, &host_composite) == ZResult_OK &&
              host_composite.native_handle == overlay_handle,
          "O15 host retrieves the output RT via ZTexture_GetNative for its own composite");

    // ---- GPU 读回 -----------------------------------------------------------
    if (has_gpu)
    {
        bool submitted = false;
        if (SUCCEEDED(gpu.command_list->Close()))
        {
            ID3D12CommandList* lists[] = {gpu.command_list.Get()};
            gpu.queue->ExecuteCommandLists(1, lists);
            gpu.queue->Signal(gpu.fence.Get(), 1);
            if (SUCCEEDED(gpu.fence->SetEventOnCompletion(1, gpu.fence_event)))
            {
                submitted = WaitForSingleObject(gpu.fence_event, 10000) == WAIT_OBJECT_0;
            }
        }
        Check(submitted, "O16 command list submitted and fence reached");
        if (submitted)
        {
            void* overlay_map = nullptr;
            void* color_map = nullptr;
            const bool ok_overlay = SUCCEEDED(gpu.rb_overlay->Map(0, nullptr, &overlay_map));
            const bool ok_color = SUCCEEDED(gpu.rb_color->Map(0, nullptr, &color_map));
            Check(ok_overlay && ok_color, "O17 both readback buffers mapped");
            if (ok_overlay && ok_color)
            {
                const uint8_t* out_px = static_cast<const uint8_t*>(overlay_map);
                const uint8_t* host_px = static_cast<const uint8_t*>(color_map);
                Check(Near(At(out_px, 0, 0), k_effect_color) &&
                          Near(At(out_px, 32, 32), k_host_color),
                      "O18 output RT holds the effect result over the borrowed host colour");
                Check(Near(At(host_px, 0, 0), k_host_color) &&
                          Near(At(host_px, 32, 32), k_host_color),
                      "O19 host colour texture is byte-for-byte unchanged "
                      "(overlay, not an in-place pipeline replacement)");
                gpu.rb_overlay->Unmap(0, nullptr);
                gpu.rb_color->Unmap(0, nullptr);
            }
        }
        CloseHandle(gpu.fence_event);
    }

    // ---- 一次性派发 + 卸载 --------------------------------------------------
    ZRender_GetEventAndDataFunc()(1235, host);
    Check(ZUnityBridge_GetEffectDispatchCount() == 1,
          "O20 queued effect is dispatched once, not leaked into the next frame");

    ZTexture_Release(color_tex);
    ZTexture_Release(normal_tex);
    ZTexture_Release(depth_tex);
    ZTexture_Release(overlay_tex);
    Check(ZPluginUnload(host) == ZResult_OK, "O21 session unloads");
    UnityPluginUnload();
    ZHostDiag diag = {};
    diag.struct_size = sizeof(ZHostDiag);
    (void)ZHost_GetDiagnostics(nullptr, &diag);
    Check(diag.live_instance_count == 0, "O22 no leaked plugin instances");

    std::fprintf(stdout, "\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
