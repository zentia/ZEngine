// A3 手动验证样例：挂到场景里任意一个 GameObject，进 Play Mode。
// 每帧经 CommandBuffer.IssuePluginEventAndData 触发一次 native 回调，
// 屏幕左上角显示累计回调次数。计数随帧增长即证明整条链路打通。

using System;
using UnityEngine;

namespace ZEngine.Host.Samples
{
    public sealed class ZHostProbeSample : MonoBehaviour
    {
        private ZHostSession _session;
        private ZRenderEventDispatcher _dispatcher;
        private int _frame;
        private string _status = "initialising";

        private void OnEnable()
        {
            try
            {
                _session = new ZHostSession("unity", Application.unityVersion);
                _dispatcher = new ZRenderEventDispatcher();
                _status = "ZPluginLoad OK | abi 0x" + ZHostABI.ZPlugin_GetAbiVersion().ToString("X8");
            }
            catch (Exception ex)
            {
                _status = ex.Message;
                Debug.LogException(ex);
            }
        }

        private void Update()
        {
            if (_session == null || _dispatcher == null)
            {
                return;
            }
            _dispatcher.Queue(1000 + _frame, _session.Handle);
            _dispatcher.Submit();
            ++_frame;
        }

        private void OnGUI()
        {
            string events = "-";
            string lastId = "-";
            if (_session != null)
            {
                events = ZHostABI.ZUnityBridge_GetEventCount().ToString();
                lastId = ZHostABI.ZUnityBridge_GetLastEventId().ToString();
            }
            GUI.Label(new Rect(12f, 12f, 900f, 90f),
                "ZEngine A3 probe\n" + _status +
                "\nrender events: " + events + "   last id: " + lastId +
                "\nframe: " + _frame);
        }

        private void OnDisable()
        {
            if (_dispatcher != null)
            {
                _dispatcher.Dispose();
                _dispatcher = null;
            }
            if (_session != null)
            {
                _session.Dispose();
                _session = null;
            }
        }
    }
}
