# A3：Unity 宿主接入（控制通道 + 渲染设备接入）

> **状态：三个阶段的代码都已落地，离线验证全部通过；Unity 内的运行时验证
> 待在有 Unity 编辑器的环境执行。** 前置：`ZHOST_ABI_SPEC.md`（P0）、
> `AGENTS.md §0`。主文档：`integration/unity/README.md`。

---

## 1. A3 的验收定义

`ZHOST_ABI_SPEC.md §10` 的 A3 原本写的是「`GL.IssuePluginEvent` 画出 ZEngine
三角形，宿主帧率不掉、无 device 冲突」。实际落地时把 A3 拆成两步：

| 阶段 | 内容 | 状态 |
|---|---|---|
| A3-control | 宿主↔插件的控制通道：`ZPluginLoad`、GUID 注册表、能力协商、`CommandBuffer.IssuePluginEventAndData` 触发第一个回调 | **已落地**，13 native + 30 C# checks；Unity 内验证待执行 |
| A3-render | 按 GUID 查 `IUnityGraphicsD3D12v7`、借 `ID3D12Device` 与 `CommandRecordingState` 的当前 command list、追加绘制命令、`ZTexture_*` 句柄借用 | **已落地**，WARP D3D12 离线 harness 20 checks 全过（含读回像素）；真实 Unity 内的三角形 PSO 仍需编辑器 |
| **A3-overlay（本次）** | `ZEffect_Dispatch` 叠加式派发：借宿主 depth/normal/color → 效果写独立 output RT → 宿主自行合成 | **已落地**，WARP D3D12 离线 harness 22 checks 全过（读回证明输入纹理逐字节未变）；真实 Unity 的合成 pass 与效果包加载仍需编辑器 |

拆的理由：控制通道是渲染通道的前置条件，且可以完全离线验证；混在一起会让
「回调到底有没有被 Unity 触发」和「绘制为什么是黑的」两个问题纠缠不清。
A3-render 的离线 harness 用一个假的 `IUnityInterfaces` 提供 **真实的 WARP
D3D12 设备**，因此「向宿主 command list 追加一次绘制并执行」这一步不需要
Unity 也能被证明（见 §4）。A3-overlay 在此基础上把「写哪里」也纳入验证：
读回 output RT 与借来的宿主 color RT，证明效果**只**改了独立输出。

---

## 2. 关键依据（已核实 Unity 源码）

| 事实 | 路径 |
|---|---|
| `CommandBuffer.IssuePluginEventAndData(IntPtr callback, int eventID, IntPtr data)` | `../unity2023.1/Runtime/Export/Graphics/RenderingCommandBuffer.cs:1151` |
| native 侧 `AddIssuePluginEventAndData((UnityRenderingEventAndData)callback, eventID, data)` | `.../RenderingCommandBuffer.bindings.h:680-684` |
| `UnityRenderingEventAndData = void(*)(int eventId, void* data)` | `.../Runtime/PluginInterface/Headers/IUnityGraphics.h:61-62` |
| `IUnityInterfaces` 是 GUID 注册表，`Get<T>()` 编译期映射 GUID | `.../IUnityInterface.h:159-188` |
| `UnityPluginLoad(IUnityInterfaces*)` / `UnityPluginUnload()` 按符号名解析 | `.../IUnityInterface.h:195-198`、`Runtime/Misc/Plugins.cpp:483-487` |
| native 二进制由 `PluginImporter` 管理平台设置 | `…/Editor/Mono/ImportSettings/DefaultPluginImporterExtension.cs` 等 |

**决定性的一点**：`UnityRenderingEventAndData` 与 `ZHostABI.h` 的
`ZRenderEventAndDataFunc` 都是 `void(int, void*)`，所以
`ZRender_GetEventAndDataFunc()` 的返回值可以**原样**作为
`IssuePluginEventAndData` 的第一个参数，不需要任何 C++ 转发桩。
`data` 直接传 `ZHostSession.Handle` —— native 侧把它当 `ZHandle` 解引用。

按 `AGENTS.md §1`，Unity 头文件**没有复制进仓库**；`ZUnityBridge.h` 只按 ABI
契约重新声明了最小入口，并用 `void*` 接住 `IUnityInterfaces`，A3 不解析它
（也就没有 vtable 顺序风险）。

---

## 3. 设计要点

### 3.1 三层各就各位

```
L3  com.zengine.host/Runtime/*.cs  +  native/ZUnityBridge.cpp   ← 每宿主一份薄壳
         ↕ ZHost C ABI
L2  ZHostPlugin.cpp（std-only，两个 target 共用同一份源码）        ← 无宿主依赖
         ↕
L1  A3-control 走 Tier C 控制通道；A3-render / A3-overlay 升 Tier A，
    借宿主 device 与当前 command list，插件不创建设备、不提交、不 Present
```

`ZEngineHost.dll` 只由 `ZHostPlugin.cpp` + `ZUnityBridge.cpp` 构成，**不链接
`ZRuntime`**。这让 A2 的「链接期证据」在 Unity 侧依然成立：加载路径里出现
任何引擎系统都会让这个 DLL 构建失败。

### 3.2 渲染线程不回调托管代码

Unity 在渲染线程触发插件事件。若把 C# 委托转成函数指针交给 native，就要处理
MonoPInvokeCallback、域重载、GC 固定等一堆问题，且很难离线验证。
A3 改为：native 侧注册一个纯 C++ 的 `ZHost.RenderEventHandler`
（`ZUnityBridge_InstallRenderCounter`），回调里只递增原子计数；C# 每帧用
`ZUnityBridge_GetEventCount()` 读。计数增长即证明整条链路通了，全程零托管回调。

### 3.3 C# 侧刻意无 UnityEngine 依赖

`ZHostABI.cs` / `ZHostSession.cs` 只引用 BCL，因此
`integration/unity/verify/ZHostCsAbiProbe.csproj` 能用 dotnet 直接编译这两份
源文件，加载同一个 `ZEngineHost.dll` 跑真实 P/Invoke。Unity 专属的代码只在
`ZRenderEventDispatcher.cs` 与 `Editor/` 里。

`ZHostABI.ValidateLayout()` 用 `Marshal.SizeOf` 对拍 7 个结构体的尺寸
（`ZHostDesc`=176、`ZCapabilities`=32、`ZHostDeviceHandles`=72、
`ZHostDiag`=32、`ZInterfaceDesc`=40、`ZTextureDesc`=48、
`ZEffectDispatchDesc`=96，均为 x64 实测值）。ABI 漂移会在加载时
抛异常，而不是让宿主读到错位字段。

### 3.4 不提交 `.meta`

`AGENTS.md §2.1` 的「无 `.meta`」针对 ZEngine 自己的资产系统；UPM 包是宿主
分发产物。本包仍不提交 `.meta`，改由
`Editor/ZHostPluginImporter.cs` 的菜单命令设置 `PluginImporter` 平台兼容
（Any Platform → off，Editor + StandaloneWindows64/x86_64 → on）。

---

## 4. 验收结果

离线（本机实测，2026-11-05）：

| 项 | 命令 | 结果 |
|---|---|---|
| Unity 桥 DLL 构建 | `cmake --build build/unity-host --config Release` | 通过，`/W4` 无新增警告，`POST_BUILD` 拷入 UPM 包 |
| A3-control native | `ctest --test-dir build/unity-host -C Release -R ZUnityBridgeSmokeTest` | **13 checks / 0 failures** |
| A3-render WARP | `ctest --test-dir build/unity-host -C Release -R ZUnityRenderSmokeTest` | **20 checks / 0 failures**，WARP 适配器可用，GPU 读回检查启用 |
| A3-overlay WARP | `ctest --test-dir build/unity-host -C Release -R ZUnityOverlaySmokeTest` | **22 checks / 0 failures**，WARP 适配器可用，双 RT 读回检查启用 |
| C# P/Invoke 闭环 | `dotnet run --project integration/unity/verify -- <dll>` | **30 checks / 0 failures**（.NET SDK 8.0.204），含 `ZTexture_*` 所有权、`ZEffect_*` 派发契约与设备降级 |
| DLL 导出名 | `ctypes.WinDLL(...)` 按名取符号 | `UnityPluginLoad` / `UnityPluginUnload` / `ZPlugin_*` / `ZTexture_*` / `ZEffect_*` / `ZRender_GetEventAndDataFunc` / `ZUnityBridge_*` 全部精确导出，无名字修饰 |
| 主工程回归 | `cmake --build build ... --target ZRuntimeShared` + `ctest -C Release -R ZHostAbi` | `ZRuntimeShared` 增量构建通过（仅既有 C4100/C4130 警告），P0 的 native 63 + Python 20 checks 仍 2/2 通过 |
| Unity host 全量 | `ctest --test-dir build/unity-host -C Release` | 3/3 passed（control 13 + render 20 + overlay 22） |

`ZUnityRenderSmokeTest` 的 R17 是 A3-render 的关键证据：读回像素与
`ClearRenderTargetView` 写入的颜色一致，说明命令确实被追加到宿主提供的
command list 并由 GPU 执行，而不只是"函数被调用了"。

`ZUnityOverlaySmokeTest` 的 O18/O19 是 A3-overlay 的关键证据：**同一次提交
读回两块 RT** —— 独立 output RT 在效果矩形内是效果色、矩形外仍是宿主
color；而借来的宿主 color RT 全图逐字节等于初始值。这把「叠加式、不替换
宿主管线」从设计约定变成了可测量的事实。O5–O10 还覆盖未安装 backend、
input 别名 output、死句柄、拒绝派发不计数等错误路径；O20 验证队列一次性
消费，不会泄漏到下一帧。

`ZUnityBridgeSmokeTest` 覆盖：`UnityPluginLoad` 保存接口指针 →
`ZPluginLoad` → `startup_audit_bits == 0`（A2 在 Unity 侧仍成立）→
Tier C → 注册 handler → 以 `callback(eventId, handle)` 形态连续触发 3 次事件
→ 计数/事件 ID 正确 → 卸载 → 无实例泄漏。

`ZHostCsAbiProbe` 覆盖：Unity 入口可从 C# 调用 → 7 个结构体布局自检 →
ABI 版本门禁 → major 不匹配跨语言被拒且错误串含 `host_id` → GUID 注册表 →
会话诊断 → 能力往返 → `ZTexture_*` 所有权 → `ZEffect_*` 的 backend 缺失 /
别名拒绝 / 计数 / `QueueEffect` 降级 →
`Marshal.GetDelegateForFunctionPointer` 触发同一个函数指针 → 事件计数正确 →
`Dispose` 后无泄漏。

**待执行**（需要 Unity 2023.1 编辑器）：按
`integration/unity/com.zengine.host/Samples~/ZHostProbe/README.md` 的 5 步，
进 Play Mode 观察 `render events` 随帧增长。本机只有 Unity 源码树、没有编辑器，
这一步不能由 agent 代跑，不宣称通过。

---

## 5. A3 新增的符号（都属于 L3 Bridge，不进通用 ABI）

control：`UnityPluginLoad` / `UnityPluginUnload` /
`ZUnityBridge_GetInterfaces` / `ZUnityBridge_IsLoaded` /
`ZUnityBridge_InstallRenderCounter` / `ZUnityBridge_GetEventCount` /
`ZUnityBridge_GetLastEventId` / `ZUnityBridge_ResetEventCounter`。

render：`ZUnityBridge_GetRenderer` / `HasD3D12` / `GetDevice` /
`GetCommandQueue` / `CaptureDevice` / `FillHostDesc` / `SetDrawCallback` /
`GetDrawCallCount`。

overlay：`ZUnityBridge_InstallEffectBackend` / `QueueEffect` /
`SetEffectDrawCallback` / `GetEffectDispatchCount`。

这些**不写进 `ZHOST_ABI_SPEC.md` 的通用契约**：它们是 Unity 专属适配，
别的宿主不需要，也不该依赖。通用 ABI 仍只由 `ZHostABI.h` 定义
（`ZTexture_*` / `ZEffect_*` 属于通用 ABI，不在此列）。

---

## 6. 剩余工作

1. **Unity 内验证**：本机没有 Unity 编辑器。按
   `Samples~/ZHostProbe/README.md` 进 Play Mode，确认
   `CommandBuffer.IssuePluginEventAndData` 确实由 Unity 渲染线程触发回调。
2. **真实三角形 PSO**：目前绘制命令由宿主通过
   `ZUnityBridge_SetDrawCallback` 注入，WARP harness 用 `ClearRenderTargetView`
   证明链路通。在真实 Unity 管线里还需要 PSO / root signature / vertex
   buffer，与 Unity 当前 render pass 状态吻合，并在回调返回前恢复描述符、
   顶点缓冲绑定（`IUnityGraphicsD3D12.h:44`
   `kUnityD3D12EventConfigFlag_ModifiesCommandBuffersState`）。
3. **叠加式输出已落地**（A3-overlay），剩下的是**真实 Unity 侧的合成 pass**：
   output RT 由宿主取回后自行合成这一步目前只在 WARP harness 里模拟
   （`ZTexture_GetNative` 取回句柄），Unity 管线里还需要一个真正的合成
   render pass。此外效果包加载（`effect.json` / 包打包 / shader / 参数
   schema）仍是零代码草案；单文件 ZPLS 读写已由 A4 落地，两者不要混淆。
4. **A4 Blender 线已落地**（`doc/plugin/BLENDER_HOST_A4.md`）：
   Python add-on + ZPLS / `.splat` / `.ply` Translator + Tier C 写回，
   离线 80 tests 全过；剩余真实 Blender 内验证、A7 跨宿主对拍；
   A6 绑定生成已落地（`doc/plugin/BINDINGS_A6.md`）。
