// 零 UnityEngine 依赖的宿主会话。dotnet 验证工程也编译这一份，
// 保证 Unity 侧与主机侧跑的是同一份 P/Invoke 逻辑。

using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;

namespace ZEngine.Host
{
    /// <summary>
    /// 一个 ZPluginLoad / ZPluginUnload 生命周期。宿主拥有它，插件不拥有主循环。
    /// 卸载后 Handle 立即失效（同 free()），不得再传给任何 ZHost_* 接口。
    /// </summary>
    public sealed class ZHostSession : IDisposable
    {
        private IntPtr _handle;
        private readonly List<IntPtr> _strings = new List<IntPtr>();
        private bool _disposed;

        public IntPtr Handle
        {
            get { return _handle; }
        }

        public ZHostSession(string in_host_id, string in_host_version,
                            ZGraphicsAPI in_api = ZGraphicsAPI.D3D12,
                            ZTier in_tier = ZTier.C,
                            ZCapabilityBit in_caps = ZCapabilityBit.DataWriteBack)
        {
            ZHostABI.ValidateLayout();

            uint nativeAbi = ZHostABI.ZPlugin_GetAbiVersion();
            if (nativeAbi != ZHostABI.ExpectedAbiVersion)
            {
                throw new InvalidOperationException(
                    "ZHost ABI version mismatch: C# expects 0x" +
                    ZHostABI.ExpectedAbiVersion.ToString("X8") + ", native reports 0x" +
                    nativeAbi.ToString("X8") + ". Refusing to load.");
            }

            IntPtr hostId = Track(ZHostABI.Utf8(in_host_id));
            IntPtr hostVersion = Track(ZHostABI.Utf8(in_host_version));
            IntPtr pluginVersion = Track(ZHostABI.Utf8("0.1.0"));

            ZHostDesc desc = new ZHostDesc();
            desc.struct_size = (uint)Marshal.SizeOf<ZHostDesc>();
            desc.abi_version = nativeAbi;
            desc.host_id = hostId;
            desc.host_version = hostVersion;
            desc.plugin_version = pluginVersion;
            desc.graphics_api = (int)in_api;
            desc.requested_tier = (int)in_tier;
            desc.caps.struct_size = (uint)Marshal.SizeOf<ZCapabilities>();
            desc.caps.abi_version = nativeAbi;
            desc.caps.bits = (ulong)in_caps;
            desc.caps.max_texture_size = 4096;

            // Unity 宿主若按 GUID 提供了 IUnityGraphicsD3D12v7，就以协商结果
            // 覆盖后端 / Tier / 能力（Tier A）；否则保持调用方给的 Tier C 描述。
            // 设备捕获发生在首次渲染事件，这里不需要任何 device 句柄。
            if (ZHostABI.ZUnityBridge_HasD3D12() != 0)
            {
                ZHostABI.ZUnityBridge_FillHostDesc(ref desc);
            }

            int result = ZHostABI.ZPluginLoad(ref desc, out _handle);
            if (result != (int)ZResult.OK || _handle == IntPtr.Zero)
            {
                FreeStrings();
                string detail = ZHostABI.Utf8ToString(ZHostABI.ZPlugin_GetLastError(IntPtr.Zero));
                throw new InvalidOperationException(
                    "ZPluginLoad failed with " + (ZResult)result + ": " + detail);
            }

            // A3：装一个纯 native 的渲染事件计数器，Unity 渲染线程回调它，
            // 不经过托管代码。C# 每帧读计数即可确认回调确实发生了。
            int install = ZHostABI.ZUnityBridge_InstallRenderCounter(_handle);
            if (install != (int)ZResult.OK)
            {
                ZHostABI.ZPluginUnload(_handle);
                _handle = IntPtr.Zero;
                FreeStrings();
                throw new InvalidOperationException(
                    "ZUnityBridge_InstallRenderCounter failed with " + (ZResult)install);
            }
        }

        public ZHostDiag Diagnostics()
        {
            ZHostDiag diag = new ZHostDiag();
            diag.struct_size = (uint)Marshal.SizeOf<ZHostDiag>();
            int result = ZHostABI.ZHost_GetDiagnostics(_handle, ref diag);
            if (result != (int)ZResult.OK)
            {
                throw new InvalidOperationException("ZHost_GetDiagnostics failed with " + (ZResult)result);
            }
            return diag;
        }

        private IntPtr Track(IntPtr in_pointer)
        {
            if (in_pointer != IntPtr.Zero)
            {
                _strings.Add(in_pointer);
            }
            return in_pointer;
        }

        private void FreeStrings()
        {
            foreach (IntPtr pointer in _strings)
            {
                ZHostABI.FreeUtf8(pointer);
            }
            _strings.Clear();
        }

        public void Dispose()
        {
            if (_disposed)
            {
                return;
            }
            _disposed = true;
            if (_handle != IntPtr.Zero)
            {
                ZHostABI.ZPluginUnload(_handle);
                _handle = IntPtr.Zero;
            }
            FreeStrings();
        }

        ~ZHostSession()
        {
            Dispose();
        }
    }
}
