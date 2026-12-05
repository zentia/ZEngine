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

## 4. 中间结论（已被 §5 推翻，保留作排查记录）

当时用截图推断，误判为「已修好」：
- 上推：棕墙变大、走廊变窄 —— 认为前进正确。
- 转视角后上推：走廊沿新朝向推进 —— 认为方向跟随正确。

这些截图判断不可靠（用户指出后改用日志）。`input motionevent` 在右半屏
靠边缘或大幅滑动还会被系统识别为手势切到后台；中部小幅更稳，但注入
坐标系本身与真实手指差一个轴（见 §5），不能用来做方向验证。

## 5. 真正的根因（`134be141`）

用户反馈仍未修好，改用六层 `AXIS|` 日志逐层追踪，并请用户亲自操作抓真实输入。
日志证明注入链路与角色/相机同步全都正确，但**真实手指**的单次上推：
- `move=(0.098,0.995)` -> `bits=5`（forward+left）
- 净位移与 `camfwd` 夹角 **44.1°**，角色斜着走，观感就是「只会左右」

根因：`InputSystem::SyncGameCommands` 用**零阈值**判断 `Move` 的 Axis2D：
`if (move.x < 0) left; if (move.x > 0) right;` —— 摇杆是模拟量，
手指自然抖动的微小 x 分量也会被当成一个方向位，`GameCommand` 是 8 向位域，
于是几乎每次推都是对角线命令。

修复：加 `kMoveDeadzone = 0.25`，小轴忽略；真正的斜推（两轴都 >0.25）
仍能正常触发。用已有真实数据静态验证：135 帧单上推里 133 帧从
`forward+left` 变为纯 `forward`，夹角应回到接近 0。

附带发现：`adb input motionevent` 注入的坐标系与真实手指差一个轴
（注入上推产生 `move=(0.984,0.177)`），所以之前用注入操作做的所有
方向验证都不可靠 —— 这也是最初误判「已修好」的原因。

用户确认死区后「前后对了，左右反了」。`GameCommand` 的 left/right 位与
摇杆 x 轴的语义相反，故 `bd2be412` 交换映射：
`move.x < -0.25 -> right`、`move.x > 0.25 -> left`。

## 6. 最终状态

- `InputSystem::SyncGameCommands`：y 轴 forward/backward、x 轴 right/left，
  统一 0.25 死区。
- `Character::Tick` 每帧同步旋转到 Transform（前进方向跟随相机 yaw）。
- 全部 `AXIS|` 诊断日志已清理。
- 双编译链零错误、APK 验签通过、工作区干净。
