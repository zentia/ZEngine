# Android Player：第三人称相机

## 1. 起点

`CameraMode::third_person` 与 `CameraComponent::TickThirdPersonCamera` 早已存在，
`ThirdPersonCameraParameter` 也在 `player.prefab` 的 externals 里，但项目没启用：
`mode: 3`（`invalid`，运行时回退 `first_person`）、`main: false`。
输入路径 `EnhancedInputSystem::OnTouch` -> `InputSystem::CalculateCursorDeltaAngles`
-> `m_CursorDeltaYaw/Pitch` 在 Android 上已经可用。

## 2. 实现

### 启用

- `player.prefab`：`mode: 0`（third_person）、`main: true`。
- `player.object_camera_parameter.zasset`：`m_HorizontalOffset` 3 -> 6，
  `m_VerticalOffset` 2.5 -> 1.6（原距离太近，画面只有角色局部）。

### 参数（`ThirdPersonCameraParameter`，追加字段，旧资产缺字段走默认值）

| 字段 | 默认 | 作用 |
|---|---|---|
| `m_MinDistance` / `m_MaxDistance` | 1 / 12 | 缩放边界 |
| `m_MinPitch` / `m_MaxPitch` | -30 / 45 度 | 俯仰限制 |
| `m_FollowSmoothing` | 12 | 指数阻尼，0 = 直接吸附 |
| `m_CollisionRadius` | 0.25 | 遮挡扫掠球半径 |
| `m_ZoomSpeed` | 0.01 | 缩放灵敏度 |

`m_HorizontalOffset` 继续作轨道距离，`m_CursorPitch` 复用为旋转载体。

### `TickThirdPersonCamera` 重写

1. **yaw**：`q_yaw` 绕 `UNIT_Z` 作用到角色旋转（沿用旧语义）。
2. **pitch**：从 `m_CursorPitch` 用 `ToAngleAxis` 提取有符号角度，
   clamp 到 `[m_MinPitch, m_MaxPitch]` 后重建四元数 —— 旧实现无限累积会翻转过极点。
3. **缩放**：滚轮 `GetScrollDeltaY` + 双指 pinch（`GetTouchIdAt` 取前两根手指的
   距离变化），clamp 到距离边界。
4. **轨道位置**：`pivot = 角色位置 + UNIT_Z * m_VerticalOffset`，
   `boom = (角色旋转 * pitch) * (0, distance, 0)`。
5. **相机遮挡**：`Physics::SphereCast(pivot, radius, dir, boom_length, -1)`，
   命中则收缩到 `hit.distance - radius`（下限 `m_MinDistance`）。
6. **平滑跟随**：`alpha = 1 - exp(-smoothing * dt)` 对位置插值。
7. 归一化 forward，`MakeLookAtMatrix` 写入 `CameraSwapData.m_ViewMatrix`。

## 3. 真机验证

`adb shell screencap -p` 在安全窗口下仍可用，首次拿到真实画面证据：
- 角色位于画面中央，相机从后上方跟随，墙/天花板/地板层次清晰。
- `input swipe` 后 yaw/pitch 与相机位置同步变化（诊断日志确认）。
- 帧率约 46 FPS（TAA+bloom 全开，SphereCast 有少量开销）。
- 截图：`/sdcard/Download/DSH-Go/tp-final.png` 等。

## 4. 已知边界

- 双指 pinch 时 primary touch 仍会同时转视角（触摸系统只有一根 primary）；
  如需严格区分，后续可在 `EnhancedInputSystem` 里加手势判定。
- `m_Up = orbit * UNIT_Z`，角色大幅倾斜时 up 会跟着倾，属当前约定。
- 遮挡用全层 `-1`，若角色自身有碰撞体需靠 `SphereCast` 起点在 pivot 上方规避。
