# 蒙皮/动画按 Unity 范式改造（阶段一）

参考 `osg-game/unity-engine-source`（2022.3.5f1）：
`Runtime/Graphics/Mesh/SkinnedMeshRenderer.cpp:304` 的核心公式
`MultiplyMatrices4x4(&poseMatrices[i], &bindPoses[i], &fullMatrices[i])`，
即 `skinning_i = bone.localToWorld * mesh.bindposes[i]`；
`mesh.bindposes[]` 与 `BoneWeights4` 的下标直接对应，没有间接映射层。

## 阶段一完成的改动（`ddfa129d`）

| 项 | Unity | ZEngine 改造后 |
|---|---|---|
| mesh 数据 | `bindposes[]` + `BoneWeights4` | `MeshData::bindposes` + `SkeletonBinding`（下标=骨骼下标） |
| 骨骼矩阵 | `bone.localToWorld * bindposes[i]` | `OutputAnimationResult` 的 `object_matrix * inverse_bind`，`inverse_bind` 可由 mesh bindposes 覆盖 |
| palette | `bones[]` 下标直接寻址 | `m_Transforms` 去掉前导 identity，`element.index` 去掉 +1 |
| shader | 权重>0 即贡献 | 去掉 `in_indices.x > 0` 判断 |
| 索引填充 | 按顶点 | `RenderResource::UpdateVertexBuffer` 按 `vertex_buffer_index`（`0523edb7`） |

- `Skeleton::SetInverseBindMatrices(const std::vector<Matrix4x4>&)`：
  非空时覆盖 `ComputeInverseBindMatrices` 的推导值。
- `AnimationComponent::PostLoadResource` 从 `SkinMeshRenderer::getSubMeshes()[0].m_MeshAsset`
  加载 `MeshData`，把 bindposes 交给 Skeleton；资产没写 bindposes 时回落推导值。
- `scripts/import_gltf_character.py` 输出 16 键 `Matrix4x4_` bindposes，
  bind 索引不再 +1；兼容脚本给原资产补 bindposes 并把索引 -1。

## 动画侧仍是 ZEngine 现状

`AnimationClip` 仍是 delta 四元数通道 + `anim.skeleton_map.json` convert + mask，
`AnimatorController` 状态机自建。按 Unity 的
`EditorCurveBinding(path+property)` + `AnimationCurve` + `Avatar` 重做是阶段二。

## 当前状态与未解决项

- 双链零错误、APK 验签通过、工作区干净。
- 链路日志确认 `map null=0 conv=58 clips=1`，数值复现
  （`check_skinning.py`）证明 CPU 侧 skinning 自洽。
- **真机仍有形变**：理论推导与数值复现都自洽，剩余怀疑在 GPU joint
  palette 的上传细节；CesiumMan 新格式资产会触发
  `vkQueueSubmit failed` 黑屏，故项目资产暂回退到原始兼容版（不黑屏但形变）。
- 旧资产的兼容层（bindposes 补写 + 索引 -1）只存在于构建用项目目录，
  `engine/asset/` 原件未动。
