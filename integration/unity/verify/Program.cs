// =============================================================================
// ZHostCsAbiProbe -- A3 的 C# 侧离线验证
// -----------------------------------------------------------------------------
// 用 dotnet 直接加载 ZEngineHost.dll，走真实的 P/Invoke：
//   UnityPluginLoad -> 结构体布局自检 -> ABI 版本门禁 -> ZPluginLoad
//   -> 接口注册表 -> ZRender_GetEventAndDataFunc 回调 -> ZPluginUnload
//
// 唯一无法在这里验证的是「回调由 Unity 渲染线程触发」——那一步由
// CommandBuffer.IssuePluginEventAndData 完成，需要 Unity 编辑器与
// Samples~/ZHostProbe。这里用 Marshal.GetDelegateForFunctionPointer 以
// 完全相同的 (int, void*) 签名调用同一个函数指针，覆盖其余全部链路。
//
//   dotnet run --project integration/unity/verify -- <ZEngineHost.dll 绝对路径>
// =============================================================================

using System;
using System.IO;
using System.Runtime.InteropServices;
using ZEngine.Host;

internal static class Program
{
    private static int s_checks;
    private static int s_failures;

    // Unity 按符号名解析的入口（x64 上 __stdcall 与 cdecl 等价）。
    [DllImport("ZEngineHost", CallingConvention = CallingConvention.Winapi)]
    private static extern void UnityPluginLoad(IntPtr in_interfaces);

    [DllImport("ZEngineHost", CallingConvention = CallingConvention.Winapi)]
    private static extern void UnityPluginUnload();

    private static void Check(bool in_condition, string in_name)
    {
        ++s_checks;
        if (in_condition)
        {
            Console.WriteLine("  [ ok ] " + in_name);
        }
        else
        {
            Console.Error.WriteLine("  [FAIL] " + in_name);
            ++s_failures;
        }
    }

    private static int Main(string[] args)
    {
        Console.WriteLine("ZHostCsAbiProbe -- A3 C# P/Invoke host (offline)");
        if (args.Length != 1)
        {
            Console.Error.WriteLine("usage: ZHostCsAbiProbe <path-to-ZEngineHost.dll>");
            return 1;
        }

        string dllPath = Path.GetFullPath(args[0]);
        if (!File.Exists(dllPath))
        {
            Console.Error.WriteLine("native binary not found: " + dllPath);
            return 1;
        }

        NativeLibrary.SetDllImportResolver(typeof(ZHostABI).Assembly,
            (name, assembly, searchPath) =>
                name == ZHostABI.LibraryName ? NativeLibrary.Load(dllPath) : IntPtr.Zero);

        // ---- Unity 加载 DLL -------------------------------------------------
        // 全零的 IUnityInterfaces vtable：GetInterfaceSplit == nullptr，
        // UnityPluginLoad 据此降级 Tier C。必须显式清零，否则会读到野函数指针。
        IntPtr fakeInterfaces = Marshal.AllocHGlobal(32);
        for (int offset = 0; offset < 32; offset += 8)
        {
            Marshal.WriteInt64(fakeInterfaces, offset, 0);
        }
        UnityPluginLoad(fakeInterfaces);
        Check(ZHostABI.ZUnityBridge_IsLoaded() == 1,
              "C1 UnityPluginLoad is reachable from C# and marks the bridge loaded");
        Check(ZHostABI.ZUnityBridge_GetInterfaces() == fakeInterfaces,
              "C2 IUnityInterfaces pointer survives the managed/native boundary");

        // ---- 结构体布局 + ABI ----------------------------------------------
        try
        {
            ZHostABI.ValidateLayout();
            Check(true, "C3 all ten struct layouts match the generated x64 sizeof");
        }
        catch (Exception ex)
        {
            Check(false, "C3 struct layouts match native sizeof: " + ex.Message);
        }

        uint abi = ZHostABI.ZPlugin_GetAbiVersion();
        Check(abi == ZHostABI.ExpectedAbiVersion,
              "C4 native ABI version is 0.1.0 (got 0x" + abi.ToString("X8") + ")");
        string info = ZHostABI.Utf8ToString(ZHostABI.ZPlugin_GetInfo());
        Check(info.Contains("\"abi\":\"0.1.0\"") && info.Contains("\"systems_initialized\":[]"),
              "C5 GetInfo self-reports the empty engine system slice");

        // ---- GUID 注册表 ----------------------------------------------------
        ZInterfaceGUID first = new ZInterfaceGUID();
        ZInterfaceGUID again = new ZInterfaceGUID();
        ZInterfaceGUID other = new ZInterfaceGUID();
        Check(ZHostABI.ZHost_ComputeInterfaceGUID("ZHost.Core", out first) == 0 &&
              ZHostABI.ZHost_ComputeInterfaceGUID("ZHost.Core", out again) == 0 &&
              ZHostABI.ZHost_ComputeInterfaceGUID("ZHost.Other", out other) == 0,
              "C6 ComputeInterfaceGUID callable from C#");
        Check(first.high == again.high && first.low == again.low &&
              (first.high != other.high || first.low != other.low),
              "C7 GUID is deterministic per name and differs across names");

        // ---- ABI major 不匹配必须拒绝 ---------------------------------------
        IntPtr hostId = ZHostABI.Utf8("dotnet-csharp-probe");
        IntPtr hostVersion = ZHostABI.Utf8("8.0");
        ZHostDesc bad = new ZHostDesc();
        bad.struct_size = (uint)Marshal.SizeOf<ZHostDesc>();
        bad.abi_version = 1u << 16;  // major = 1
        bad.host_id = hostId;
        bad.host_version = hostVersion;
        IntPtr rejected = new IntPtr(1);
        int mismatch = ZHostABI.ZPluginLoad(ref bad, out rejected);
        Check(mismatch == (int)ZResult.AbiMismatch && rejected == IntPtr.Zero,
              "C8 ABI major mismatch is refused across C# with out_host cleared");
        string mismatchDetail = ZHostABI.Utf8ToString(ZHostABI.ZPlugin_GetLastError(IntPtr.Zero));
        Check(mismatchDetail.Contains("dotnet-csharp-probe") && mismatchDetail.Contains("abi_major"),
              "C9 rejection error carries host_id and both ABI majors");
        ZHostABI.FreeUtf8(hostId);
        ZHostABI.FreeUtf8(hostVersion);

        // ---- 正常会话 -------------------------------------------------------
        ZHostSession session = new ZHostSession("dotnet-csharp-probe", "8.0");
        Check(session.Handle != IntPtr.Zero, "C10 ZHostSession created (ZPluginLoad OK)");
        ZHostDiag diag = session.Diagnostics();
        Check(diag.startup_audit_bits == 0, "C11 startup_audit_bits == 0 (no engine systems started)");
        Check(diag.live_instance_count == 1, "C12 exactly one live instance");
        Check(diag.selected_tier == (int)ZTier.C, "C13 selected Tier C");
        Check(diag.interface_count >= 2, "C14 built-in interfaces registered");
        Check(ZHostABI.ZHost_GetInterface(session.Handle, first) != IntPtr.Zero,
              "C15 C# can find the built-in Core interface by GUID");
        Check(ZHostABI.ZUnityBridge_HasD3D12() == 0 &&
              ZHostABI.ZUnityBridge_GetDevice() == IntPtr.Zero,
              "C15b empty IUnityInterfaces degrades cleanly (no D3D12 device claimed)");

        ZCapabilities caps = new ZCapabilities();
        caps.struct_size = (uint)Marshal.SizeOf<ZCapabilities>();
        Check(ZHostABI.ZHost_QueryCapabilities(session.Handle, ref caps) == 0 &&
              caps.bits == (ulong)ZCapabilityBit.DataWriteBack,
              "C16 capabilities round-trip exactly what C# declared");

        // ---- ZTexture_* 所有权契约 -------------------------------------------
        ZTextureDesc tex = new ZTextureDesc();
        tex.struct_size = (uint)Marshal.SizeOf<ZTextureDesc>();
        tex.native_handle = fakeInterfaces;  // 借用一个非空宿主句柄
        tex.width = 64;
        tex.height = 64;
        tex.mips = 1;
        tex.layers = 1;
        tex.format = (int)ZTextureFormat.RGBA8_UNORM;
        tex.share_kind = (int)ZSharedHandleKind.DXGI;
        IntPtr borrowed = new IntPtr(1);
        Check(ZHostABI.ZTexture_FromNative(ref tex, out borrowed) == 0 &&
              borrowed != IntPtr.Zero,
              "C16a ZTexture_FromNative borrows the host handle");
        ZTextureDesc gotTex = new ZTextureDesc();
        gotTex.struct_size = (uint)Marshal.SizeOf<ZTextureDesc>();
        Check(ZHostABI.ZTexture_GetNative(borrowed, ref gotTex) == 0 &&
              gotTex.native_handle == fakeInterfaces && gotTex.width == 64,
              "C16b ZTexture_GetNative round-trips the exact handle");
        ZHostABI.ZTexture_Release(borrowed);
        Check(ZHostABI.ZTexture_GetNative(borrowed, ref gotTex) == (int)ZResult.BadArgument,
              "C16c released texture handle is rejected");

        // ---- ZEffect_* 叠加式派发契约（A3-overlay）--------------------------
        IntPtr effectInput = new IntPtr(1);
        IntPtr effectOutput = new IntPtr(1);
        Check(ZHostABI.ZTexture_FromNative(ref tex, out effectInput) == 0 &&
              ZHostABI.ZTexture_FromNative(ref tex, out effectOutput) == 0,
              "C16d two live texture views for the overlay dispatch contract");
        IntPtr effectId = ZHostABI.Utf8("zengine.test.overlay.cs");
        ZEffectDispatchDesc effect = new ZEffectDispatchDesc();
        effect.struct_size = (uint)Marshal.SizeOf<ZEffectDispatchDesc>();
        effect.abi_version = ZHostABI.ExpectedAbiVersion;
        effect.effect_id = effectId;
        effect.input_color = effectInput;
        effect.output = effectOutput;
        effect.width = 64;
        effect.height = 64;
        IntPtr fakeCommandList = new IntPtr(0xBEEF);
        Check(ZHostABI.ZEffect_Dispatch(session.Handle, ref effect, fakeCommandList) ==
                  (int)ZResult.InterfaceNotFound,
              "C16e dispatch without ZHost.EffectBackend is refused from C#");
        effect.input_color = effectOutput;
        Check(ZHostABI.ZEffect_Dispatch(session.Handle, ref effect, fakeCommandList) ==
                  (int)ZResult.BadArgument,
              "C16f input aliasing output is rejected across C#");
        effect.input_color = effectInput;
        Check(ZHostABI.ZEffect_GetDispatchCount(session.Handle) == 0,
              "C16g rejected dispatches do not increment the counter");
        Check(ZHostABI.ZUnityBridge_QueueEffect(ref effect) == 0 &&
              ZHostABI.ZUnityBridge_GetEffectDispatchCount() == 0,
              "C16h QueueEffect is callable and cannot dispatch without D3D12");
        ZHostABI.FreeUtf8(effectId);
        ZHostABI.ZTexture_Release(effectInput);
        ZHostABI.ZTexture_Release(effectOutput);

        // ---- 渲染事件回调（CommandBuffer 会用的那个函数指针）-----------------
        IntPtr callbackPtr = ZHostABI.ZRender_GetEventAndDataFunc();
        Check(callbackPtr != IntPtr.Zero, "C17 GetEventAndDataFunc returns a callable pointer");
        ZRenderEventAndDataFunc callback =
            Marshal.GetDelegateForFunctionPointer<ZRenderEventAndDataFunc>(callbackPtr);

        ZHostABI.ZUnityBridge_ResetEventCounter();
        callback(42, session.Handle);
        Check(ZHostABI.ZUnityBridge_GetEventCount() == 1 &&
              ZHostABI.ZUnityBridge_GetLastEventId() == 42,
              "C18 first render event reaches the native handler with the right id");
        callback(43, session.Handle);
        callback(44, session.Handle);
        Check(ZHostABI.ZUnityBridge_GetEventCount() == 3 &&
              ZHostABI.ZUnityBridge_GetLastEventId() == 44,
              "C19 repeated events accumulate (same path Unity's render thread uses)");

        // ---- 卸载 -----------------------------------------------------------
        session.Dispose();
        ZHostDiag finalDiag = new ZHostDiag();
        finalDiag.struct_size = (uint)Marshal.SizeOf<ZHostDiag>();
        ZHostABI.ZHost_GetDiagnostics(IntPtr.Zero, ref finalDiag);
        Check(finalDiag.live_instance_count == 0, "C20 no leaked instances after Dispose");

        UnityPluginUnload();
        Check(ZHostABI.ZUnityBridge_IsLoaded() == 0, "C21 UnityPluginUnload clears bridge state");
        Marshal.FreeHGlobal(fakeInterfaces);

        Console.WriteLine();
        Console.WriteLine(s_checks + " checks, " + s_failures + " failures");
        return s_failures == 0 ? 0 : 1;
    }
}
