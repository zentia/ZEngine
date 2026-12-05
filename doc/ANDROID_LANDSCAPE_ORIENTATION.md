# Android Player：横屏画面被旋转 90 度

## 1. 现象与判据

用户反馈「游戏是横屏，但是相机是竖屏」。`adb shell screencap -p` 拿到的
2712x1220 横屏画面里角色横躺、地板与天花板侧挂；用 ffmpeg
`-vf transpose=2`（逆时针 90°）转回来后角色站姿、走廊透视、地板/天花板
完全正常 —— 渲染内容整体被顺时针转了 90°。

相关事实：
- `wm size` 物理面板 1220x2712（原生竖屏），Activity `sensorLandscape`。
- `ZPlayer: surface resized to 2592x1220`、`SetupFramebuffer` 也是 2592x1220。
- `game_vp=2592x1220`，投影 `viewport_aspect=2.1245`（横屏，正确）。
- `camera->getAspect()` 曾是配置里的 1.6666，已修为跟随 viewport
  （`b0c4975a`），但画面没变 —— 排除 aspect。

## 2. 根因

`VulkanRHI::CreateSwapchain` 用
`createInfo.preTransform = capabilities.currentTransform`，而 Vulkan 规范里
这个变换是 **present 时由 presentation engine 应用**，应用必须自行把
clip-space 输出预旋转，否则内容会按面板自然方向被系统转 90°。全仓除赋值外
没有任何地方读取或使用 `preTransform`。

## 3. 修复（`0f976096`）

1. `RHI::GetSwapchainPreTransform()` 默认返回 IDENTITY(1)，
   `VulkanRHI` 覆盖并返回缓存的 `m_SwapchainPreTransform`（建链时赋值）。
2. `RenderResourcePerFrame::UpdatePerFrameBuffer` 构造 `proj_view_matrix` 后，
   按旋转位左乘 clip-space 逆旋转矩阵：
   - `ROTATE_90`(0x2) -> `(x,y) = (-y, x)` 形式
   - `ROTATE_180`(0x4) -> `(-x,-y)`
   - `ROTATE_270`(0x8) -> `(y,-x)`
   - `HORIZONTAL_MIRROR` 位(0x10) 先掩码掉再判旋转位。
3. 保留诊断日志：`swapchain preTransform=...`、`aspect diag`、`tp up=`，
   用于确认实际旋转位与第三人称 up 轴。

## 4. 实机复测与交付状态

- `swapchain preTransform=2`（ROTATE_90）、`currentExtent=2592x1220`，
  `tp up=(0,0,1) fwd=(1,0,0)` up 轴正确 —— 确认是 present-time 旋转问题。
- 装包后截图：角色竖直、走廊透视正常、地板在下天花板在上，
  `ROTATE_90 -> (-y,x)` 方向正确，无需交换矩阵。
- 顺带发现并修掉一个回归（`734161b3`）：`UpdatePerFrameBuffer` 每帧对
  game/scene 两台相机各调一次，静止冻结 jitter 的静态单例被交替污染，
  导致 view matrix 永远「在变」、jitter 每帧推进、TAA 不收敛。
  改为按 `camera.get()` 分槽 + 1e-5 阈值。
- 最终验证：静止帧差 0.000，拖动时 jitter 生效、约 9 秒后收敛回 0.000，
  帧率约 46~49 FPS，双编译链零错误、验签通过，诊断日志已清理。
