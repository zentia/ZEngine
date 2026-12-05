# Android Player：跑步动画与状态机

## 1. 起点

项目原有的 `AnimationComponent` 是静态 blend 播放，只有一个 clip
`W2_CrouchWalk_Aim_F_Loop_IP.animation_clip.json`（23 帧蹲走瞄准循环、
58 通道），没有跑步动画、`AnimatorController` 也没配置。
上一轮加了触摸摇杆与「动画速度跟随速度」后，角色能动但仍是蹲走循环。

## 2. 资产格式

- `AnimationClip` JSON：`node_map.convert`（通道名）、`clip_data.total_frame`、
  `node_channels[*].{position_keys, rotation_keys, scaling_keys}`，每通道逐帧。
- 通道是 **bind pose 上的 delta**：position 相加、rotation 左乘 bind、
  scale 相乘（`Skinning.cpp::ComposeDelta`）。
- `AssetManager::loadAsset<T>` 对 `.json` 直接走 `loadAssetJson`，所以
  clip 与 controller 都能用纯文本 JSON，无需生成 `.zasset`。
- `AnimatorController` ZPROPERTY 字段：`parameters / states / transitions /
  default_state`；state 带 `clip_file_path`、`anim_skel_map_path`、
  `clip_length`（秒）、`speed`；transition 带 `from_state/to_state`、
  `conditions[{parameter,mode,threshold}]`、`duration`。

## 3. 生成跑步 clip（`scripts/generate_run_clip.py`）

不手写欧拉轴（这副骨架的 bind 矩阵轴很绕），而是以**已验证的蹲走 clip**
为基准：
1. 求每通道的平均四元数作为中立姿态；
2. `slerp(mean, frame, amp)` 放大相对偏差，腿部 `1.9`、手臂 `1.7`、
   脊柱 `1.3`、其它 `1.15`，保证摆动轴正确；
3. 重采样到 20 帧（更快步频）、脊柱加 `-0.10` 前倾、根骨加上下起伏
   `0.055*|sin|`；
4. 处理空 `rotation_keys` / 长度不足通道。

产物：`Run_Cycle_Loop_IP.animation_clip.json`，大腿 z 摆幅从
`-0.24..0.46` 放大到 `-0.56..0.69`。

## 4. 状态机（`scripts/make_run_controller.py`）

`player_locomotion.animator_controller.json`：

| state | clip | clip_length | speed |
|---|---|---|---|
| 0 idle | 蹲走 | 0.76667 | 0（定格第 0 帧）|
| 1 walk | 蹲走 | 0.76667 | 1 |
| 2 run | 新跑步 clip | 0.6 | 1 |

`speed` 浮点参数，四条转移（0.02 与 0.65 阈值，带 0.12~0.2s crossfade）。
`player.prefab` 的 `AnimationComponent` 加 `controller_file_path`。

`AnimationComponent::Tick` 在有 controller 时把
`MotorComponent::getSpeedRatio()` clamp 后写入 `Animator.SetFloat("speed", ...)`，
与 legacy 路径共用同一速度来源。

## 5. 实机验证

- controller 加载无错误；静止 `ctrl diag state=0 speed=0.000`。
- 摇杆跑动 `state=2 speed=1.000`，截图为后摆腿、屈膝、手臂反摆、
  躯干前倾的跑步姿态，明显区别于 idle 站立。
- 静止帧差 0.000，帧率约 40~45 FPS，双编译链零错误、验签通过。

## 6. 已知边界

- 跑步 clip 是程序化合成的，非美术级动作捕捉；要更自然需导入真实 FBX
  跑步动画（`FbxAnimation` / `AnimationLoader` 链已存在）。
- idle 用蹲走 clip 的第 0 帧定格，不是专门待机姿态。
- 生成脚本输出写在构建用项目目录，不进 ZEngine git；改参数后重跑脚本
  再打包即可。
