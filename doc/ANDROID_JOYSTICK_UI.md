# Android Player：触摸摇杆可视化

## 1. 需求

摇杆功能已实现但无 UI，用户反馈「找不到前进后退」。需要在左半屏画出
底盘、拇指点与方向指示。

## 2. 实现（`a2050007`）

### 输入侧
`EnhancedInputSystem::GetTouchStickState()` 返回摇杆激活状态、
圆心（按下点）、clamp 后的拇指位置、满舵半径；另有 `GetTouchStickRadius()`。

### 绘制侧
`UISystem::PreRender()` 在 `RenderSlateRoot()` 之后调
`DrawTouchStickOverlay()`，用 `UIRenderer::DrawConvexPoly` 画：
- 32 边形半透明底盘（静止 alpha 0.10 / 按下 0.24）
- 16 边形蓝色拇指点（半径 0.32r，按下 alpha 0.55）
- 四个三角形方向箭头（上下=前进/后退、左右=平移），位于 0.78r 处

未激活时在 `display * (0.22, 0.62)` 画淡提示；激活时圆心与拇指都取实际
触摸状态，所以底盘跟着手指落点走。

### 坐标系
`BatchedUIRenderer::getDisplaySize()` 是 framebuffer 尺寸（2592x1220），
`UIPass::UploadBatch` 把 UI 像素映射到 NDC。但 Android 的
`preTransform=ROTATE_90` 在 present 时旋转整个 framebuffer，UI 也会跟着转，
导致摇杆跑到右下或左上。修复：`UploadBatch` 按
`RHI::GetSwapchainPreTransform()` 对 NDC 施加对应逆旋转
（ROTATE_90 -> `(x,y)=(-y,x)`），与 3D 投影的预旋转一致，
让触摸坐标落到真实手指位置。

## 3. 实机验证

- 静止：左半屏淡底盘 + 蓝点 + 四个白色三角箭头。
- `input motionevent DOWN/MOVE` 按下并上推：底盘高亮、蓝点上移约 85px
  （相对半径 305 的 0.29 满舵），角色同时前进、走廊透视变化。
- 帧率约 40~49 FPS，双编译链零错误、验签通过。

注意 `input swipe` 常被系统识别为手势切到后台；`input motionevent` 更稳，
复测摇杆建议用它。

## 4. 已知边界

- 底盘用实心多边形而非圆环（batch 无挖洞能力），靠低 alpha 区分。
- 箭头是纯方向提示，没有文字标签。
- 右半屏视角区没有对应提示。
