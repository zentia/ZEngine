# Android Player：T-pose 与蒙皮炸开排查

## 1. 现象

接了 `AnimatorController`（idle/walk/run）后，用户反馈「没有 idle run 动画」
且「现在一直是 T-pose」。日志逐层确认状态机本身正常：
`state=0/2 speed=0/1 clips=1 scratch(clips=1,maps=1,count=1,bones=58)`，
`blend_ratio` 在推进。

## 2. 逐层定位

| 层 | 数据 | 结论 |
|---|---|---|
| AnimatorInstance | `state=2 speed=1.000` | 状态机切换正常 |
| AnimationSystem | `scratch(clips=1,maps=1,count=1)` | clip 已解析 |
| SkinMeshRenderer | `nodes=58 transforms=59 first=(1,1,1,1)` | 矩阵是 bind pose |
| Skeleton::ApplyAnimation | `map_null=1 clip_null=0` | **map 为 null，跳过采样** |

根因一：`AnimatorController` 的 `anim_skel_map_path` 指向
`anim.skeleton_map.json`。`FileSystem::loadAssetJson` 用
`MemoryManager::CreateObject` 创建对象，不注册到 ObjectManager，
`PPtr<AnimSkelMap>` 拿不到有效 instanceID；而 `.zasset` 走
`ReadObject`/`Produce` 才有。日志：
`map path='...anim.skeleton_map.json' null=1`。
改为 `.zasset` 后 `map_null=0`、采样生效
（`poses=58 convert=58 frames=23 channels=58`，`convert` 与 json 版
逐项一致，sum=1653）。

## 3. 第二个 bug：蒙皮炸开

改 `.zasset` 后模型顶点炸开。日志：
`bone0 scale=(2,2,2)`、`skin first=(2,2,2,1)`。

`Skeleton::ApplyAnimation` 用
`m_AccumulatorScratch.assign(bone_count, BonePose::Identity())` 作累加器初值，
但 `AccumulateBlend()` 是**加法**，而 `BonePose::Identity()` 是中性姿势
（scale=1、rotation=identity quad）。加一次采样就是 1+1=2。
修复：改用加法零元（rotation=Quaternion::ZERO、scale=Vector3::ZERO）。
修复后 `bone0 scale=(1,1,1)`。

## 4. 第三个 bug：状态机路径的 mask 语义

对照实验：把 prefab 的 `controller_file_path` 临时移除回到 legacy 路径，
模型完全正常；说明差异在 controller 产出的 `BlendState`。

`delta0` 对比：
- legacy：`totalw=0.000`（骨骼 0 权重为 0，保持 bind pose）
- controller：`totalw=1.000`（所有骨骼都被动画）

原因：`AnimatorInstance::RebuildBlendState()` 只填
clip/map/length/weight/ratio，注释明确写 "No masks: a crossfade blends
every bone"；而 prefab 的 authored `BlendState` 有 `blend_mask_file_path`，
`BuildBlendStateWithClipData()` 靠它决定哪些骨骼保持 bind pose。

修复：状态机路径以 `m_AnimationRes.blend_state` 为基底，只覆盖状态机产出的
字段，保留 mask 等元数据（`4285a6ea`）。

## 5. 交付状态

- `scripts/make_run_controller.py` 的 `MAP` 同步改为 `.zasset`。
- 双编译链零错误、APK 验签通过、工作区干净。
- **最终画面待装包验证**（手机操作在最后一轮被停止）。

## 6. 排查经验

- `loadAssetJson` 与 `ReadObject` 对 `PPtr` 语义不同：需要 PPtr 解析的资产
  必须用 `.zasset`，或让 json 加载路径注册 instanceID。
- `BonePose::Identity()` 是「中性姿势」不是「加法零元」，两者不要混用。
