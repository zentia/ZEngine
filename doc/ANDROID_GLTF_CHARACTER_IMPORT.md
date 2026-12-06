# 整套 glTF 角色资产导入

## 1. 方向

用户指出 retarget 别人动画到现有模型是错的方向：应该用**完整一套资产**
（模型 + 骨骼 + 动画天然配套）。选定 three.js 的 `Soldier.glb`：
一个 GLB 内含 7325 顶点 mesh、49 根 Mixamo 骨骼、Idle/Walk/Run/TPose
四个动画、内嵌 JPEG 纹理。下载到
`/root/workspace/.build-deps/anim-src/Soldier.glb`。

## 2. 导入器（`scripts/import_gltf_character.py`）

一次生成全部资产：

| 产物 | 来源 |
|---|---|
| `mesh_bind.json` | POSITION/NORMAL/TEXCOORD_0/JOINTS_0/WEIGHTS_0 + indices |
| `skeleton.json` | skin joints + `inverseBindMatrices` 反推 binding_pose |
| `skeleton_map.json` | `convert = [0..48]` |
| `Z_*.animation_clip.json` | 四个动画重采样成 24 帧 delta clip |
| `diffuse.jpg` | baseColorTexture 内嵌图 |

### 关键约定（都是踩坑后确认的）

1. **binding_pose 从 `inverseBindMatrices` 反推**，不能用节点层级全局矩阵。
   两者差一个 skin-root 常量变换；ZEngine 的
   `ComputeInverseBindMatrices` 由 binding_pose 重算，必须自洽。
2. **动画 delta 从节点层级全局矩阵 `G(t)` 推导**，不乘 skin-root 变换。
   glTF skinning = `G(t) * IBM`，ZEngine =
   `object_matrix * inverse_bind`，而 `inverse_bind = inverse(Z_bind) = IBM`，
   所以 derived global 必须等于 `G(t)`。
3. **bind 索引 = joint 索引 + 1**。`SkinMeshRenderer` 的
   `m_Transforms[0]` 是前导 identity（原资产 bind 索引范围 3..58 对应
   58 根骨骼）。
4. **`SkeletonBinding` 八个字段必须全写**（无默认成员初值），否则
   `loadAssetJson` 留下未初始化的索引/权重，顶点爆炸。
5. **只缩放顶点，不缩放骨骼 bind 空间**。资产是厘米级，用
   `SCALE=0.01` 把顶点缩到米；skinning 矩阵两者同空间相消，
   作用于缩小顶点得到缩小结果。
6. **根位移丢弃**：位移由 `MotorComponent` 驱动，clip 是原地循环。

## 3. 引擎侧修复

`FileSystem::loadAssetJson` 用 `MemoryManager::CreateObject` 创建对象，
不注册 instanceID；`PPtr<AnimSkelMap>` 因此解析为 null，采样被跳过。
把 `AnimationLoader::LoadAnimSkelMap` / `AnimationSystem` 缓存 /
`BlendStateWithClipData::blend_anim_skel_map` 统一改为**裸指针**，
json 资产直接可用（`ba674f77`）。

## 4. 资产接线

`player.prefab` 的 `skeleton_file_path`、`robot.mesh_bind.json`、
`anim.skeleton_map.json` 全部替换为导入产物；controller 三态指向
`Z_Idle` / `Z_Walk` / `Z_Run`，`clip_length` 取 1.967 / 1.033 / 0.7 秒。

## 5. 状态

- 双编译链零错误、APK 验签通过、工作区干净。
- 最终画面待装包验证（最后一轮手机操作被停止）。
