#pragma once

// =============================================================================
// ZUnityBridge.h -- Unity 宿主适配层（L3 Bridge）的导出声明
// -----------------------------------------------------------------------------
// 参考（只读，不复制文件）：
//   ../unity2023.1/Runtime/PluginInterface/Headers/IUnityInterface.h:159-198
//     IUnityInterfaces 是 GUID 注册表；UnityPluginLoad/Unload 由引擎按符号名
//     解析（Runtime/Misc/Plugins.cpp:483-487）。
//   ../unity2023.1/Runtime/PluginInterface/Headers/IUnityGraphics.h:61-62
//     UnityRenderingEventAndData = void(int eventId, void* data)
//
// ★ 这里刻意 **不 include Unity 的头文件**：它们是 Unity 源码树/SDK 的文件，
//   本仓库按 AGENTS.md §1「copy ideas, not files」。UnityPluginLoad 的参数用
//   void* 接住即可 —— A3 阶段不解析 IUnityInterfaces，只保存指针供以后
//   拿 GetDevice/GetCommandQueue 用。这样零 vtable 顺序风险。
//
// 本 DLL 同时编译 ZHostPlugin.cpp，所以 ZHost_* 全部符号也从这里导出；
// C# 侧 [DllImport("ZEngineHost")] 只需要面对一个二进制。
// =============================================================================

#include <stdint.h>
#include "Runtime/Host/ZHostABI.h"

#if defined(_WIN32)
    #if defined(ZUNITY_BRIDGE_EXPORTS)
        #define ZUNITY_EXPORT __declspec(dllexport)
    #else
        #define ZUNITY_EXPORT
    #endif
    #if !defined(_WIN64)
        #define ZUNITY_CALL __stdcall
    #else
        #define ZUNITY_CALL  // x64 上 __stdcall 被忽略
    #endif
#else
    #define ZUNITY_EXPORT __attribute__((visibility("default")))
    #define ZUNITY_CALL
#endif

#ifdef __cplusplus
extern "C" {
#endif

// ---- Unity native plugin 入口（按符号名被发现）------------------------------
ZUNITY_EXPORT void ZUNITY_CALL UnityPluginLoad(void* in_unity_interfaces);
ZUNITY_EXPORT void ZUNITY_CALL UnityPluginUnload(void);

// ---- 桥接状态（诊断 + 以后的设备接入）----------------------------------------
ZUNITY_EXPORT void* ZUnityBridge_GetInterfaces(void);
ZUNITY_EXPORT int   ZUnityBridge_IsLoaded(void);

// ---- A3 验证用：内置渲染事件计数器 -------------------------------------------
// CommandBuffer.IssuePluginEventAndData 的回调发生在 Unity 渲染线程。让 native
// 侧自己注册 ZHost.RenderEventHandler 并递增原子计数，C# 每帧读这个数即可
// 证明"回调真的被 Unity 触发了"，全程没有渲染线程回调托管代码的风险。
ZUNITY_EXPORT ZResult  ZUnityBridge_InstallRenderCounter(ZHandle in_host);
ZUNITY_EXPORT uint64_t ZUnityBridge_GetEventCount(void);
ZUNITY_EXPORT int      ZUnityBridge_GetLastEventId(void);
ZUNITY_EXPORT void     ZUnityBridge_ResetEventCounter(void);

// ---- A3-render：设备接入 ----------------------------------------------------
// UnityPluginLoad 只查询并缓存 **接口指针**（IUnityGraphics::GetRenderer 是
// thread-safe）。GetDevice / GetCommandQueue / CommandRecordingState 标注了
// "Should only be used on the rendering/submission thread"
// （IUnityGraphicsD3D12.h:63），所以放到首次渲染事件里捕获。
ZUNITY_EXPORT int     ZUnityBridge_GetRenderer(void);   // UnityGfxRenderer 枚举值
ZUNITY_EXPORT int     ZUnityBridge_HasD3D12(void);      // v7 接口是否可用
ZUNITY_EXPORT void*   ZUnityBridge_GetDevice(void);     // ID3D12Device*，可能为 null
ZUNITY_EXPORT void*   ZUnityBridge_GetCommandQueue(void);
ZUNITY_EXPORT ZResult ZUnityBridge_CaptureDevice(void); // 必须在渲染线程调用

// 把查询到的后端信息填进宿主描述：graphics_api / caps(RenderPassInjection|
// DepthNormalInput) / requested_tier=ZTier_A。device 句柄故意留空 ——
// Tier A 通过 CommandRecordingState 借 Unity 当前 command list，不自己提交。
ZUNITY_EXPORT ZResult ZUnityBridge_FillHostDesc(ZHostDesc* inout_desc);

// ---- A3-render：向宿主 command list 追加命令 --------------------------------
// bridge 不 include d3d12.h；绘制逻辑由宿主/离线 harness 注入，符合
// 「L3 Bridge 只做翻译、不写算法」。回调运行在 Unity 渲染线程。
typedef void (*ZUnityDrawCallback)(void* in_command_list, void* in_userdata);
ZUNITY_EXPORT void     ZUnityBridge_SetDrawCallback(ZUnityDrawCallback in_callback,
                                                    void* in_userdata);
ZUNITY_EXPORT uint64_t ZUnityBridge_GetDrawCallCount(void);

// ---- A3-overlay：叠加式输出 ------------------------------------------------
// EFFECT_PACKAGE_SPEC.md §8：借宿主 depth/normal/color -> 效果 pass 写独立的
// output RT -> 宿主取回并自行合成。宿主资源永不被效果修改。
typedef void (*ZUnityEffectDrawCallback)(void* in_command_list,
                                         const ZEffectDispatchDesc* in_desc,
                                         void* in_userdata);

ZUNITY_EXPORT ZResult ZUnityBridge_InstallEffectBackend(ZHandle in_host);
ZUNITY_EXPORT ZResult ZUnityBridge_QueueEffect(const ZEffectDispatchDesc* in_desc);
ZUNITY_EXPORT void    ZUnityBridge_SetEffectDrawCallback(
                          ZUnityEffectDrawCallback in_callback, void* in_userdata);
ZUNITY_EXPORT uint64_t ZUnityBridge_GetEffectDispatchCount(void);

#ifdef __cplusplus
}  // extern "C"
#endif
