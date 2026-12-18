// =============================================================================
// ZUnityBridge.cpp -- Unity 宿主适配层（L3 Bridge）实现
// -----------------------------------------------------------------------------
// 只做翻译，不写算法：能力来自 ZHostPlugin.cpp 的 std-only 内核，D3D12 绘制
// 逻辑由宿主/离线 harness 通过 SetDrawCallback / SetEffectDrawCallback 注入。
// 本 TU 不 include d3d12.h，也不 include 任何 ZEngine 引擎系统头。
//
// ★ 线程约束（IUnityGraphicsD3D12.h:63）：GetDevice / GetCommandQueue /
//   CommandRecordingState 只能在渲染/提交线程调用。UnityPluginLoad 可能在别的
//   线程，所以那里只查询并缓存 **接口指针**（GetRenderer 是 thread-safe），
//   设备捕获放到首次渲染事件（OnRenderEvent）。
//
// ★ 叠加式输出（EFFECT_PACKAGE_SPEC.md §8）：OnRenderEvent 从
//   CommandRecordingState 借 Unity 当前 command list，然后走
//   ZEffect_Dispatch -> ZHost.EffectBackend -> 宿主注入的绘制回调。
//   效果只写独立的 output RT，绝不修改借来的宿主纹理。
// =============================================================================

#include "ZUnityBridge.h"
#include "ZUnityPluginInterface.h"

#include <atomic>
#include <mutex>
#include <string>

namespace
{
    std::atomic<void*>    g_unity_interfaces{nullptr};
    std::atomic<int>      g_unity_loaded{0};
    std::atomic<uint64_t> g_event_count{0};
    std::atomic<int>      g_last_event_id{-1};

    // 接口指针只在 UnityPluginLoad / UnityPluginUnload 里写，渲染线程读。
    std::atomic<ZUnityInterfaces*>        g_ifaces{nullptr};
    std::atomic<ZUnityGraphics*>          g_graphics{nullptr};
    std::atomic<ZUnityGraphicsD3D12v7*>   g_d3d12{nullptr};
    std::atomic<int>                      g_renderer{kZUnityGfxRendererNull};
    std::atomic<void*>                    g_device{nullptr};
    std::atomic<void*>                    g_command_queue{nullptr};
    std::atomic<int>                      g_device_captured{0};

    std::mutex             g_draw_mutex;
    ZUnityDrawCallback     g_draw_callback = nullptr;
    void*                  g_draw_userdata = nullptr;
    std::atomic<uint64_t>  g_draw_call_count{0};

    // ---- 叠加式效果状态 ----------------------------------------------------
    std::mutex              g_effect_mutex;
    ZUnityEffectDrawCallback g_effect_draw_callback = nullptr;
    void*                    g_effect_draw_userdata = nullptr;
    ZEffectDispatchDesc      g_queued_effect = {};
    std::string              g_queued_effect_id;  // QueueEffect 深拷贝 effect_id
    bool                     g_effect_queued = false;
    std::atomic<uint64_t>    g_effect_dispatch_count{0};

    // ZHost.EffectBackend 的实现：把派发转给宿主注入的绘制回调。
    // userdata 由 ZEffect_Dispatch 传入（就是 ZHandle），这里不需要。
    ZResult EffectBackendDispatch(void*, const ZEffectDispatchDesc* in_desc,
                                  void* in_command_list)
    {
        ZUnityEffectDrawCallback callback = nullptr;
        void* userdata = nullptr;
        {
            std::lock_guard<std::mutex> guard(g_effect_mutex);
            callback = g_effect_draw_callback;
            userdata = g_effect_draw_userdata;
        }
        if (callback == nullptr)
        {
            return ZResult_InterfaceNotFound;
        }
        callback(in_command_list, in_desc, userdata);
        return ZResult_OK;
    }

    const ZEffectBackendVTable g_effect_backend_vtable = {
        sizeof(ZEffectBackendVTable), &EffectBackendDispatch
    };

    // 原生 handler：Unity 渲染线程直接调用，不跨托管边界。
    void OnRenderEvent(void*, int in_event_id, void* in_data)
    {
        g_event_count.fetch_add(1, std::memory_order_relaxed);
        g_last_event_id.store(in_event_id, std::memory_order_relaxed);

        ZUnityGraphicsD3D12v7* d3d12 = g_d3d12.load(std::memory_order_acquire);
        if (d3d12 == nullptr)
        {
            return;  // 没有图形接口：纯 Tier C 控制通道（A3-control 行为）
        }

        // 首次渲染事件（渲染线程）捕获设备。
        (void)ZUnityBridge_CaptureDevice();

        // ---- 叠加式效果优先 --------------------------------------------------
        bool queued = false;
        ZEffectDispatchDesc snapshot = {};
        std::string id_snapshot;
        {
            std::lock_guard<std::mutex> guard(g_effect_mutex);
            queued = g_effect_queued;
            if (queued)
            {
                snapshot = g_queued_effect;
                id_snapshot = g_queued_effect_id;  // 拷出锁，避免指针悬垂
            }
        }
        if (queued)
        {
            snapshot.effect_id = id_snapshot.c_str();
            ZUnityGraphicsD3D12RecordingState state = {};
            state.commandList = nullptr;
            if (d3d12->CommandRecordingState != nullptr &&
                d3d12->CommandRecordingState(&state) != 0 &&
                state.commandList != nullptr)
            {
                const ZResult result = ZEffect_Dispatch(
                    static_cast<ZHandle>(in_data), &snapshot, state.commandList);
                if (result == ZResult_OK)
                {
                    g_effect_dispatch_count.fetch_add(1, std::memory_order_relaxed);
                    std::lock_guard<std::mutex> guard(g_effect_mutex);
                    g_effect_queued = false;  // 一次性派发；失败则下帧重试
                }
            }
            return;  // 效果路径与 A3-render 的裸绘制回调互斥
        }

        // ---- A3-render 兼容路径 ----------------------------------------------
        ZUnityDrawCallback callback = nullptr;
        void* userdata = nullptr;
        {
            std::lock_guard<std::mutex> guard(g_draw_mutex);
            callback = g_draw_callback;
            userdata = g_draw_userdata;
        }
        if (callback == nullptr || d3d12->CommandRecordingState == nullptr)
        {
            return;
        }

        // 借 Unity 当前正在录制的 command list，追加宿主提供的命令。
        // 这里不自己 Close / Submit / Present —— 那属于宿主。
        ZUnityGraphicsD3D12RecordingState state = {};
        state.commandList = nullptr;
        const unsigned char recording = d3d12->CommandRecordingState(&state);
        if (recording != 0 && state.commandList != nullptr)
        {
            callback(state.commandList, userdata);
            g_draw_call_count.fetch_add(1, std::memory_order_relaxed);
        }
    }

    const ZRenderEventHandlerVTable g_render_counter_vtable = {
        sizeof(ZRenderEventHandlerVTable), 1, &OnRenderEvent, nullptr
    };
}  // namespace

extern "C" ZUNITY_EXPORT void ZUNITY_CALL UnityPluginLoad(void* in_unity_interfaces)
{
    g_unity_interfaces.store(in_unity_interfaces, std::memory_order_relaxed);
    g_unity_loaded.store(1, std::memory_order_relaxed);
    g_event_count.store(0, std::memory_order_relaxed);
    g_last_event_id.store(-1, std::memory_order_relaxed);
    g_draw_call_count.store(0, std::memory_order_relaxed);
    g_effect_dispatch_count.store(0, std::memory_order_relaxed);
    g_device_captured.store(0, std::memory_order_relaxed);
    g_device.store(nullptr, std::memory_order_relaxed);
    g_command_queue.store(nullptr, std::memory_order_relaxed);

    g_ifaces.store(nullptr, std::memory_order_relaxed);
    g_graphics.store(nullptr, std::memory_order_relaxed);
    g_d3d12.store(nullptr, std::memory_order_relaxed);
    g_renderer.store(kZUnityGfxRendererNull, std::memory_order_relaxed);

    {
        std::lock_guard<std::mutex> guard(g_effect_mutex);
        g_effect_queued = false;
        g_queued_effect = {};
        g_queued_effect_id.clear();
        g_effect_draw_callback = nullptr;
        g_effect_draw_userdata = nullptr;
    }
    {
        std::lock_guard<std::mutex> guard(g_draw_mutex);
        g_draw_callback = nullptr;
        g_draw_userdata = nullptr;
    }

    ZUnityInterfaces* ifaces = static_cast<ZUnityInterfaces*>(in_unity_interfaces);
    if (ifaces == nullptr || ifaces->GetInterfaceSplit == nullptr)
    {
        return;  // 宿主未提供接口注册表：保持 Tier C
    }
    g_ifaces.store(ifaces, std::memory_order_release);

    ZUnityGraphics* graphics = static_cast<ZUnityGraphics*>(
        ifaces->GetInterfaceSplit(kZUnityGraphicsGUID.high, kZUnityGraphicsGUID.low));
    if (graphics == nullptr || graphics->GetRenderer == nullptr)
    {
        return;
    }
    g_graphics.store(graphics, std::memory_order_release);
    const int renderer = graphics->GetRenderer();  // IUnityGraphics.h:47 thread safe
    g_renderer.store(renderer, std::memory_order_relaxed);

    if (renderer != kZUnityGfxRendererD3D12)
    {
        return;  // 非 D3D12：明确降级，不猜其它后端
    }

    ZUnityGraphicsD3D12v7* d3d12 = static_cast<ZUnityGraphicsD3D12v7*>(
        ifaces->GetInterfaceSplit(kZUnityGraphicsD3D12v7GUID.high,
                                  kZUnityGraphicsD3D12v7GUID.low));
    // ★ 只认 v7。v2..v6 的 GetCommandQueue / CommandRecordingState 下标不同，
    //   拿错版本会调到别的函数。查不到就降级 Tier C。
    if (d3d12 != nullptr && d3d12->GetDevice != nullptr &&
        d3d12->GetCommandQueue != nullptr && d3d12->CommandRecordingState != nullptr)
    {
        g_d3d12.store(d3d12, std::memory_order_release);
    }
}

extern "C" ZUNITY_EXPORT void ZUNITY_CALL UnityPluginUnload(void)
{
    g_unity_loaded.store(0, std::memory_order_relaxed);
    g_unity_interfaces.store(nullptr, std::memory_order_relaxed);
    g_ifaces.store(nullptr, std::memory_order_relaxed);
    g_graphics.store(nullptr, std::memory_order_relaxed);
    g_d3d12.store(nullptr, std::memory_order_relaxed);
    g_renderer.store(kZUnityGfxRendererNull, std::memory_order_relaxed);
    g_device_captured.store(0, std::memory_order_relaxed);
    g_device.store(nullptr, std::memory_order_relaxed);
    g_command_queue.store(nullptr, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> guard(g_draw_mutex);
        g_draw_callback = nullptr;
        g_draw_userdata = nullptr;
    }
    {
        std::lock_guard<std::mutex> guard(g_effect_mutex);
        g_effect_queued = false;
        g_effect_draw_callback = nullptr;
        g_effect_draw_userdata = nullptr;
    }
}

extern "C" ZUNITY_EXPORT void* ZUnityBridge_GetInterfaces(void)
{
    return g_unity_interfaces.load(std::memory_order_relaxed);
}

extern "C" ZUNITY_EXPORT int ZUnityBridge_IsLoaded(void)
{
    return g_unity_loaded.load(std::memory_order_relaxed);
}

extern "C" ZUNITY_EXPORT ZResult ZUnityBridge_InstallRenderCounter(ZHandle in_host)
{
    ZInterfaceGUID guid = {};
    ZResult result = ZHost_ComputeInterfaceGUID("ZHost.RenderEventHandler", &guid);
    if (result != ZResult_OK)
    {
        return result;
    }

    ZInterfaceDesc desc = {};
    desc.struct_size = sizeof(ZInterfaceDesc);
    desc.abi_version = ZHOST_ABI_VERSION;
    desc.guid = guid;
    desc.revision = 1;
    desc.affinity = ZThread_Render;
    desc.name = "ZHost.RenderEventHandler";
    return ZHost_RegisterInterface(in_host, &desc, &g_render_counter_vtable);
}

extern "C" ZUNITY_EXPORT uint64_t ZUnityBridge_GetEventCount(void)
{
    return g_event_count.load(std::memory_order_relaxed);
}

extern "C" ZUNITY_EXPORT int ZUnityBridge_GetLastEventId(void)
{
    return g_last_event_id.load(std::memory_order_relaxed);
}

extern "C" ZUNITY_EXPORT void ZUnityBridge_ResetEventCounter(void)
{
    g_event_count.store(0, std::memory_order_relaxed);
    g_last_event_id.store(-1, std::memory_order_relaxed);
}

// ---- A3-render：设备接入 ----------------------------------------------------
extern "C" ZUNITY_EXPORT int ZUnityBridge_GetRenderer(void)
{
    return g_renderer.load(std::memory_order_relaxed);
}

extern "C" ZUNITY_EXPORT int ZUnityBridge_HasD3D12(void)
{
    return g_d3d12.load(std::memory_order_acquire) != nullptr ? 1 : 0;
}

extern "C" ZUNITY_EXPORT void* ZUnityBridge_GetDevice(void)
{
    return g_device.load(std::memory_order_relaxed);
}

extern "C" ZUNITY_EXPORT void* ZUnityBridge_GetCommandQueue(void)
{
    return g_command_queue.load(std::memory_order_relaxed);
}

extern "C" ZUNITY_EXPORT ZResult ZUnityBridge_CaptureDevice(void)
{
    ZUnityGraphicsD3D12v7* d3d12 = g_d3d12.load(std::memory_order_acquire);
    if (d3d12 == nullptr)
    {
        return ZResult_CapabilityMissing;
    }
    if (g_device_captured.load(std::memory_order_relaxed) != 0)
    {
        return ZResult_OK;
    }

    // 必须在渲染/提交线程调用（IUnityGraphicsD3D12.h:63）。
    void* device = d3d12->GetDevice();
    void* queue = d3d12->GetCommandQueue();
    g_device.store(device, std::memory_order_relaxed);
    g_command_queue.store(queue, std::memory_order_relaxed);
    if (device == nullptr)
    {
        // 设备可能还没初始化（IUnityGraphics.h:50-51 说 initialize 事件可能被
        // 错过）。不置 captured，下一个渲染事件会重试。
        return ZResult_GraphicsDeviceLost;
    }
    g_device_captured.store(1, std::memory_order_relaxed);
    return ZResult_OK;
}

extern "C" ZUNITY_EXPORT ZResult ZUnityBridge_FillHostDesc(ZHostDesc* inout_desc)
{
    if (inout_desc == nullptr || inout_desc->struct_size < sizeof(ZHostDesc))
    {
        return ZResult_BadArgument;
    }
    if (ZUnityBridge_HasD3D12() != 0)
    {
        inout_desc->graphics_api = ZGraphics_D3D12;
        inout_desc->requested_tier = ZTier_A;
        inout_desc->caps.struct_size = sizeof(ZCapabilities);
        inout_desc->caps.abi_version = ZHOST_ABI_VERSION;
        inout_desc->caps.bits |= ZCap_RenderPassInjection | ZCap_DepthNormalInput;
    }
    else
    {
        inout_desc->graphics_api = ZGraphics_None;
        inout_desc->requested_tier = ZTier_C;
    }
    return ZResult_OK;
}

extern "C" ZUNITY_EXPORT void ZUnityBridge_SetDrawCallback(ZUnityDrawCallback in_callback,
                                                           void* in_userdata)
{
    std::lock_guard<std::mutex> guard(g_draw_mutex);
    g_draw_callback = in_callback;
    g_draw_userdata = in_userdata;
}

extern "C" ZUNITY_EXPORT uint64_t ZUnityBridge_GetDrawCallCount(void)
{
    return g_draw_call_count.load(std::memory_order_relaxed);
}

// ---- A3-overlay：叠加式输出 -------------------------------------------------
extern "C" ZUNITY_EXPORT ZResult ZUnityBridge_InstallEffectBackend(ZHandle in_host)
{
    ZInterfaceGUID guid = {};
    ZResult result = ZHost_ComputeInterfaceGUID("ZHost.EffectBackend", &guid);
    if (result != ZResult_OK)
    {
        return result;
    }
    ZInterfaceDesc desc = {};
    desc.struct_size = sizeof(ZInterfaceDesc);
    desc.abi_version = ZHOST_ABI_VERSION;
    desc.guid = guid;
    desc.revision = 1;
    desc.affinity = ZThread_Render;
    desc.name = "ZHost.EffectBackend";
    return ZHost_RegisterInterface(in_host, &desc, &g_effect_backend_vtable);
}

extern "C" ZUNITY_EXPORT ZResult ZUnityBridge_QueueEffect(
    const ZEffectDispatchDesc* in_desc)
{
    if (in_desc == nullptr || in_desc->struct_size < sizeof(ZEffectDispatchDesc) ||
        in_desc->effect_id == nullptr)
    {
        return ZResult_BadArgument;
    }
    std::lock_guard<std::mutex> guard(g_effect_mutex);
    g_queued_effect = *in_desc;
    g_queued_effect.effect_id = nullptr;  // 下面用深拷贝的 string 覆盖
    g_queued_effect_id = in_desc->effect_id;
    g_effect_queued = true;
    return ZResult_OK;
}

extern "C" ZUNITY_EXPORT void ZUnityBridge_SetEffectDrawCallback(
    ZUnityEffectDrawCallback in_callback, void* in_userdata)
{
    std::lock_guard<std::mutex> guard(g_effect_mutex);
    g_effect_draw_callback = in_callback;
    g_effect_draw_userdata = in_userdata;
}

extern "C" ZUNITY_EXPORT uint64_t ZUnityBridge_GetEffectDispatchCount(void)
{
    return g_effect_dispatch_count.load(std::memory_order_relaxed);
}
