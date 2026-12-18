// =============================================================================
// ZHostABI.cs -- Unity 宿主侧的 **手写** 部分（A6 之后）
// -----------------------------------------------------------------------------
// ★ 通用 C ABI 的 enum / struct / delegate / P/Invoke / sizeof 常量全部由
//   `ZHeaderTool.py bindings` 从 engine/Source/Runtime/Host/ZHostABI.h 生成到
//   ZHostABI.generated.cs（同一个 partial class）。本文件只保留三样东西：
//     (1) DLL 名字与 UTF-8 辅助；(2) ValidateLayout() 布局自检；
//     (3) Unity L3 Bridge 专属导出 —— 它们不属于通用 ABI，故不进生成器。
//   不要在任一文件里手写通用 ABI 声明：CTest 的 `bindings --check` 会拦住漂移。
//
// 本文件仍刻意零 UnityEngine 依赖，因此可用 dotnet 离线跑
// integration/unity/verify/ZHostCsAbiProbe.csproj。
// =============================================================================

using System;
using System.Runtime.InteropServices;
using System.Text;

namespace ZEngine.Host
{
    public static partial class ZHostABI
    {
        public const string LibraryName = "ZEngineHost";

        /// <summary>加载时对拍 C# 布局与生成的 x64 sizeof。不符立刻抛异常。</summary>
        public static void ValidateLayout()
        {
            if (IntPtr.Size != 8)
            {
                throw new PlatformNotSupportedException(
                    "ZEngine Host A3 only ships a Windows x64 native binary (IntPtr.Size != 8).");
            }

            Require("ZInterfaceGUID", Marshal.SizeOf<ZInterfaceGUID>(), ExpectedZInterfaceGUIDSize);
            Require("ZInterfaceDesc", Marshal.SizeOf<ZInterfaceDesc>(), ExpectedZInterfaceDescSize);
            Require("ZRenderEventHandlerVTable", Marshal.SizeOf<ZRenderEventHandlerVTable>(), ExpectedZRenderEventHandlerVTableSize);
            Require("ZCapabilities", Marshal.SizeOf<ZCapabilities>(), ExpectedZCapabilitiesSize);
            Require("ZHostDeviceHandles", Marshal.SizeOf<ZHostDeviceHandles>(), ExpectedZHostDeviceHandlesSize);
            Require("ZHostDesc", Marshal.SizeOf<ZHostDesc>(), ExpectedZHostDescSize);
            Require("ZHostDiag", Marshal.SizeOf<ZHostDiag>(), ExpectedZHostDiagSize);
            Require("ZTextureDesc", Marshal.SizeOf<ZTextureDesc>(), ExpectedZTextureDescSize);
            Require("ZEffectDispatchDesc", Marshal.SizeOf<ZEffectDispatchDesc>(), ExpectedZEffectDispatchDescSize);
            Require("ZEffectBackendVTable", Marshal.SizeOf<ZEffectBackendVTable>(), ExpectedZEffectBackendVTableSize);
        }

        private static void Require(string in_name, int in_actual, int in_expected)
        {
            if (in_actual != in_expected)
            {
                throw new InvalidOperationException(
                    "ZHost ABI layout mismatch: " + in_name + " is " + in_actual +
                    " bytes in C#, but the generated ABI expects " + in_expected +
                    " bytes. Regenerate ZHostABI.generated.cs from Runtime/Host/ZHostABI.h.");
            }
        }

        /// <summary>把托管字符串转成 native 拥有的 UTF-8 C 字符串；用完调 FreeUtf8。</summary>
        public static IntPtr Utf8(string in_value)
        {
            if (string.IsNullOrEmpty(in_value))
            {
                return IntPtr.Zero;
            }
            byte[] bytes = Encoding.UTF8.GetBytes(in_value + "\0");
            IntPtr pointer = Marshal.AllocHGlobal(bytes.Length);
            Marshal.Copy(bytes, 0, pointer, bytes.Length);
            return pointer;
        }

        public static void FreeUtf8(IntPtr in_pointer)
        {
            if (in_pointer != IntPtr.Zero)
            {
                Marshal.FreeHGlobal(in_pointer);
            }
        }

        /// <summary>读 native 返回的 UTF-8 C 字符串（不依赖 PtrToStringUTF8 的可用性）。</summary>
        public static string Utf8ToString(IntPtr in_pointer)
        {
            if (in_pointer == IntPtr.Zero)
            {
                return string.Empty;
            }
            int length = 0;
            while (Marshal.ReadByte(in_pointer, length) != 0 && length < 4096)
            {
                ++length;
            }
            if (length == 0)
            {
                return string.Empty;
            }
            byte[] bytes = new byte[length];
            Marshal.Copy(in_pointer, bytes, 0, length);
            return Encoding.UTF8.GetString(bytes);
        }

        // ---- ZUnityBridge_*（Unity 宿主适配层，同一个 DLL）-------------------
        // 这些是 L3 Bridge 专属符号，不写进 ZHOST_ABI_SPEC.md 的通用契约，
        // 因此不在 ZHostABI.h、也不由生成器产出。
        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern int ZUnityBridge_InstallRenderCounter(IntPtr host);

        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern ulong ZUnityBridge_GetEventCount();

        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern int ZUnityBridge_GetLastEventId();

        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern void ZUnityBridge_ResetEventCounter();

        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern IntPtr ZUnityBridge_GetInterfaces();

        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern int ZUnityBridge_IsLoaded();

        // ---- A3-render：设备接入 --------------------------------------------
        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern int ZUnityBridge_GetRenderer();

        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern int ZUnityBridge_HasD3D12();

        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern IntPtr ZUnityBridge_GetDevice();

        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern IntPtr ZUnityBridge_GetCommandQueue();

        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern int ZUnityBridge_FillHostDesc(ref ZHostDesc inout_desc);

        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern ulong ZUnityBridge_GetDrawCallCount();

        // ---- A3-overlay：Unity 侧一次性效果队列 ------------------------------
        // QueueEffect 内部深拷贝 effect_id，调用方可立即 FreeUtf8。
        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern int ZUnityBridge_InstallEffectBackend(IntPtr host);

        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern int ZUnityBridge_QueueEffect(ref ZEffectDispatchDesc desc);

        [DllImport(LibraryName, CallingConvention = CallingConvention.Cdecl)]
        public static extern ulong ZUnityBridge_GetEffectDispatchCount();

        // SetEffectDrawCallback 刻意不暴露给 C#：它运行在 Unity 渲染线程，
        // 托管委托会有 MonoPInvokeCallback / 域重载 / GC 固定风险。
        // 真实 Unity 集成应由 native 侧或宿主自己的 render pass 完成。
    }
}
