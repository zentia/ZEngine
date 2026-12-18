# ZHostProbe (A3 manual check)

1. Build the native binary and import this package into a Unity 2023.1 project
   (copy `com.zengine.host` into `<Project>/Packages/`, or add it as a local
   package via the Package Manager).
2. Run the Editor menu `ZEngine/Host/Configure Native Plugin` once, to restrict
   `ZEngineHost.dll` to Editor + StandaloneWindows64 / x86_64.
3. Create an empty GameObject in any scene and add `ZHostProbeSample`.
4. Enter Play Mode.

Expected result: the overlay in the top-left shows a monotonically increasing
`render events` count and `last id` tracking the frame number. That proves

```
CommandBuffer.IssuePluginEventAndData(ZRender_GetEventAndDataFunc(), id, handle)
  -> Unity render thread
  -> ZHostPlugin.cpp zhost_render_event_and_data
  -> GUID registry lookup
  -> native ZUnityBridge RenderEventHandler
```

A3-render's device path is implemented in `ZUnityBridge.cpp` and verified
offline by `ZUnityRenderSmokeTest` (fake `IUnityInterfaces` + a real WARP
D3D12 device, with a pixel readback). **This sample stays on the control
path**: it only counts events and does not inject a draw callback. In a real
Unity project, `ZUnityBridge_FillHostDesc` promotes the session to Tier A when
`IUnityGraphicsD3D12v7` is available, and `ZUnityBridge_SetDrawCallback` is
where a host would inject the actual draw. See `doc/plugin/UNITY_HOST_A3.md §6`.
