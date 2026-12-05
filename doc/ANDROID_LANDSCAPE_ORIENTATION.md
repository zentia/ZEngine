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

## 4. 交付状态

- 双编译链零错误、APK 已打包；本轮手机操作被停止，装包与画面复测
  尚未执行。下一轮装包后需：
  1. 读 `swapchain preTransform=` 确认实际值；
  2. 截图看角色是否竖直；
  3. 若方向反了（转成另一侧 90°），交换 ROTATE_90 / ROTATE_270 的矩阵；
  4. 复测帧率与静止帧差（TAA 冻结 jitter 修复不应被影响）；
  5. 移除诊断日志后正式提交。
