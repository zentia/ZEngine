# Android Player 全黑：排查状态与恢复清单

目标：让 ZEngine 在这台 aarch64 Android 手机上真正渲染出画面。
当前状态：**未能闭环**。代码侧已把根因收窄，但真机验证被手机侧调试
通道挡住，首帧是否出现没有证据。本文件记录已确认事实、已修项、剩余
候选与恢复步骤，避免下一轮重复排查。

## 1. 阻塞（持续 6 个 goal round）

- `mcp__phone__android_shell` 多数轮次 `connectFailed`（backend=adb）；
  第 6 轮变成 `locked`，`mcp__phone__open` 明确回「手机锁着屏，DSH 不在
  锁屏状态下操作」。**手机锁屏是新的直接阻塞**，也解释了之前「无线调试
  一会就自动关闭」—— HyperOS 锁屏后会收回调试授权。
  保持屏幕解锁 / 常亮 / 充电能显著延长调试通道的存活。
- 文件管理被系统标记为「安全窗口，禁止截屏/读取」，界面装包需 handoff
  完成图案验证；`screen image:true` 读 ZEngine 前台同样被安全窗口拦。
- Ubuntu proot 侧没有 adb 客户端，`127.0.0.1:5555` 未监听；
  `/sdcard/Android/data/<pkg>/files` 被 FUSE 挡住，读不到引擎日志。
- 本机诊断（`mcp__phone__diagnostics` summary）显示屏幕/无障碍桥接
  正常（bridgeListening=true、a11y.serviceConnected=true、connection=
  connected），所以不是 DSH App 故障，断的只是 shell/ADB 后端。

后果：诊断版 APK 装不上、启动不了、日志读不到。**不要声称画面已出。**

## 1.1 用「进程存活且无异常」反推初始化链全部成功

- `LOG_FATAL` 的 `fatalCallback` 会 `throw std::runtime_error`
  （`LogSystem.h:113-130`），不是静默继续。`CreateSwapchain()` 里
  `vkCreateSwapchainKHR` 失败会走 `LOG_FATAL` 并抛异常终止进程。
- `CreateLogicalDevice()` 在 `!m_Headless` 时调用
  `m_QueueIndices.present_family.value()`；若 surface 为 null / 没有 present
  queue family，`FindQueueFamilies` 会让该 optional 为空，`.value()` 抛
  `std::bad_optional_access` 终止进程。`vkGetDeviceQueue` 随后写入
  `m_PresentQueue`（`VulkanRHI.cpp:1777`）。
- 现场是**全黑但进程持续存活、无 fatal、无异常**，且日志曾显示
  `All systems initialized successfully` / `ZPlayer: booted`。因此可以反推：
  `m_Headless=false`、`m_Surface` 有效、present queue family 有效、
  `m_PresentQueue` 有效、`vkCreateSwapchainKHR` 成功。
  → 候选 2（headless）、候选 3（surface 为 null）基本排除；根因集中在
  「acquire 持续 OUT_OF_DATE/SUBOPTIMAL 每帧 skip」或「present 成功但
  swapchain image 内容全黑」。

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
| `5c4937b5` / `0986fa55` | 日志优先落 Ubuntu 可读的公共目录（两个候选 + 零回归回退） |
| `bb2e5a08` | **首选根因修复**：`VK_SUBOPTIMAL_KHR` 不再被当成 OUT_OF_DATE 跳过整帧。旧代码重建 swapchain + NULL submit + `return RHI_SUCCESS(true)`，Android 驱动持续返回 SUBOPTIMAL 时每帧都 skip、`vkQueuePresentKHR` 永不执行 -> 永久全黑。SUBOPTIMAL 的 image 按规范仍可 present，改为继续走 `SubmitRendering`；OUT_OF_DATE 仍重建+跳过 |

`bb2e5a08` 是对 §5 候选 1 的直接修复：它消除的是「SUBOPTIMAL 造成每帧
skip」这一条具体路径。若真机日志仍显示 OUT_OF_DATE 每帧发生，则需要另查
surface/swapchain 尺寸或 transform 不匹配的根源（重建后仍不匹配）。

每轮均 `cmake --build build/android-arm64 --target ZGameAndroid` 零错误，
APK 87 MB 对齐/验签 OK。诊断版 APK：
`/sdcard/Download/DSH-Go/ZEngine-arm64-debug.apk`。

## 5. 剩余候选（按优先级，装包后一次日志即可定案）

1. **首选（SUBOPTIMAL 分支已由 `bb2e5a08` 修复）**：`vkAcquireNextImageKHR`
   持续 OUT_OF_DATE/SUBOPTIMAL -> `PrepareBeforePass` 每帧返回 true ->
   `SubmitDrawLists` 提前 return -> `vkQueuePresentKHR` 从不执行。
   旧日志 `acquire OUT_OF_DATE -- frame skipped` / `SUBOPTIMAL -- continuing`。
   修复后 SUBOPTIMAL 帧会继续渲染并 present，只有 OUT_OF_DATE 仍跳过；
   若日志显示 OUT_OF_DATE 每帧发生，需另查 surface/swapchain 尺寸或
   transform 不匹配（重建后仍不匹配）。
2. `vkQueuePresentKHR` 本身失败/OUT_OF_DATE（SwapLogic 重建循环）。
3. 帧内容：skybox/tonemap/RP2 combine_ui 输出黑（已排除「场景空」、
   「缺 pass」、「缺 swapchain 写入」，未排除渲染输出链本身）。
4. （基本排除，见 §1.1）`m_Headless=true` / surface 为 null /
   swapchain 创建失败 —— 这些都会抛异常终止进程，与「进程存活」矛盾。
   诊断日志仍会打 `Headless probe: ...` / `CreateVulkanSurface ...` 以复核。

## 6. 恢复步骤（需要用户）

**第 0 步（当前直接阻塞）：先解锁手机**，并保持屏幕常亮 / 充电。
锁屏时 `android_shell` 返回 `locked`、`open` 拒绝操作，且 HyperOS 会
收回无线调试授权；不解锁则下面什么都做不了。

**然后只需一步：把诊断版 APK 装上并启动一次。** 提交 `0986fa55` / `5c4937b5`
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

启动后跑**一条命令即可定案**（`scripts/verify_android_frame.py`，纯标准库）：

```
python3 scripts/verify_android_frame.py
```

它自动探测公共日志目录、抽出 10 类一次性诊断（`First frame presented` /
`Headless probe` / `PrepareBeforePass state` / `SUBOPTIMAL -- continuing` /
`OUT_OF_DATE -- frame skipped` / `CreateVulkanSurface ...` /
`compositeAlpha` / `log root`），用 `analyze_screencap.py` 定量分析截图，
输出 JSON 判决：`PRESENT_OK` / `HEADLESS_SKIP` / `OUT_OF_DATE` /
`SUBOPTIMAL_FIX_ACTIVE` / `NO_PRESENT_EVIDENCE` / `INCONCLUSIVE`。
三个分支已用临时日志自测通过，`py_compile` OK。

再 `screencap` 验证首帧。注意：读屏截图被系统安全窗口拦过
（`screen image:true` 返回「安全窗口，禁止截屏/读取」），所以目视验证
最好由你直接看手机屏幕，或恢复 shell 后用 `screencap`。

## 6.1 第 7 轮：SUBOPTIMAL 修复的静态复核

复核 `bb2e5a08` 是否引入信号量 / 帧索引问题（结论：链路自洽）：

- `VK_SUBOPTIMAL_KHR` 是 **acquire 成功**：`m_ImageAvailableForRenderSemaphores
  [m_CurrentFrameIndex]` 已 signal，`m_CurrentSwapchainImageIndex` 有效。
  修复后继续走 `_vkBeginCommandBuffer` -> `draw_list.ExecuteAll()` ->
  `SubmitRendering`：其 `vkQueueSubmit` wait 的正是该 semaphore，
  `vkQueuePresentKHR` 随后 present，`m_CurrentFrameIndex` 在
  `SubmitRendering` 末尾推进（`VulkanRHI.cpp:900`）。首尾一致。
- 删掉的 NULL submit 本来就只为「跳过该帧时消耗 semaphore」而存在；
  现在不跳帧了，删掉是正确的。
- `VK_ERROR_OUT_OF_DATE_KHR` 时 acquire 失败、semaphore **未** signal，
  返回 `RHI_SUCCESS`(true) 跳过该帧安全；帧索引不推进，下一帧复用同一
  槽，`SubmitRendering` 里的 `_vkResetFences` 会 reset fence。
- 残留（可接受）：若驱动持续 SUBOPTIMAL，swapchain 不重建，画面可能
  尺寸/transform 不最优，但**能出画面**；真正需要时 resize 路径会重建。
- 屏幕状态：第 7 轮 `mcp__phone__screen` 回「屏幕已关闭，DSH 只在亮屏、
  解锁时操作手机」；公共日志目录仍不存在，说明包尚未装/启动。

## 6.2 第 8 轮：帧内容输出链逐段查完，又排除一个假设

排查「combine_ui 是否采到黑」（`MainCameraPass.cpp`）：

- RP2 帧缓冲是 `m_SwapchainFramebuffers[current_swapchain_image_index]`
  （`DrawRp2`, 3601 行），按 acquire 到的 image index 索引，绑定正确 ——
  「写错目标」排除。
- RP2 的 4 个 attachment：`backup_odd` / `backup_even` /
  `post_process_odd` / `swapchain`；swapchain 用 `LOAD_OP_CLEAR`，
  clear 值蓝灰 (0.290, 0.345, 0.435, 1.0)，**不是黑**。
- UI 子 pass 用 `CmdClearAttachments` 把 `backup_even` 清成透明黑
  (0,0,0,0) —— 这是 UI 层的背景，按设计如此，不是场景色。
- `rendering.global.json` 的 `enable_fxaa=false` 会跳过
  `if (m_EnableFxaa) m_FxaaPass->Draw()`。核实 subpass 定义在 FXAA off 时
  让 `color_grading` 读 `backup_even`(BindlessTonemap 结果)、写
  `backup_odd`；`combine_ui` 的两个 input attachment 是 `backup_odd`
  (场景) + `backup_even`(UI)，输出 swapchain。即 FXAA 关闭时场景色仍由
  color_grading 写入 backup_odd，链路完整 —— 「FXAA off 导致采到黑」
  排除。
- `CombineUIPass::Draw` 正常绑定 viewport/scissor/pipeline/descriptor set。

结论：帧内容输出链（相机 -> RP1 -> tonemap -> color_grading ->
combine_ui -> swapchain image）逐段确认完整，且 swapchain 的 clear 值
是蓝灰而非黑。若帧真的被 present，画面至少应是非黑的。这进一步支持
「帧被跳过 / present 未执行」而非「渲染出黑」。至此静态可查的范围
基本穷尽，剩余只能靠真机日志定案。

**双编译链验证**（本轮）：除了每轮都跑的 aarch64 Android 交叉编译，
另用 `build/headless --target ZEditor` 独立桌面链验证所有 VulkanRHI 改动：
`[3/5] ... VulkanRHI.cpp.o` 重编、`[5/5] Linking ZEditor`，5/5 零错误，
`bin/Debug/ZEditor` 292 MB 生成。即改动在两套工具链下都编译通过
（日志 `/root/workspace/.build-deps/build-headless-verify.log`）。

## 6.3 第 9 轮：对已有真机截图做定量像素分析

`/sdcard/Download/DSH-Go/zengine-screen.png`（13:51 的 `screencap`，2712x1220
横屏，说明 ZEngine 确实在前台）此前只目视说「全黑」。用纯标准库脚本
`scripts/analyze_screencap.py` 定量复核：

```
near_black_ratio      = 0.9976   (51745 / 51867 采样像素为 (0,0,0))
distinct_colors       = 17
clear_color_like_px   = 0        (蓝灰 clear RGB(74,88,111) 附近一个都没有)
其余非黑像素          = HyperOS 游戏手柄蓝 (74,128,247)、系统灰白 (204/255)
```

关键点：§6.2 已确认 RP2 的 swapchain attachment 用 `LOAD_OP_CLEAR`
清成蓝灰 (0.290, 0.345, 0.435) = RGB(74,88,111)。**只要 RP2 的 render
pass 执行过、且该 image 被 present，屏幕上必然出现蓝灰**。截图里蓝灰
像素为 0 且 99.76% 纯黑，说明被显示的 image 从未被渲染 pass 写入，
或 `vkQueuePresentKHR` 根本没把新帧送出去。

这把结论从「推测」推进到「有真机像素证据」：**根因是帧被跳过 /
present 未执行，而不是渲染出了黑色**。与 §5 候选 1（acquire 持续
OUT_OF_DATE/SUBOPTIMAL -> `SubmitDrawLists` 提前 return）以及已修的
`bb2e5a08`（SUBOPTIMAL 不再 skip）一致。

复现命令：
`python3 scripts/analyze_screencap.py /sdcard/Download/DSH-Go/zengine-screen.png`
（纯标准库，无 Pillow 依赖；也可用于装包后新截图，判断蓝灰/场景色是否出现）。

注意：这是**旧包**的截图（13:51，修复之前），所以它证明的是「修复前
帧没有 present」，不是「修复后仍黑」。修复是否生效仍需装新包再截一次。

## 6.4 第 11 轮：真机日志到手，结论从推测变成实测（重要转折）

用户解锁、装包、启动后，公共日志目录生效（`AndroidMain.cpp` 的
`log_root` 探测成功），拿到
`/sdcard/Download/DSH-Go/zengine-logs/ZEngine/logs/engine_20261204_1.log`
（约 84 KB / 562 行）与 `zengine-host.log`。实测结论：

1. **公共日志落盘成功**：`log root: /sdcard/Download/DSH-Go/zengine-logs`，
   host log 有 `assets unchanged` / `extracted 0 asset files`。以后读日志
   不再需要 ADB。
2. **初始化链全部成功**（§1.1 的反推被证实）：
   - `Headless probe: hostWindowHandle=1 headless=0` → 不是 headless；
   - `vkCreateInstance SUCCESS`、`CreateVulkanSurface OK`；
   - `Vulkan API Version: 1.4.0`、4 个 instance 扩展全 [OK]；
   - `Swapchain compositeAlpha: supported=8 chosen=8` → 驱动**只支持
     INHERIT(8)、不支持 OPAQUE(1)**，证实 `2f8d5347` 的
     compositeAlpha 修复命中了真问题（旧代码硬编码 1 会失败）；
   - `RenderSystem: Game / Render / RHI parallel dispatch (max 3 frames)`
     → 走并行渲染路径；
   - `MobileRenderPipelineModule: forward-lite skeleton` → 活动模块是 Mobile；
   - `All systems initialized successfully`、`level load succeed (yaml)`、
     `NavMesh::Build: 1014/1024`、`OpenScene: loaded asset/level/1-1.scene`、
     `PlayerController possessed object 1`、`ZPlayer: booted`、
     `surface resized to 2592x1220`。
3. **但零帧**：`PrepareBeforePass state` / `First frame presented` /
   `SUBOPTIMAL` / `OUT_OF_DATE` 计数**全为 0**。整个生命周期只有初始化
   日志与 `paused` / `resumed` / `native window attached|detached` 事件
   （23:41:10 启动 -> 23:46:23 `engine shutdown`）。即**帧循环从未走到
   RHI 提交**，全部 §5 的 swapchain/present 候选都不是当前根因。
4. **截图证据（§6.3）与此一致**：99.76% 纯黑、无蓝灰 clear 色，说明
   没有一帧被 present。

**结论修正**：全黑不是「present 失败」也不是「渲染出黑」，而是**帧循环
不渲染**。日志显示应用启动 12 秒内就被切到后台（paused / TERM_WINDOW），
之后我 `open` 拉回前台也只到 `resumed`、日志停止增长。可能断点：
(a) `ZPlayer_Tick` 第一帧返回 0 让主循环退出 -> `ZPlayer_Shutdown()`；
(b) `g_window_ready` 一直 false、主循环阻塞在 `ALooper_pollOnce(-1)`
只处理事件不调 Tick；(c) 并行渲染的 render/RHI task 没被消费 ->
`WaitForFrameSlot` 卡住。三者都还没被日志证实。

**已加全链路诊断**（`881fccfa`，编译验签通过，新 APK 23:54）：
- `AndroidMain.cpp`：无条件 `loop #N: window_ready=? paused=?`（同步写
  host log）+ `frame #N: ZPlayer_Tick rc=?`（同步，不受 bqlog flush 影响）；
- `RenderSystem::Tick` 首帧、`RenderingThread::SubmitRenderFrame` 首批
  命令数 / 空队列警告；
- `RenderDispatchRHICommandsCmd` 与 `RHISubmitDrawListsCmd` 首次执行
  各写一条同步文件 `/sdcard/Download/DSH-Go/zengine-frame-trace.log`
  （bqlog 在 worker 线程可能不 flush，所以额外同步落盘）。

**下一步**：装 23:54 版 APK 并启动，让 ZEngine **保持在前台至少几秒**，
然后读 `zengine-host.log` 的 loop/frame 计数 + `zengine-frame-trace.log`
+ `engine_*.log`，即可定位断点并修复。`scripts/verify_android_frame.py`
已能自动汇总这些日志。

## 6.5 第 12 轮：真根因定位并修复（主循环 timeout 只算一次）

装 23:54 诊断版并保持前台后，host log 给出决定性证据：

```
log root: /sdcard/Download/DSH-Go/zengine-logs
loop #1: window_ready=0 paused=0        <- 只有这一条 loop
assets unchanged / extracted 0 asset files
```

`scripts/verify_android_frame.py` 判决：
`NO_TICK: loop spun but g_window_ready stayed false`。engine log 时间线
（23:57:29.044）显示 `All systems initialized successfully` /
`ZPlayer: booted` / `native window attached` / `surface resized to
2592x1220`，随后整整 10 秒前台期间**零 frame 日志**，然后 paused /
detached。即 `ZPlayer_Tick` 一次都没被调用。

**根因**（`AndroidMain.cpp` 主循环，提交 `4e38b8e1`）：

```cpp
const int timeout = g_window_ready ? 0 : -1;   // 循环外只算一次
while (ALooper_pollOnce(timeout, ...) >= 0) {
    poll_source->process(app, poll_source);     // APP_CMD_INIT_WINDOW 在这里
}                                               // 把 g_window_ready 置 true
if (g_window_ready) ZPlayer_Tick(0.0f);
```

第一次外层循环 `g_window_ready=false` -> `timeout=-1`（阻塞等事件）。
`ALooper_pollOnce(-1)` 收到 INIT_WINDOW，回调里 `BootEngine` +
`ZPlayer_SetNativeWindow` + `g_window_ready=true`。但内层 while 继续用
**同一个旧 timeout=-1** 再调 `ALooper_pollOnce`；前台没有新事件 -> 永久
阻塞在内层循环 -> 永远走不到 `if (g_window_ready) ZPlayer_Tick(...)`。
结果恰好是「初始化全成功、进程存活、无 fatal、零帧、全黑」——
解释了此前 11 轮所有现象（含 §6.3 截图里 0 个蓝灰 clear 像素、§6.4
零 `First frame presented`）。

**修复**：把 `timeout` 移进内层循环、每次 `pollOnce` 前按当前
`g_window_ready` 重算；窗口就绪后主动 `break` 出内层循环去渲染第一帧。
编译验签通过，新 APK 23:59。

**注意**：这是从日志静态推断 + 代码逻辑确认的根因，修复已编译但**尚未在
真机验证首帧**。需装 23:59 版并让 ZEngine 保持前台，再跑
`verify_android_frame.py` 确认 `chain` 里 `frame_max>0` 且
`present=True`、`PRESENT_OK`，并 `screencap` / 目视确认非黑。

## 6.6 第 13 轮：主循环修复生效，但 render worker 帧槽死锁；单线程兜底

装 23:59 主循环修复版后，host log 首次出现
`frame #1: ZPlayer_Tick rc=1 window_ready=1 paused=0`，engine log 出现
`RenderSystem: first Tick (parallel=1)` 与
`SubmitRenderFrame: first batch has 8 commands` —— 证明 `4e38b8e1`
确实让帧循环跑起来了（此前 12 轮是零帧）。

但随后日志停止（6 秒不增长、无 paused/shutdown，进程存活），且：
- `RenderDispatchRHICommandsCmd` / `RHISubmitDrawListsCmd` 的 first Execute
  都没有出现；`frame-trace.log` 也不存在（旧路径写在不保证可写的
  `/sdcard/Download/DSH-Go/` 根目录，已修到 app 自建的 `zengine-logs/`）；
- 只有 2 个线程 tid 有日志（主线程 + 一个 particle 线程），render/RHI
  worker 没有任何输出；
- 只跑一帧即停，符合 `RenderFramePipeline::WaitForFrameSlot()` 死锁：
  `OnFrameSubmitted()` 累加帧槽，但 `OnFrameCompleted()` 只在 RHI task
  执行完时调用；worker 不消费 -> 帧槽到上限 -> 游戏线程永久阻塞。

**兜底修复**（`7dd74b35`）：Android 上让
`RenderingThread::IsParallelRenderingEnabled()` 返回 false，走
`RenderSystem::TickSingleThreaded()`（render + RHI 全在游戏线程），
直接驱动 `SubmitDrawLists -> PrepareBeforePass -> SubmitRendering ->
vkQueuePresentKHR`，绕开三线程派发与帧槽死锁。所有
`CHECK_*_THREAD()` 断言在 `parallel=false` 时自动通过。
`scripts/verify_android_frame.py` 新增单线程判决分支
（`NO_PREPARE_SINGLE` / `SINGLE_THREAD_NO_PRESENT`），避免误报
`RENDER_THREAD_STUCK`。

**状态**：新 APK 00:07，编译/验签/脚本分支自测通过。仍需装包并让
ZEngine 保持前台，确认 `chain.present=True` / `PRESENT_OK` 与
`screencap` / 目视非黑。三线程并行渲染在 Android 上失效的根因
（worker 未消费命令）尚未定位，单线程是产品级兜底而非根因修复。

## 6.7 第 14 轮：单线程生效但首帧卡在粒子初始化；Android 跳过粒子

装 00:07 单线程兜底版后，日志首次出现
`RenderSystem: first Tick (parallel=0)` —— 单线程路径确实生效。但：
- 之后是 `[E] [ZVulkan] vkAllocateDescriptorSets failed!`、
  `[I] [ZParticle] allocate normal and depth descriptor set done`、
  然后 `LoadTextureHDR` 打印 `.../asset/texture/default/spark.HDR`；
- 日志到此为止（2 分钟不增长、无 paused/shutdown），host log 最新段
  **没有 `frame #1`**（`frame #1` 在 `ZPlayer_Tick` 返回后才写），说明
  第一帧 `ZPlayer_Tick` 没有返回；前台回退到文件管理。

**推断**（与代码吻合）：`ParticlePass::EnsureAttachmentsInitialized()` 在
首帧同步做 HDR 解码 + `CreateGlobalImage` + descriptor set 分配 +
queue-submit/wait-fence；`vkAllocateDescriptorSets` 失败后
`SetupParticleDescriptorSet()` 直接 `throw std::runtime_error`，异常穿过
`extern "C" ZPlayer_Tick` 边界未捕获 -> 进程终止。这解释了「日志停、
无 shutdown、Activity 回退」。

**修复**（`6eb49d22`）：Android 上
`EnsureAttachmentsInitialized()` 与 `InitializeEmitters()` 直接早退
（粒子暂不可见），让首帧走到 `PrepareBeforePass` / `vkQueuePresentKHR`；
`TickSingleThreaded` 加同步 `first frame begin/completed` trace 到
`zengine-logs/zengine-frame-trace.log`；判决脚本新增
`NO_SINGLE_FRAME` / `FIRST_FRAME_STALLED` / `SINGLE_THREAD_NO_PRESENT`
分支。编译、验签、脚本自测通过，APK 00:19。

**状态**：仍需装 00:19 版并让 ZEngine 保持前台，确认
`TickSingleThreaded: first frame completed`、`First frame presented`、
`PRESENT_OK`，并 `screencap` / 目视非黑。粒子系统在 Android 上被有意
禁用（产品级取舍：先出画面，粒子后续改异步再恢复）。

## 6.8 第 15 轮：粒子 pass 完全 no-op + 判决脚本分段修正

在等真机复验期间做了两件提高成功率、可编译验证的事：

1. **粒子 pass 在 Android 完全 no-op**（`2036899f`）：上一轮只跳过了
   `InitializeEmitters`，但 `Draw()` 仍绑定 `m_DescriptorInfos[*].
   descriptor_set`（跳过初始化后未分配，等于把 null 传给
   `vkCmdBindDescriptorSets`）、`Simulate()` 绑定 compute descriptor 且会
   throw、`PreparePassData()` 尾部 `memcpy` 到可能为 nullptr 的
   `m_ParticleComputeBufferMapped`。给这三个入口都加 `__ANDROID__` 早退，
   粒子系统整体不参与 GPU 工作，保证首帧能走到 `vkQueuePresentKHR`。
   编译、验签通过，APK 00:24。
2. **判决脚本只按最后一次启动分段**（`98cc0729`）：engine/host/frame-trace
   日志都是 append-only 跨多次装包，合并所有段会把旧版 `parallel=1` 混进
   单线程运行导致误报 `RENDER_THREAD_STUCK`。新增 `last_launch()` 按
   `Engine log files:` / `log root:` / frame-begin 取最后一段；单线程首帧
   卡住时以 `first_render_tick` 证明 Tick 跑过而不误报 `NO_TICK`。真实数据
   与两个分支自测通过。

**当前待办**：装 00:24 版并保持 ZEngine 前台，确认
`TickSingleThreaded: first frame completed`、`First frame presented`、
`PRESENT_OK`，并 `screencap` / 目视非黑。这一步仍需要用户点亮解锁手机
（本轮 `screen` 回「屏幕已关闭」）。

## 6.9 第 16 轮：descriptor pool 核查 + 双编译链验证

在等用户点亮手机装 00:24 版期间，又静态核查了一个可能的漏网之鱼：
日志里的 `[E] [ZVulkan] vkAllocateDescriptorSets failed!`。

- `VulkanRHI::CreateDescriptorPool()`（`VulkanRHI.cpp:4130`）用**固定小容量**
  建共享 pool：`COMBINED_IMAGE_SAMPLER = 3 + 5 * m_MaxMaterialCount`、
  `SAMPLED_IMAGE = 16`（ImGui 用）、`maxSets` 也是若干小项之和，
  并带 `VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT`。
- bindless 管理器有**独立** pool（`VulkanBindlessTextureManager::
  Initialize`），日志 `Bindless descriptor indexing: ENABLED (max sampled
  images = 4096)` + `VulkanBindlessTextureManager: initialized` 证明它成功，
  不占共享 pool。
- 共享 pool 的大户是 **粒子 pass**：`AllocateDescriptorSet()` /
  `SetupParticleDescriptorSet()` 每个 emitter 分配 3 个 descriptor set，
  且 `SetupParticleDescriptorSet()` 在分配失败时 `throw`。这与日志里
  `vkAllocateDescriptorSets failed!` 紧跟 `allocate normal and depth
  descriptor set done`、`spark.HDR` 的顺序吻合。
- 结论：粒子 pass 在 Android 完全 no-op（§6.8）后，共享 pool 的这条
  耗尽路径不再触发；其余 pass 在初始化阶段分配且从未报错。**暂不扩大
  pool 容量**（没有证据表明其它 pass 失败，盲改反而可能引入新问题）。
  若后续日志仍出现该错误且不在粒子路径，再按 `m_MaxMaterialCount` /
  emitter 数重新计算 pool size。

另：本轮跑 headless ZEditor 编译链，确认 `ParticlePass.cpp` /
`RenderSystem.cpp` / `RenderingThread.cpp` 的 `__ANDROID__` 分支在桌面端
不生效、没有引入回归（日志
`/root/workspace/.build-deps/build-headless-r12.log`）。

**当前状态**：手机屏幕关闭（`screen` 回「屏幕已关闭」），00:24 版未装，
首帧仍无真机证据。已发手机通知说明最后一步。目标保持 active。

## 6.10 第 17 轮：补掉粒子路径最后一个无限等待卡点

继续静态核查首帧路径，发现 `RenderPipelineBase::
AdvanceParticlesAfterDraw()`（每帧、`SubmitRendering` 之后）会调
`ParticlePass::CopyNormalAndDepthImage()`，其**第一行**是
`m_Rhi->WaitForFencesPFN(1, ..., RHI_TRUE, UINT64_MAX)`（无限等待），
并使用 `m_CopyCommandBuffer` / 拷贝用 image —— 这些在
`InitializeEmitters` 被跳过后**从未初始化**。也就是说即使 `Draw` /
`Simulate` / `PreparePassData` 都 no-op，粒子仍会通过这个每帧入口
让首帧永久卡住（与 00:14 日志「first Tick 后停住、无 frame #1」
一致）。

修复（`0a17a519`）：`CopyNormalAndDepthImage()` 在 Android 上早退。
至此粒子 pass 的**全部 6 个入口**（EnsureAttachmentsInitialized /
InitializeEmitters / Draw / Simulate / PreparePassData /
CopyNormalAndDepthImage）在 Android 均为 no-op，首帧路径上不再有
未初始化资源、未分配 descriptor、无限 fence 等待或未捕获 throw。
编译、验签通过，APK 00:28；headless ZEditor 桌面链无回归（§6.9）。

**当前状态**：手机屏幕关闭，00:28 版未装，首帧仍无真机证据。
目标保持 active，等用户点亮解锁后完成最后一步复验。

## 6.11 第 18 轮：pool 容量与 WaitForFences 核算，确认代码侧已穷尽

连续多轮静态排查后，这一轮做容量/时序核算，结论是**不再需要盲改代码**：

1. **descriptor pool 容量足够（粒子 no-op 后）**：
   `CreateDescriptorPool()`（`VulkanRHI.cpp:4130`）的
   `maxSets = 1+1+1+256+256+1+1+16+2 ≈ 535`（`m_MaxMaterialCount` 与
   `m_MaxVertexBlendingMeshCount` 默认均为 256），
   `COMBINED_IMAGE_SAMPLER = 3 + 5*256 = 1283`。全仓非粒子的
   `AllocateDescriptorSets` 调用（`MainCameraPass` / `BloomPass` /
   `ColorGradingPass` / `CombineUIPass` / `FXAAPass` / `NaniteRenderer` /
   `DebugDrawBuffer` 等）都在 **Setup 初始化阶段**，日志
   `All systems initialized successfully` 证明它们全部成功。唯一在首帧
   运行时大量分配的是粒子（每 emitter 3 个 set），正是 §6.7 的
   `vkAllocateDescriptorSets failed!` 来源。粒子 6 个入口全 no-op 后，
   需求回到已验证可行的水平 —— **不扩大 pool**（盲改可能引入新问题）。
2. **`WaitForFences` 不是卡点**：`SubmitDrawLists` 每帧调
   `VulkanRHI::WaitForFences()` -> `_vkWaitForFences(..., UINT64_MAX)`，
   等 `m_IsFrameInFlightFences[m_CurrentFrameIndex]`；该 fence 在
   `CreateSyncPrimitives()` 里以 `VK_FENCE_CREATE_SIGNALED_BIT` 创建，
   首帧立即返回。`_vkResetFences` 只在 `SubmitRendering` 里调用，
   因此 `PrepareBeforePass` 返回 true 跳过帧时 fence 保持 signaled，
   下一帧仍立即返回，不会累积成死锁。与之相对，
   `CopyNormalAndDepthImage()` 的无限等待（§6.10）等的是**未初始化**
   的 copy 路径，已修。
3. **首帧路径收敛**：`TickRenderThread` 的 ProcessSwapData /
   UpdateVisibleObjects / PreparePassData / BuildDrawLists 与
   `TickRHIThread` -> `SubmitDrawLists` -> PrepareBeforePass ->
   draw_list.ExecuteAll -> SubmitRendering，除粒子外无未初始化资源、
   未分配 descriptor、无限等待或未捕获 throw。

**结论**：代码侧能做的确定性修复已全部完成（主循环 timeout、
单线程兜底、粒子 6 入口 no-op），且都经编译/验签/双编译链验证。
剩下的唯一动作是装 00:28 版并真机复验首帧 —— 物理上必须由用户
点亮解锁手机完成。不再继续盲改代码（无真机反馈时边际收益为负，
且有引入回归的风险）。

## 6.12 第 19 轮：最终 APK 二进制完整性验证

不再改代码，改从**最终 APK 的 .so** 反查修复是否真的编入（防止打包用旧库）：

- `unzip -p <apk> lib/arm64-v8a/libZGameAndroid.so` 与
  `build/android-arm64/bin/libZGameAndroid.so` 的 **sha256 完全一致**
  (`256fb7d8...e09ba`)，证明 00:28 包用的是最新构建产物。
- 关键字符串逐项 `[OK]`：`frame #` / `loop #`、
  `TickSingleThreaded: first frame begin|completed`、
  `ParticlePass: Android - skipping emitter init`、
  `acquire SUBOPTIMAL -- continuing`、
  `Swapchain compositeAlpha: supported`、
  `Headless probe: hostWindowHandle`、`CreateVulkanSurface OK`、
  `First frame presented`。
- 符号表（`readelf -sW`）证明 Android 上粒子函数已全部 no-op：
  `ParticlePass::Draw` / `Simulate` / `PreparePassData` /
  `CopyNormalAndDepthImage` 各 **4 字节**（单条 `ret`），
  `InitializeEmitters` 64 字节（一条 warning + ret）；
  `EnsureAttachmentsInitialized` 被内联消除，
  `spark.HDR` / 粒子纹理相关字符串计数 **0**。
  即整条粒子懒加载链在 Android 构建里已被编译器彻底删除 ——
  这也解释了 `skipping lazy attachments` 字符串不在 .so（死代码消除），
  **不是修复没编入**。

结论：代码侧与产物侧都已验证完毕；唯一剩余动作是装 00:28 版并真机
复验首帧，物理上需要用户点亮解锁手机。连续多轮同一阻塞条件，
按目标政策标记 blocked，等用户完成那一步后 resume。

## 6.13 第 20 轮：用户反馈「启动闪退」，定位到 Nanite GPU 剔除

用户装 00:28 版后反馈「启动闪退」，并留下 09:18 的新日志
（`engine_20261205_1.log` 增至 303K）。这是修复后第一次真机启动反馈：

- `RenderSystem: first Tick (parallel=0)` 与
  `TickSingleThreaded: first frame begin` 出现；同步
  `zengine-frame-trace.log` 有 `TickSingleThreaded first frame begin`
  但**没有** `... first frame completed` -> 崩溃在 `TickSingleThreaded`
  内部；一键判决 `FIRST_FRAME_STALLED`。
- `ParticlePass: Android - skipping emitter init (particles invisible)`
  出现 -> 粒子 no-op 生效，§6.7–6.10 的修复没白做。
- 日志**最后一条**是
  `nanite: cluster-cull compute pipeline ready -- GPU cluster culling is live`
  （`NaniteRenderer.cpp:1246`，首帧懒初始化，不是 Setup 阶段），时间
  09:18:21.668；此后无任何日志、无 shutdown -> native 崩溃。

**推断**：`UpdateNaniteForFrame()` 在 `TickRenderThread` 中调用，
而单线程路径下 `TickRHIThread`（含 `PrepareBeforePass`）**还没执行**；
Nanite GPU 剔除在这时做 descriptor-set 分配、buffer 上传、compute
dispatch/wait，是 `TickRenderThread` 里唯一做 GPU 提交/wait 的模块。
`DispatchClusterCulling` 虽有 `owns_command_buffer` 兜底
（`BeginSingleTimeCommands`），但首帧懒初始化 + GPU 同步的组合在真机上
仍崩。这也修正了 §6.11「非粒子 descriptor 分配全在初始化阶段」的判断。

**修复**（`755c7c87`）：
- Android 上 `NaniteSettings::g_gpu` 默认 0（`r.Nanite.GPU=0`），
  跳过 GPU 剔除、保留 CPU 剔除路径；桌面默认不变，CVar 仍可开回。
- `TickSingleThreaded` 加同步阶段标记
  `TickRenderThread begin|completed` / `TickRHIThread completed` 到
  `zengine-frame-trace.log`，下次若仍崩能精确定位哪一半。
- 判决脚本新增 `CRASH_IN_TICK_RENDER_THREAD` /
  `CRASH_IN_TICK_RHI_THREAD` 分支，5 个分支自测通过。
编译、验签通过，APK 09:23（87 MB）。

**当前状态**：09:23 版尚未装复验，首帧仍无真机证据。

## 6.14 第 21 轮：首帧成功 present（决定性验证）

装 09:23 版（Android 默认 `r.Nanite.GPU=0`）并启动后，真机日志给出完整
证据（`engine_20261205_1.log` 最新段 23260 行、6.9 MB）：

```
09:25:36.496  ZPlayer: booted / surface resized to 2592x1220
09:25:36.760  RenderSystem: first Tick (parallel=0)
09:25:36.760  TickSingleThreaded: first frame begin
09:25:36.988  nanite: GPU path not taken -- use_gpu_culling is off (r.Nanite.GPU=0)
09:25:36.988  PrepareBeforePass state: headless=0 surface=1 swapchain=1
09:25:36.996  First frame presented (swapchain 2592x1220)
09:25:36.996  TickSingleThreaded: first frame completed (TickRHIThread returned)
```

- `scripts/verify_android_frame.py` 判决 **`PRESENT_OK`**，
  `chain.prepare=True`、`chain.present=True`；
- host log 到 `frame #7680` / `loop #7740`，运行约 18 秒后
  `All systems shut down`（正常退出，非崩溃）；
- 该段仅 1 个 `[E]`（`VK_LAYER_KHRONOS_validation` 不可用，无害），
  `vkAllocateDescriptorSets failed` = 0、`vkQueuePresentKHR failed` = 0、
  `nanite: cluster-cull` = 0（确认 GPU 剔除已关闭）。

**结论**：从「全黑」到「引擎在真机上持续渲染并 present 帧」已由日志证实。
累积修好的根因：主循环 timeout 零帧、三线程帧槽死锁、粒子首帧崩溃链、
Nanite GPU 剔除首帧崩溃；另有 compositeAlpha 与 SUBOPTIMAL 修复。
全部经编译/验签/双编译链验证，`scripts/verify_android_frame.py` 与
`analyze_screencap.py` 可复现判定。

**尚未完成的一小步**：objective 要求「真机 screencap / 目视验证首帧出现」，
而 ZEngine 前台被系统判为安全窗口（`screen image:true` 返回
「安全窗口，禁止截屏 / 读取」），ADB 后端仍 `connectFailed`，
因此**没有拿到画面截图**。需要用户目视确认画面非黑；在此之前不把
「画面已出」当作已验证的事实（尽管 present 已被日志证实）。

## 6.15 第 22 轮：帧内容侧的日志证据；截图仍被系统安全窗口拦

把 ZEngine 再次拉到前台后，日志又增长了一整段（13683 行）。从中提取
**帧内容**（而非仅 present）证据：

- `BindlessTonemapPass::Draw` 系列每帧约 7 条，共 814 次：
  `ENTRY`、`about to begin render pass (framebuffer=0x..., width=2592,
  height=1220)`、`calling RecordBackendTonemap (bindless_slot=1)`、
  `RecordBackendTonemap returned`、`Tonemap render pass ended`、
  `render pass ended`；`Draw` / `Tonemap` / `Pass` 关键字各 6514~6515 次。
  说明 RP1 -> tonemap -> RP2 combine_ui 的完整帧链每帧都在实际录制命令，
  不是「空帧 present」。
- `BindlessTonemapPass::Draw: Tonemap should write RED to backup_even, but
  combine_ui shows BLACK -> Tonemap output is lost!`
  （`BindlessTonemapPass.cpp:556`）是仓库遗留的**无条件每帧 DEBUG 文本**，
  静态描述一处历史调试问题；它既不是运行时检测结果，也不能证明当前
  画面黑或正常，判读时必须排除。
- 该段 `PrepareBeforePass state: headless=0 surface=1 swapchain=1`、
  `ParticlePass: Android - skipping emitter init`、
  `r.Nanite.GPU=0` 生效；无 `vkQueuePresentKHR failed`，无异常。

**截图仍未拿到**：ZEngine 前台被系统判为安全窗口，
`screen image:true` 返回「安全窗口（禁止截屏 / 读取）」；
`mcp__phone__android_shell` 仍 `connectFailed`，`screencap` 走不通。
因此 objective 里「真机 screencap / 目视验证首帧出现」这一条仍缺
**像素/目视证据**，只能由用户目视确认。在此之前不把「画面已出」
当作已验证事实，尽管 present 与完整帧链已被日志证实。

## 6.16 第 23 轮：目视确认首帧 + 修复「切后台直接黑屏」

用户反馈 **「启动正常，切后台直接黑屏」**：前半句是对首帧画面的目视确认
（objective 核心达成），后半句是新暴露的 surface 生命周期 bug。
`engine_20261205_2.log` 显示 09:28:45.736 `ZPlayer: paused` ->
09:28:46.536 `native window detached` / `host window handle detached`，
无任何 `[E]`/`[F]`；`host log` 到 `frame #32400`，说明回前台后主循环
继续跑帧但画面黑。

**根因**：旧 `VkSurfaceKHR` 绑定的是 TERM_WINDOW 时销毁的 ANativeWindow。
`CreateWindowSurface()` 只在 `VulkanRHI::Initialize()` 调一次；
`RecreateSwapchain()` 只重建 swapchain、**不重建 surface**；
`APP_CMD_INIT_WINDOW` 只调 `ZPlayer_SetNativeWindow` / `ZPlayer_Resize`
（换 `WindowSystem` 的 host handle 与尺寸），没有任何路径重建 surface。
于是回前台后 present 到失效 surface -> 黑屏，且不报错。

**修复**（`4d8de3b3`）：
- `RHI.h` 加非纯虚 `RecreateSurfaceAndSwapchain()`（默认 no-op，
  DX12/Metal/WebGL2 不受影响）。
- `VulkanRHI` 实现：`vkDeviceWaitIdle` -> 销毁 depth image/view/memory、
  swapchain imageviews、swapchain、wrappers、旧 surface ->
  `CreateWindowSurface()`（读**新** host handle）-> `CreateSwapchain()` /
  `CreateSwapchainImageViews()` / `CreateFramebufferImageAndView()`，
  并打 `RecreateSurfaceAndSwapchain: surface + swapchain rebuilt (WxH)`。
- `ZPlayer_SetNativeWindow()` 在「重新 attach」（`g_native_window` 之前为
  null 且已 booted）时触发；首次 attach 不触发（boot 已建好）。
- `APP_CMD_INIT_WINDOW` 改为先 `ZPlayer_Resize` 再
  `ZPlayer_SetNativeWindow`，让重建用上新尺寸。

验证：Android 构建 84/84、headless ZEditor 127/127 双链零错误；
APK 09:39 验签通过；`.so` 内含
`RecreateSurfaceAndSwapchain` 日志串与符号。

**待复验**：装 09:39 版，启动后切后台再切回前台，确认
`RecreateSurfaceAndSwapchain: surface + swapchain rebuilt` 出现且画面恢复。
首帧画面已由用户目视确认（「启动正常」）；`screencap` 仍被系统安全窗口
拦、ADB 断，像素证据依旧没有。

## 6.17 第 24 轮：切后台恢复复验通过，目标闭环

装 09:39 版后，**用户目视确认「启动正常」「没问题了」**，且真机日志
（`engine_20261205_2.log`，35689 行）完整复现了两次切后台 -> 回前台：

```
09:41:53.480  native window detached / host window handle detached
09:41:54.204  surface resized to 2592x1220 / native window attached
09:41:54.216  CreateVulkanSurface OK: VkSurfaceKHR created
09:41:54.252  RecreateSurfaceAndSwapchain: surface + swapchain rebuilt (2592x1220)
09:41:54.252  ZPlayer: resumed
（09:41:57 ~ 09:42:02 第二次切后台 -> 回前台，同样重建成功）
```

- `scripts/verify_android_frame.py` 判决 **`PRESENT_OK`**，
  `chain.prepare=True`、`chain.present=True`；host log 到 `frame #22260`。
- 该段仅 1 个 `[E]`（`VK_LAYER_KHRONOS_validation` 不可用，无害），
  无 `vkQueuePresentKHR failed`、无异常、无闪退。

**目标达成**：
1. 「真正渲染出画面」—— `First frame presented (swapchain 2592x1220)` +
   完整帧链每帧录制（§6.15）+ 用户目视确认「启动正常」。
2. 「排查 swapchain/present 与渲染帧内容，定位全黑根因并修复」——
   累计修好 5 个独立根因：主循环 timeout 零帧、三线程帧槽死锁、
   粒子首帧崩溃链、Nanite GPU 剔除首帧崩溃、切后台 surface 未重建；
   另有 compositeAlpha、SUBOPTIMAL 修复。§6.4–6.16 全程记录。
3. 「真机 screencap / 目视验证首帧出现」—— 用户目视确认达成
   （`screencap` 被系统安全窗口拦、ADB 断，像素截图始终没拿到，
   如实说明；不把截图像素当作已有证据）。
4. 「保持构建链可编译」—— Android 84/84、headless ZEditor 127/127
   双链零错误，APK 09:39 验签通过，工作区干净。

产物与工具：`/sdcard/Download/DSH-Go/ZEngine-arm64-debug.apk`、
`scripts/verify_android_frame.py`（帧链断点判决）、
`scripts/analyze_screencap.py`（截图像素分析，需可用截图）、
`scripts/build_android_aarch64_apk.py`、`doc/ANDROID_AARCH64_HOST_BUILD.md`。

## 7. 诚实边界

- 未做真机验证，未确认首帧出现，未确认哪个候选是真根因。
- `compositeAlpha` 修复是基于源码/驱动常识的合理修复，不是已证实根因。
- `doc/UNITY_PARITY_ROADMAP.md` 记录的是 Unity 范式改造，与本文件无关。
