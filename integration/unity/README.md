# ZEngine ⇄ Unity 宿主插件（A3）

把 ZEngine 以 **Unity native plugin** 的形态接入。A3 分三步：
A3-control 打通 `CommandBuffer.IssuePluginEventAndData` →
`ZRender_GetEventAndDataFunc` 的控制通道；A3-render 借
`IUnityGraphicsD3D12v7` 的设备与当前 command list 追加绘制；
A3-overlay 借宿主 depth/normal/color，把效果写进独立 output RT
（`EFFECT_PACKAGE_SPEC.md` §8）。插件不拥有 GPU 设备、不替换宿主管线。

规格：`doc/plugin/ZHOST_ABI_SPEC.md`（§5 渲染提交 / §14 实现状态）
设计与验收记录：`doc/plugin/UNITY_HOST_A3.md`

## 目录

```
integration/unity/
├── com.zengine.host/                  # UPM 包根，可直接放进 <Unity项目>/Packages/
│   ├── package.json
│   ├── Runtime/
│   │   ├── ZEngine.Host.Runtime.asmdef
│   │   ├── ZHostABI.generated.cs      # A6 生成：通用 C ABI 的 enum/struct/P/Invoke + sizeof
│   │   ├── ZHostABI.cs                # 手写：Unity 专属导出 + UTF-8 辅助 + 布局自检
│   │   ├── ZHostSession.cs            # 零 UnityEngine 依赖：ZPluginLoad/Unload 生命周期
│   │   └── ZRenderEventDispatcher.cs  # CommandBuffer.IssuePluginEventAndData
│   ├── Editor/
│   │   ├── ZEngine.Host.Editor.asmdef
│   │   └── ZHostPluginImporter.cs    # 菜单：把 DLL 限定到 Win64 / Editor
│   ├── Samples~/ZHostProbe/          # 手动验证样例（MonoBehaviour）
│   └── Plugins/Windows/x86_64/       # 构建产物 ZEngineHost.dll（不入库）
├── native/                           # L3 Bridge 的 C++ 侧（独立 CMake 工程）
│   ├── ZUnityBridge.h / .cpp         # UnityPluginLoad/Unload + 设备接入 + 绘制回调
│   ├── ZUnityPluginInterface.h       # 按 SDK ABI 重声明的 Unity 最小接口子集（不复制头文件）
│   ├── ZUnityBridgeSmokeTest.cpp     # A3-control：模拟 Unity 加载 + 事件序列
│   ├── ZUnityRenderSmokeTest.cpp     # A3-render：假接口 + 真实 WARP D3D12 读回
│   ├── ZUnityOverlaySmokeTest.cpp    # A3-overlay：借宿主纹理 -> 独立 output RT -> 读回
│   └── CMakeLists.txt
└── verify/                           # dotnet C# P/Invoke 验证（不需要 Unity 编辑器）
    ├── ZHostCsAbiProbe.csproj
    └── Program.cs
```

**为什么 native 源码放在 `integration/` 而不是 `engine/Source/Runtime/Host/`**：
后者被 `Runtime/CMakeLists.txt` 的 `GLOB_RECURSE` 扫进 `ZRuntime`。Unity 适配层
含 `UnityPluginLoad` 导出与 Unity 专属符号，不该进引擎主库。

## 构建与离线验证（无需 Unity 编辑器）

在仓库根目录执行：

```
cmake -S integration/unity/native -B build/unity-host
cmake --build build/unity-host --config Release
ctest --test-dir build/unity-host -C Release --output-on-failure

dotnet run --project integration/unity/verify -- integration/unity/com.zengine.host/Plugins/Windows/x86_64/ZEngineHost.dll
```

`POST_BUILD` 会把 `ZEngineHost.dll` 拷进 UPM 包的 `Plugins/Windows/x86_64/`。
DLL 是二进制产物，**不提交到版本库**（目录里只有 README）。

能离线验证到的：
- `ZUnityBridgeSmokeTest`（13 checks）：空 `IUnityInterfaces` → 干净降级
  Tier C；`ZPluginLoad` → 渲染事件序列 → 卸载。
- `ZUnityRenderSmokeTest`（20 checks）：按 GUID 解析 `IUnityGraphics` +
  `IUnityGraphicsD3D12v7` → `FillHostDesc` → Tier A → `ZTexture_*` 借用 →
  `CommandRecordingState` 借宿主 command list → 追加 `Clear` + `Copy` →
  WARP 提交 / fence / **读回像素**。没有 WARP 适配器时打印 SKIP，纯 CPU
  检查仍然全部执行。
- `ZUnityOverlaySmokeTest`（22 checks）：借宿主 depth/normal/color，
  `QueueEffect` → 渲染事件 → `ZEffect_Dispatch` → 宿主注入的效果 pass，
  读回证明 output RT 内容正确、**宿主 color 纹理逐字节未变**；并覆盖
  未装 backend / input 别名 output / 死句柄 / 一次性派发等错误路径。
- `ZHostCsAbiProbe`（30 checks）：真实 C# P/Invoke，7 个结构体的
  `Marshal.SizeOf`、ABI 门禁、GUID 注册表、设备降级、`ZTexture_*` 所有权、
  `ZEffect_*` 派发契约、事件回调、无实例泄漏。

不能离线验证的：**回调是否真的由 Unity 渲染线程触发**、真实 Unity
渲染管线里的三角形 PSO，以及宿主取回 output RT 后的最终合成 pass。
前者需要下面的手动验证，后两者见 `doc/plugin/UNITY_HOST_A3.md §6`。

## Unity 内验证（需要 Unity 2023.1）

1. 先跑上面的构建，确认 DLL 已落到包内。
2. 把 `com.zengine.host` 放进 `<UnityProject>/Packages/`（或用 Package Manager
   以 local package 方式添加）。
3. 菜单 `ZEngine/Host/Configure Native Plugin` 执行一次，把 DLL 限定到
   Editor + StandaloneWindows64 / x86_64。
4. 场景里建空 GameObject 挂 `ZHostProbeSample`，进 Play Mode。
5. 左上角 `render events` 计数应随帧增长，`last id` 跟随帧号。

## 边界

- **仅 Windows x64 / Unity 2023.1 / `IUnityGraphicsD3D12v7`**。其它后端或
  v2..v6 接口一律干净降级 Tier C，不猜 vtable 下标。
- WARP harness 已证明「借宿主 command list 追加绘制并执行」，但**由真实
  Unity 渲染线程触发回调**、以及三角形 PSO 仍需 Unity 编辑器。
- `ZTexture_*` 只做句柄借用与所有权；`native_handle` → `ID3D12Resource*`
  由 L3 Bridge / harness 解释（A3-overlay 已验证），其它图形 API 未实现。
  **宿主的最终合成 pass 仍由宿主自己完成**，插件不参与。
- `ZEffect_Dispatch` 已实现叠加式派发，但**效果包加载**（`effect.json`、
  ZPLS、shader / 参数 schema、预览对拍基准）仍是草案，见
  `ZHOST_ABI_SPEC.md §14.2`。`ZAsset_*` / `ZMcp_*` / `engine-mcp` 也未实现。
- `ZUnityBridge_SetEffectDrawCallback` 只从 native 侧暴露：它运行在 Unity
  渲染线程，不把托管委托传过边界。
- `ZEngineHost.dll` 只含 `ZHostPlugin.cpp`（std-only 内核）+
  `ZUnityBridge.cpp`（宿主适配），**不链接 `ZRuntime`** —— 保持 A2 的能力切片性质。

## `.meta` 约定边界

`AGENTS.md §2.1` 的「不使用 `.meta` sidecar」针对的是 **ZEngine 自己的资产系统**
（`Assets/` / `Scripts/` / `Shaders/` 下的 `.zasset`、`.ts`、`.shader`）。
`integration/` 下的是**第三方宿主的分发包**，遵守宿主规则。本包当前刻意不提交
`.meta`：Unity 会为包内文件自动生成，DLL 的平台兼容设置改由
`ZHostPluginImporter.cs` 的菜单命令完成。若以后需要固定 GUID，可由 Unity 生成
`.meta` 后提交 —— 那是 Unity 包的文件，不属于 ZEngine 资产系统，不违反 §2.1。
