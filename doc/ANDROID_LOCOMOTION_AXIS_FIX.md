# Android Player：摇杆「只会左右」排查

## 1. 现象

摇杆 UI 与跑步动画都就位后，用户反馈移动「只会左右」，前进/后退不跟视角。

## 2. 排查链（逐层排除）

| 层 | 数据 | 结论 |
|---|---|---|
| 摇杆轴 | 上推 `dx=0, dy=-200 -> nx=0, ny=0.655` | 轴映射正确，"Move" 的 y 对应 forward |
| 触摸坐标 | `DOWN 680 600` 收到 `x=560, y=600, win=2592x1220` | 只有黑边 120px 偏移，无轴交换 |
| `SyncGameCommands` | `move.y>0 -> forward` 等 | 位翻译正确 |
| `MotorComponent::CalculatedDesiredMoveDirection` | `forward_dir = rotation * (-Y)`, `left_dir = rotation * X` | 用 `Transform::GetLocalRotation()` |
| `Character::Tick` | **只在 `getIsMoving()` 时**把 `m_Rotation` 刷到 Transform | 根因 |

第三人称相机 `TickThirdPersonCamera` 直接调
`current_character->SetRotation(q_yaw * getRotation())`（只写
`Character::m_Rotation`）。角色静止转身时 `getIsMoving()` 为 false，
Transform 保留旧旋转；下一次移动时 Motor 用旧旋转算 forward/left，
方向与相机不符 —— 表现为「只会左右」。

诊断验证：转视角 400px 后上推，`dir` 仍为 `(1.00,0.00,0.00)`；
修复后变为 `(0.97,0.23,0.00)`，跟着相机 yaw 转了。

## 3. 修复（`f183410b`）

`Character::Tick` 每帧 `transform_component->SetLocalRotation(m_Rotation)`，
删掉 `m_RotationBuffer` / `m_RotationDirty` 双缓冲与 `getIsMoving()` 门控。
顺带清理三处临时诊断日志（stick/touch/motor diag）。

## 4. 实机复测与交付状态

- 上推（不转视角）：棕墙变大、走廊变窄、角色变小 —— 前进正确。
- 右半屏中部小幅转视角：画面明显偏转（棕墙偏左、黄墙变多）。
- 转视角后上推：走廊沿**新朝向**推进，角色朝新方向前进，不再横移。
- 诊断亦确认右推 `cmd=8 dir=(0,-1,0)`、位置 y 变化，仍为横移。
- 双编译链零错误、APK 验签通过、工作区干净。

注意：`input motionevent` 在右半屏靠边缘或大幅滑动会被系统识别为手势
切到后台；用中部小幅（如 `1700 600 -> 1850 600`）更稳。
