# Android Player：触摸摇杆与角色跑动

## 1. 起点

- 动画 `AnimationComponent::Tick` 本来就在推进 `blend_ratio`，
  clip `W2_CrouchWalk_Aim_F_Loop_IP.animation_clip.json` 加载正常、58 骨骼，
  但角色原地循环不动。
- `EnhancedInputSystem` 已有虚拟摇杆实现（`m_TouchStickEnabled` /
  `m_TouchStickPointerId` / `ApplyTouchAxes` -> "Move" Axis2D），
  但默认 `false` 且全仓无调用者。
- `InputSystem::SyncGameCommands()` 会把 "Move" 翻译成
  `forward/backward/left/right` 喂给 `MotorComponent::TickPlayerMotor`。
- 只有这一个 clip，没有跑步动画资产；动画控制器（AnimatorController）未配置。

用户选择「触摸摇杆控制移动」，不新增动画资产。

## 2. 实现（`539925aa`）

### 触摸分区（`EnhancedInputSystem::OnTouch`）

按 `WindowSystem::GetWindowSize()[0] * 0.5` 分左右半区：
- **左半屏第一根手指** -> `m_TouchStickPointerId`，置 `m_TouchStickEnabled=true`。
  `ApplyTouchAxes` 用相对按下点的位移归一化写 "Move" Axis2D
  （半径默认屏幕短边的 1/4，屏幕 y 向下要翻符号）。
- **右半屏** -> `m_TouchLookPointerId` 并参与 primary 竞选，保留
  `FeedCursorFromPrimaryTouch` 的光标/UI 命中与 `m_CursorDeltaX/Y` 转视角。
- `Up/Cancel` 释放对应指针、清 "Move"，primary 交接时跳过摇杆手指。

### 动画随速度（`AnimationComponent::Tick`）

读同一 GameObject 的 `MotorComponent::getSpeedRatio()`，
clamp 到 [0,1] 后缩放 `delta_time / length` 的推进量：
静止定格、走路慢循环、冲刺快循环。无 MotorComponent 时保持 1.0。

## 3. 实机验证

- 左半屏 swipe 后截图：角色明显前进（前方棕墙变大、左侧白墙更近），
  第三人称相机跟随，动画姿态变化。
- 静止帧差 0.000（动画定格 + TAA 收敛），帧率约 40~49 FPS。
- 双编译链零错误、验签通过。

注意：`adb shell input swipe` 有时会被系统识别为手势把应用切到后台
（`ZPlayer: paused` / `native window detached`），真实手指触摸不受影响，
复测时需重新 `am force-stop` + `am start` 拉起。

## 4. 已知边界

- 只有一个蹲走循环 clip，没有真正的跑步动画；要肌肉级跑动需补资产并接
  `AnimatorController` 状态机（本类已支持 `SetFloat/CrossFade` 等）。
- 摇杆无可视化 UI，靠拇指自然活动半径判定。
- 双指 pinch 缩放与摇杆/视角共用触摸分区，未做手势互斥。
