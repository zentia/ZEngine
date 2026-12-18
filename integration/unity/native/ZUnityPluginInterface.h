#pragma once

// =============================================================================
// ZUnityPluginInterface.h -- 按 Unity 2023.1 SDK 的 **ABI 契约** 重新声明的最小子集
// -----------------------------------------------------------------------------
// ★ 按 AGENTS.md §1「copy ideas, not files」，这里没有复制 Unity 头文件，
//   也不 include 它们。只重新声明 A3-render 需要用到的三个结构与 GUID 常量。
//   所有 D3D12 类型都用 void* 表达，因此本文件不需要 d3d12.h。
//
// 依据（只读参考，逐行核对过）：
//   ../unity2023.1/Runtime/PluginInterface/Headers/IUnityInterface.h
//     :12-24   UNITY_INTERFACE_API = __stdcall on Windows（x64 上被忽略）
//     :44-56   UnityInterfaceGUID = { uint64 high, uint64 low }
//     :159-188 IUnityInterfaces 的 4 个函数指针，GetInterfaceSplit(high, low)
//   ../unity2023.1/Runtime/PluginInterface/Headers/IUnityGraphics.h
//     :11-32   UnityGfxRenderer，kUnityGfxRendererD3D12 = 18
//     :45-56   IUnityGraphics 的 4 个函数指针 + GUID
//     :50-51   kUnityGfxDeviceEventInitialize 可能被错过
//     :61-62   UnityRenderingEventAndData = void(int, void*)
//   ../unity2023.1/Runtime/PluginInterface/Headers/IUnityGraphicsD3D12.h
//     :24-27   UnityGraphicsD3D12RecordingState { ID3D12GraphicsCommandList* }
//     :63      ★ "Should only be used on the rendering/submission thread"
//     :64-94   IUnityGraphicsD3D12v7 的 13 个函数指针 + GUID
//
// ★ 版本策略：只认 v7（Unity 2023.1 对应版本，package.json 已声明）。
//   v2..v6 的 vtable 里 GetCommandQueue / CommandRecordingState 的**下标不同**
//   （v6 是 5/9，v7 是 8/12），猜错版本会调到别的函数直接崩。查不到 v7
//   就明确降级 Tier C，不做版本猜测。
// =============================================================================

#include <stdint.h>

#if defined(_WIN32) && !defined(_WIN64)
    #define ZUNITY_IFACE_CALL __stdcall
#else
    #define ZUNITY_IFACE_CALL  // x64：__stdcall 与 cdecl 等价
#endif

typedef struct ZUnityInterfaceGUID
{
    uint64_t high;
    uint64_t low;
} ZUnityInterfaceGUID;

// IUnityInterface.h:56
static const ZUnityInterfaceGUID kZUnityGraphicsGUID = {
    0x7CBA0A9CA4DDB544ULL, 0x8C5AD4926EB17B11ULL
};

// IUnityGraphicsD3D12.h:94
static const ZUnityInterfaceGUID kZUnityGraphicsD3D12v7GUID = {
    0x4624B0DA41B64AACULL, 0x915AABCB9BC3F0D3ULL
};

enum ZUnityGfxRenderer
{
    kZUnityGfxRendererD3D11 = 2,
    kZUnityGfxRendererNull = 4,
    kZUnityGfxRendererOpenGLES30 = 11,
    kZUnityGfxRendererMetal = 16,
    kZUnityGfxRendererOpenGLCore = 17,
    kZUnityGfxRendererD3D12 = 18,
    kZUnityGfxRendererVulkan = 21
};

// IUnityInterfaces（vtable 顺序见 IUnityInterface.h:163-170）
typedef struct ZUnityInterfaces
{
    void* (*GetInterface)(ZUnityInterfaceGUID in_guid);
    void  (*RegisterInterface)(ZUnityInterfaceGUID in_guid, void* in_ptr);
    void* (*GetInterfaceSplit)(uint64_t in_high, uint64_t in_low);
    void  (*RegisterInterfaceSplit)(uint64_t in_high, uint64_t in_low, void* in_ptr);
} ZUnityInterfaces;

// IUnityGraphics（IUnityGraphics.h:45-55）
typedef struct ZUnityGraphics
{
    int  (*GetRenderer)();  // Thread safe，UnityPluginLoad 里可调
    void (*RegisterDeviceEventCallback)(void* in_callback);
    void (*UnregisterDeviceEventCallback)(void* in_callback);
    int  (*ReserveEventIDRange)(int in_count);
} ZUnityGraphics;

// IUnityGraphicsD3D12.h:24-27
typedef struct ZUnityGraphicsD3D12RecordingState
{
    void* commandList;  // ID3D12GraphicsCommandList*
} ZUnityGraphicsD3D12RecordingState;

// IUnityGraphicsD3D12v7（IUnityGraphicsD3D12.h:64-93）—— 下标务必一一对应：
// 0 GetDevice / 1 GetSwapChain / 2 GetSyncInterval / 3 GetPresentFlags /
// 4 GetFrameFence / 5 GetNextFrameFenceValue / 6 ExecuteCommandList /
// 7 SetPhysicalVideoMemoryControlValues / 8 GetCommandQueue /
// 9 TextureFromRenderBuffer / 10 TextureFromNativeTexture /
// 11 ConfigureEvent / 12 CommandRecordingState
typedef struct ZUnityGraphicsD3D12v7
{
    void*    (*GetDevice)();
    void*    (*GetSwapChain)();
    uint32_t (*GetSyncInterval)();
    uint32_t (*GetPresentFlags)();
    void*    (*GetFrameFence)();
    uint64_t (*GetNextFrameFenceValue)();
    uint64_t (*ExecuteCommandList)(void* in_command_list, int in_state_count, void* in_states);
    void     (*SetPhysicalVideoMemoryControlValues)(const void* in_info);
    void*    (*GetCommandQueue)();
    void*    (*TextureFromRenderBuffer)(void* in_render_buffer);
    void*    (*TextureFromNativeTexture)(void* in_texture_id);
    void     (*ConfigureEvent)(int in_event_id, const void* in_config);
    // Unity 的 bool 在 MSVC x64 返回 1 字节，用 unsigned char 才不会读 eax 的脏高位。
    unsigned char (*CommandRecordingState)(ZUnityGraphicsD3D12RecordingState* out_state);
} ZUnityGraphicsD3D12v7;
