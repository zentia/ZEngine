# Android Player 全黑：排查状态与恢复清单

目标：让 ZEngine 在这台 aarch64 Android 手机上真正渲染出画面。
当前状态：**未能闭环**。代码侧已把根因收窄，但真机验证被手机侧调试
通道挡住，首帧是否出现没有证据。本文件记录已确认事实、已修项、剩余
候选与恢复步骤，避免下一轮重复排查。

## 1. 阻塞（持续 4 个 goal round）

- `mcp__phone__android_shell` 一直 `connectFailed`（backend=adb）。
  无线调试会自行关闭；建议改用 Shizuku 后端。
- 文件管理被系统标记为「安全窗口，禁止截屏/读取」，界面装包需 handoff
  完成图案验证。
- Ubuntu proot 侧没有 adb 客户端，`127.0.0.1:5555` 未监听；
  `/sdcard/Android/data/<pkg>/files` 被 FUSE 挡住，读不到引擎日志。
- 本机诊断（`mcp__phone__diagnostics` summary）显示屏幕/无障碍桥接
  正常（bridgeListening=true、a11y.serviceConnected=true、connection=
  connected），所以不是 DSH App 故障，断的只是 shell/ADB 后端。

后果：诊断版 APK 装不上、启动不了、日志读不到。**不要声称画面已出。**

## 2. 已确认的事实链（静态，来自源码）

- `RenderType.h:27`：`#define RHI_SUCCESS true`。
  `MinimalRenderSystem.cpp` 注释明确「Returns true if the frame should be
  skipped」，所以 `PrepareBeforePass` 返回 true = 帧被跳过。
- `DesktopRenderPipelineModule::SubmitDrawLists` 的 Vulkan 分支：
  `const bool recreate_swapchain = vulkan_rhi->PrepareBeforePass(...);`
  `if (recreate_swapchain) { notifySkippedFrameRender(); return; }`
  即返回 true 时提前 return，**不会调用 `SubmitRendering`**。
- `vkQueuePresentKHR` 全仓只在 `VulkanRHI::SubmitRendering` 里调用，
  成功后打一次性日志 `First frame presented (...)`。真机日志里从未出现
  这一行，与「全黑 + 无 fatal + 进程存活」一致。
- `VulkanRHI::PrepareBeforePass` 返回 true 的三种情况：
  (a) `m_Headless`（直接 `return RHI_SUCCESS`）；
  (b) acquire 返回 OUT_OF_DATE（先 `RecreateSwapchain()` 再 return true）；
  (c) SUBOPTIMAL（同上 + NULL submit）。
- `m_Headless` 在 `VulkanRHI::Initialize()` 一次性算死
  （`GetNativeWindowHandle() == nullptr`），之后 host window 到达不会重算。
  headless 时 `m_DeviceExtensions.clear()`（丢掉 VK_KHR_swapchain）、
  不建 surface / swapchain / present queue。
- `RegisterRuntime.cpp`：`REGISTER_SYSTEM(WindowSystem)` 会立即 `new` 实例，
  `ZPlayer_Boot` 在 `START_SYSTEM()` 前调 `SetHostWindowHandle()` 生效，
  因此 `m_Headless` 大概率为 false；`Initialize()` 里
  `CreateWindowSurface()` 在 `InitializePhysicalDevice()` 之前，
  surface 非 null 时 present queue family 能查到。
- instance 扩展无条件包含 `VK_KHR_surface` + `VK_KHR_android_surface`
  （`GetPlatformRequiredExtensions()`，`CreateInstance` 无条件调用），
  不受 headless 影响。
- `GetFramebufferSize()` 在 Android 走 `m_HostWidth/Height`（由
  `ZPlayer_Boot` 设为 2592x1220），不是 0x0，排除 extent 退化。
- 并行渲染路径（`RenderSystem::Tick` -> `BuildRenderSystemFrameCommands`
  -> `RenderDispatchRHICommandsCmd` -> `RHISubmitDrawListsCmd`）最终确实
  走到上面的 `SubmitDrawLists`，present 链存在。

## 3. 渲染帧内容（第 4 轮新排查，已排除「场景空」假设）

- `ZGameSmoke-project/asset/level/1-1.scene` 只有 32 个 GameObject +
  32 个 Transform + 1 个 NavMeshVolumeComponent + 1 个 LevelRes，
  没有 Camera/Light 组件；但 GameObject 通过 `m_DefinitionUrl` 引用
  prefab（player/particle 等），渲染对象由 prefab 实例化提供。
- `ZEditor.ini`：`GlobalRenderingRes=asset/global/rendering.global.json`。
  该文件有 `sky_color` (0.53, 0.81, 0.98 天蓝)、6 面 irradiance +
  6 面 specular + BRDF LUT + color grading LUT、`camera_config`
  （pose / znear 0.1 / zfar 1000 / aspect 1280x768）、`directional_light`。
- 引擎从 `GlobalRenderingRes::m_CameraConfig` 建默认游戏/场景相机
  （`RenderSystem.cpp` 74-132、1050-1080），场景没 Camera 也能有相机。
- `MobileRenderPipelineModule::BuildDrawLists` 的 Vulkan 分支会加
  `DirectionalShadow` + `MainCamera`（`AppendToDrawList`）+ `DebugDraw`。
- 真机日志此前显示 IBL 14 张全部 TRUE、BRDF TRUE、`1-1.scene` 加载成功、
  `PlayerController possessed object 1`。

结论：帧内容配置齐备（相机、天空色、方向光、IBL、主相机 pass 都在）。
若 skybox/clear 正常，画面应是天蓝而非纯黑，所以「全黑」更可能仍是
present/swapchain 没把帧送到屏幕，而不是没有可渲染对象。

### 3.1 第 5 轮补查：Vulkan 输出链完整（又排除两个假设）

- `DesktopRenderPipelineModule::BuildDrawLists` 的 Vulkan 分支与
  `MobileRenderPipelineModule::BuildDrawLists` 的 Vulkan 分支基本等价：
  DirectionalShadow + (PointShadow, Mobile 省略) + MainCamera +
  DebugDraw。「Mobile 缺 pass」不成立。
- `MainCameraPass::AppendToDrawList`（`MainCameraPass.cpp:3413`）按序加入
  `MainCamera.RP1` -> `TAA` -> `Bloom` -> `Tonemap` -> `MainCamera.RP2`；
  RP2 的 `combine_ui` 子 pass 以 `kRP2_Swapchain` 为 color attachment，
  `DrawRp2(vulkan_rhi->m_CurrentSwapchainImageIndex, post_ui_callbacks)`
  把最终颜色直接写进 swapchain image。所以「缺最终 swapchain 写入」
  也不成立。
- 至此帧内容链（相机 -> 场景/天空 -> 后处理 -> swapchain image）逐段确认
  完整。剩下的可解释「纯黑」的路径只剩：draw list 根本没执行
  （`PrepareBeforePass` 每帧返回 true -> `SubmitDrawLists` 提前 return），
  或写好的 swapchain image 没被 `vkQueuePresentKHR` 送出。两者都落在
  present/swapchain 段，见 §5 候选 1-4。

## 4. 已修项（均编译验证 + APK 验签）

| 提交 | 内容 |
|---|---|
| `d6d22b2a` | 一次性诊断日志：Headless probe / PrepareBeforePass state / HEADLESS skip / acquire OUT_OF_DATE / CreateVulkanSurface 结果 |
| `2f8d5347` | `CreateSwapchain` 的 `compositeAlpha` 从硬编码 OPAQUE 改为按 `supportedCompositeAlpha` 选择（Android 驱动常不支持 OPAQUE，会让 swapchain 与 surface 不兼容 -> acquire 持续 OUT_OF_DATE） |
| `53489501` | 诊断日志占位符改用 fmt `{}`（原 `%d` / `0x%x` 数值不会被替换） |

每轮均 `cmake --build build/android-arm64 --target ZGameAndroid` 零错误，
APK 87 MB 对齐/验签 OK。诊断版 APK：
`/sdcard/Download/DSH-Go/ZEngine-arm64-debug.apk`。

## 5. 剩余候选（按优先级，装包后一次日志即可定案）

1. `vkAcquireNextImageKHR` 持续 OUT_OF_DATE/SUBOPTIMAL ->
   `PrepareBeforePass` 每帧返回 true -> `SubmitDrawLists` 提前 return ->
   `vkQueuePresentKHR` 从不执行。诊断日志会打
   `acquire returned OUT_OF_DATE/SUBOPTIMAL`。
2. `m_Headless` 在 Initialize 时为 true -> 每帧 skip。诊断日志会打
   `PrepareBeforePass: HEADLESS -- every frame is skipped` 和
   `Headless probe: hostWindowHandle=0 headless=1`。
3. `CreateVulkanSurface` 返回 VK_NOT_READY（ANativeWindow 晚到）-> surface
   为 null。诊断日志会打 `CreateVulkanSurface failed! VkResult=...`。
4. `vkQueuePresentKHR` 本身失败/OUT_OF_DATE（SwapLogic 重建循环）。
5. 帧内容：skybox/tonemap 输出黑（已排除「场景空」，未排除输出链）。

## 6. 恢复步骤（需要用户）

**只需一步：把诊断版 APK 装上并启动一次。** 提交 `0986fa55` / `5c4937b5`
已让引擎在启动时探测公共目录，把 bqlog 的 `engine_*.log` 与 host log 落到
Ubuntu 可读位置，因此**读日志不再依赖 ADB / Shizuku**：

- 优先 `/sdcard/Download/DSH-Go/zengine-logs/`（Ubuntu 侧可见）；
- 若该目录因 root:root 0770 不可写，退到 `/sdcard/Download/zengine-logs/`；
- 再不行回退 `externalDataPath`（零回归）。
- 日志目录是 `<log_root>/ZEngine/logs/engine_*.log`，host log 是
  `<log_root>/zengine-host.log`；host log 第一行 `log root: ...` 会写明实际选中哪个。

装包方式（任选）：
1. 文件管理器打开 `/sdcard/Download/DSH-Go/ZEngine-arm64-debug.apk` 安装
   （若被判为安全窗口需 handoff 完成图案验证），然后点开 ZEngine；或
2. 恢复 shell 通道后我执行
   `pm install -r /data/local/tmp/zengine.apk` ->
   `am start -W -n com.zengine.player/android.app.NativeActivity`。

启动后我从 Ubuntu 侧直接读日志，看 5 条一次性诊断日志定案，再 `screencap`
验证首帧。注意：读屏截图也被系统安全窗口拦过（`screen image:true` 返回
「安全窗口，禁止截屏/读取」），所以目视验证最好由你直接看手机屏幕，
或恢复 shell 后用 `screencap`。

## 7. 诚实边界

- 未做真机验证，未确认首帧出现，未确认哪个候选是真根因。
- `compositeAlpha` 修复是基于源码/驱动常识的合理修复，不是已证实根因。
- `doc/UNITY_PARITY_ROADMAP.md` 记录的是 Unity 范式改造，与本文件无关。
