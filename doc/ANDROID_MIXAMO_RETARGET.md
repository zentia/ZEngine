# 用真实动画资源替换程序化生成的 clip

## 1. 背景

用户指出程序化合成动画不是强项，要求上网下载真实资源（例如 UE 系
资源）。仓库原本只有一个动画 clip
`W2_CrouchWalk_Aim_F_Loop_IP.animation_clip.json`（3ds Max biped 命名、
58 通道、23 帧的蹲走瞄准循环），拿它第 0 帧当 idle 是 A-pose，不是
「双臂下垂」的站立姿势。

## 2. 资源选择

| 候选 | 问题 |
|---|---|
| `KhronosGroup/glTF-Sample-Assets` CesiumMan / Fox / BrainStem | 骨骼只有 18-24 根且命名各异，人体骨骼不完整 |
| **three.js `examples/models/gltf/Soldier.glb`** | **采用**：Idle / Walk / Run / TPose 四个动画，49 根 Mixamo 骨骼，命名规范 |

下载到 `/root/workspace/.build-deps/anim-src/Soldier.glb`。

## 3. Retargeting（`scripts/retarget_gltf_clip.py`）

ZEngine 的 `rotation_keys` 是相对自身 bind pose 的 **delta**：
`local_rotation(t) = delta(t) * bind_rotation`。glTF 动画通道则直接替换
节点局部 TRS。转换公式：

```
Z_i(t)  = G_j(t) * inverse(G_j_bind) * Z_i_bind
delta_i = rot(inverse(Z_parent(t)) * Z_i(t)) * inverse(bind_rot_Z_i)
```

`G_j` 是 Mixamo 关节 j 的全局矩阵，`Z_i` 是 ZEngine 骨骼 i 的全局矩阵。
bind 时 delta 自然为 identity，正好落在 ZEngine 的 delta 约定里；
整体轴系差异由 `inverse(G_j_bind) * Z_i_bind` 吸收，无需手猜 Y-up→Z-up。

- 名字映射表 `MIXAMO_TO_BIPED` 覆盖躯干/四肢/手指，映射 32 根主要骨骼；
  未映射的辅助骨骼（ForeTwist / UpArmTwist 等）保持 bind pose。
- 根位移丢弃：位移由 `MotorComponent` 驱动，clip 是原地循环。
- 输出顺序与 `node_map.convert` 一致，`node_channels` 仍 58 个。
- 每个动画重采样成 24 帧。

产物：`Z_Idle_Loop_IP` / `Z_Walk_Loop_IP` / `Z_Run_Loop_IP`
`.animation_clip.json`，controller 三态分别指向它们。

## 4. 实机验证

- idle 姿态明显比原 A-pose 更接近站立，手臂自然下垂略张。
- 双编译链零错误、APK 验签通过、工作区干净。

## 5. 已知边界

- 只映射 32/49 根骨骼，手指细节与 twist 骨骼不动。
- 名称映射按 Mixamo 与 3ds Max biped 的常见对应手工列出，未做逐骨骼
  朝向自动校准。
- 动画时长由 glTF sampler 的最大时间决定；controller 的 `clip_length`
  按 Idle≈1.9667s / Walk≈1s / Run≈0.8s 手工填写，未自动从资产读取。
