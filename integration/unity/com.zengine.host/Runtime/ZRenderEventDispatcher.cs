// A3 的 Unity 侧那一层：把 ZRender_GetEventAndDataFunc 返回的函数指针
// 直接交给 CommandBuffer.IssuePluginEventAndData。
//
// 签名核对（只读参考）：
//   ../unity2023.1/Runtime/Export/Graphics/RenderingCommandBuffer.cs:1151
//     public void IssuePluginEventAndData(IntPtr callback, int eventID, IntPtr data)
//   ../unity2023.1/Runtime/Export/Graphics/RenderingCommandBuffer.bindings.h:680-684
//     AddIssuePluginEventAndData((UnityRenderingEventAndData)callback, eventID, data)
//   ../unity2023.1/Runtime/PluginInterface/Headers/IUnityGraphics.h:61-62
//     typedef void (*UnityRenderingEventAndData)(int eventId, void* data)
//
// 与 ZHostABI.h 的 ZRenderEventAndDataFunc 完全一致，所以中间不需要任何
// C++ 转发函数 —— data 参数原样传 ZHostSession.Handle 即可。

using System;
using UnityEngine;
using UnityEngine.Rendering;

namespace ZEngine.Host
{
    public sealed class ZRenderEventDispatcher : IDisposable
    {
        private readonly CommandBuffer _commandBuffer;
        private bool _disposed;

        public ZRenderEventDispatcher(string in_name = "ZEngine.RenderEvent")
        {
            _commandBuffer = new CommandBuffer();
            _commandBuffer.name = in_name;
        }

        /// <summary>排队一次插件渲染事件；data 必须是仍存活的 ZHostSession.Handle。</summary>
        public void Queue(int in_event_id, IntPtr in_host)
        {
            if (in_host == IntPtr.Zero)
            {
                throw new ArgumentException("ZHostSession.Handle is null", "in_host");
            }
            _commandBuffer.IssuePluginEventAndData(
                ZHostABI.ZRender_GetEventAndDataFunc(), in_event_id, in_host);
        }

        /// <summary>立即提交（最简单的验证路径；正式接入建议改用 Attach 挂到相机）。</summary>
        public void Submit()
        {
            Graphics.ExecuteCommandBuffer(_commandBuffer);
            _commandBuffer.Clear();
        }

        /// <summary>挂到相机的固定事件点，让 Unity 渲染线程每帧触发。</summary>
        public void Attach(Camera in_camera, CameraEvent in_event)
        {
            in_camera.AddCommandBuffer(in_event, _commandBuffer);
        }

        public void Dispose()
        {
            if (_disposed)
            {
                return;
            }
            _disposed = true;
            _commandBuffer.Dispose();
        }
    }
}
