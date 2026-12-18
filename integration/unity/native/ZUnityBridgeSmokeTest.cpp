// =============================================================================
// ZUnityBridgeSmokeTest -- A3 的离线可验证部分
// -----------------------------------------------------------------------------
// 本机没有 Unity 编辑器，所以这里模拟 Unity 加载 / 渲染事件的**调用序列**：
//   UnityPluginLoad(interfaces) → ZPluginLoad → InstallRenderCounter
//   → ZRender_GetEventAndDataFunc()(eventId, handle)  [CommandBuffer 会这样调]
//   → 计数递增 → ZPluginUnload → UnityPluginUnload
//
// Unity 内真正由渲染线程触发回调的那一步，只能由
// com.zengine.host/Samples~/ZHostProbe 在编辑器里验证（README 有步骤）。
// 纯 CPU / 无 GPU / 无项目，可在 headless CI 上跑。
// =============================================================================

#include "ZUnityBridge.h"
#include "ZUnityPluginInterface.h"

#include <cstdio>
#include <cstdlib>

// 一个合法的**空**接口注册表：GetInterfaceSplit 返回 nullptr，UnityPluginLoad
// 会据此明确降级 Tier C。不要传一个指向 int 的野指针 —— 新版 UnityPluginLoad
// 会读 ifaces->GetInterfaceSplit，那是越界读。
static void* NullGetInterfaceSplit(uint64_t, uint64_t)
{
    return nullptr;
}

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

    ZHostDesc MakeDesc()
    {
        ZHostDesc desc = {};
        desc.struct_size = sizeof(ZHostDesc);
        desc.abi_version = ZHOST_ABI_VERSION;
        desc.host_id = "unity";
        desc.host_version = "2023.1";
        desc.plugin_version = "0.1.0";
        desc.graphics_api = ZGraphics_D3D12;
        desc.requested_tier = ZTier_C;  // A3 不提交 GPU 命令，只验证事件通道
        desc.caps.struct_size = sizeof(ZCapabilities);
        desc.caps.abi_version = ZHOST_ABI_VERSION;
        desc.caps.bits = ZCap_DataWriteBack;
        desc.log_cb = nullptr;
        return desc;
    }
}  // namespace

int main()
{
    std::fprintf(stdout, "ZUnityBridgeSmokeTest -- A3 Unity host bridge (offline)\n");

    // ---- Unity 加载 DLL（空接口注册表 → 明确降级 Tier C）-------------------
    ZUnityInterfaces fake_interfaces = {};
    fake_interfaces.GetInterfaceSplit = &NullGetInterfaceSplit;
    UnityPluginLoad(&fake_interfaces);
    Check(ZUnityBridge_IsLoaded() == 1, "U1 UnityPluginLoad marks the bridge loaded");
    Check(ZUnityBridge_GetInterfaces() == &fake_interfaces,
          "U2 IUnityInterfaces pointer is retained for future GetDevice use");
    Check(ZUnityBridge_HasD3D12() == 0 && ZUnityBridge_GetDevice() == nullptr,
          "U2b empty interface registry degrades cleanly to Tier C");

    // ---- C# 侧创建宿主会话 -------------------------------------------------
    ZHostDesc desc = MakeDesc();
    ZHandle host = nullptr;
    Check(ZPluginLoad(&desc, &host) == ZResult_OK && host != nullptr,
          "U3 ZPluginLoad succeeds from the Unity host description");

    ZHostDiag diag = {};
    diag.struct_size = sizeof(ZHostDiag);
    (void)ZHost_GetDiagnostics(host, &diag);
    Check(diag.startup_audit_bits == ZStartup_None,
          "U4 loading the Unity bridge still creates no engine systems (A2 holds)");
    Check(diag.selected_tier == ZTier_C, "U5 Unity host stays on Tier C for A3");

    // ---- 注册原生 handler --------------------------------------------------
    Check(ZUnityBridge_InstallRenderCounter(host) == ZResult_OK,
          "U6 native RenderEventHandler registered on the session");

    // ---- CommandBuffer.IssuePluginEventAndData 的 native 调用形态 -----------
    // Unity 会把 (callback, eventID, data) 转成 callback(eventID, data)；
    // data 就是 ZHandle。签名与 UnityRenderingEventAndData 完全一致。
    const ZRenderEventAndDataFunc callback = ZRender_GetEventAndDataFunc();
    Check(callback != nullptr, "U7 GetEventAndDataFunc returns a callable pointer");

    ZUnityBridge_ResetEventCounter();
    callback(42, host);
    Check(ZUnityBridge_GetEventCount() == 1 && ZUnityBridge_GetLastEventId() == 42,
          "U8 first render event reaches the native handler with the right id");
    callback(43, host);
    callback(44, host);
    Check(ZUnityBridge_GetEventCount() == 3 && ZUnityBridge_GetLastEventId() == 44,
          "U9 repeated events accumulate on the render thread path");

    // ---- 卸载 --------------------------------------------------------------
    Check(ZPluginUnload(host) == ZResult_OK, "U10 session unloads");
    UnityPluginUnload();
    Check(ZUnityBridge_IsLoaded() == 0 && ZUnityBridge_GetInterfaces() == nullptr,
          "U11 UnityPluginUnload clears the retained interfaces");

    diag = {};
    diag.struct_size = sizeof(ZHostDiag);
    (void)ZHost_GetDiagnostics(nullptr, &diag);
    Check(diag.live_instance_count == 0, "U12 no leaked plugin instances");

    std::fprintf(stdout, "\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
