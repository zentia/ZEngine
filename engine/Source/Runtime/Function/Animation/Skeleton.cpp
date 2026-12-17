#include "Runtime/Function/Animation/Skeleton.h"

#include "Runtime/Core/Base/Macro.h"
#include "Runtime/Core/Math/Math.h"
#include "Runtime/Core/Math/Matrix3.h"
#include "Runtime/Core/Math/TransformTRS.h"
#include "Runtime/Function/Animation/Skinning.h"

#include <algorithm>
#include <cstring>

namespace
{
    // Unity's Matrix4x4f::QuaternionToMatrix + SetTRS, copied verbatim from the
    // Unity runtime. Unity stores m_Data column-major; ZEngine's Matrix4x4 stores
    // m_Mat[row][col] row-major, so Unity's m_Data[4 * col + row] lands in
    // m_Mat[row][col]. Scale multiplies the corresponding column, translation
    // goes into the last column -- exactly Unity's SetTRS contract.
    Matrix4x4 MakeUnityBoneMatrix(const Vector3& position, const Vector3& scale, const Quaternion& q)
    {
        Matrix4x4 m;

        // Unity: "Calculate coefficients"
        const float x2 = q.x + q.x, y2 = q.y + q.y, z2 = q.z + q.z;
        const float xx2 = q.x * x2, xy2 = q.x * y2, xz2 = q.x * z2;
        const float yy2 = q.y * y2, yz2 = q.y * z2, zz2 = q.z * z2;
        const float wx2 = q.w * x2, wy2 = q.w * y2, wz2 = q.w * z2;

        m.m_Mat[0][0] = (1.0f - (yy2 + zz2)) * scale.x;
        m.m_Mat[0][1] = (xy2 - wz2) * scale.y;
        m.m_Mat[0][2] = (xz2 + wy2) * scale.z;
        m.m_Mat[0][3] = position.x;

        m.m_Mat[1][0] = (xy2 + wz2) * scale.x;
        m.m_Mat[1][1] = (1.0f - (xx2 + zz2)) * scale.y;
        m.m_Mat[1][2] = (yz2 - wx2) * scale.z;
        m.m_Mat[1][3] = position.y;

        m.m_Mat[2][0] = (xz2 - wy2) * scale.x;
        m.m_Mat[2][1] = (yz2 + wx2) * scale.y;
        m.m_Mat[2][2] = (1.0f - (xx2 + yy2)) * scale.z;
        m.m_Mat[2][3] = position.z;

        m.m_Mat[3][0] = 0.0f;
        m.m_Mat[3][1] = 0.0f;
        m.m_Mat[3][2] = 0.0f;
        m.m_Mat[3][3] = 1.0f;
        return m;
    }

    // Temporary one-shot diagnostics: dump CPU-side skinning matrices so they can
    // be compared with the RenderDoc joint palette (blob 000136 @ 35840).
    void LogSkinDiagMatrix(const char* tag, int i, const Matrix4x4& m)
    {
        const auto& v = m.m_Mat;
        LOG_INFO(ZAnimation,
                 "SKINDIAG|{} i={} {} {} {} {} {} {} {} {} {} {} {} {} {} {} {} {}",
                 tag,
                 i,
                 v[0][0], v[0][1], v[0][2], v[0][3],
                 v[1][0], v[1][1], v[1][2], v[1][3],
                 v[2][0], v[2][1], v[2][2], v[2][3],
                 v[3][0], v[3][1], v[3][2], v[3][3]);
    }

    // Raw-bit diagnostics: bypass float formatting entirely. `HEX` is the 16
    // IEEE-754 bit patterns in ZEngine's row-major order (Unity m_Data is
    // column-major: m_Data[4*col+row] == m_Mat[row][col]). `NEG` is bit 31,
    // i.e. 1 for a negative float. Compare HEX with RenderDoc blob 000136.
    void LogSkinDiagHex(const char* tag, int i, const Matrix4x4& m)
    {
        uint32_t bits[16];
        std::memcpy(bits, m.m_Mat, sizeof(bits));
        LOG_INFO(ZAnimation,
                 "SKINDIAG|HEX {} i={} {:#x} {:#x} {:#x} {:#x} {:#x} {:#x} {:#x} {:#x} "
                 "{:#x} {:#x} {:#x} {:#x} {:#x} {:#x} {:#x} {:#x}",
                 tag, i,
                 bits[0], bits[1], bits[2], bits[3],
                 bits[4], bits[5], bits[6], bits[7],
                 bits[8], bits[9], bits[10], bits[11],
                 bits[12], bits[13], bits[14], bits[15]);
        LOG_INFO(ZAnimation,
                 "SKINDIAG|NEG {} i={} {} {} {} {} {} {} {} {} {} {} {} {} {} {} {} {}",
                 tag, i,
                 bits[0] >> 31, bits[1] >> 31, bits[2] >> 31, bits[3] >> 31,
                 bits[4] >> 31, bits[5] >> 31, bits[6] >> 31, bits[7] >> 31,
                 bits[8] >> 31, bits[9] >> 31, bits[10] >> 31, bits[11] >> 31,
                 bits[12] >> 31, bits[13] >> 31, bits[14] >> 31, bits[15] >> 31);
    }

    void LogSkinDiagBone(int i, const Bone& bone)
    {
        const Quaternion& derived = bone._getDerivedOrientation();
        const Quaternion& local = bone.GetOrientation();
        const Vector3& scale = bone._getDerivedScale();
        const Vector3& position = bone._getDerivedPosition();
        LOG_INFO(ZAnimation,
                 "SKINDIAG|Q i={} dw={} dx={} dy={} dz={} dlen={} lw={} lx={} ly={} lz={} llen={}",
                 i, derived.w, derived.x, derived.y, derived.z, derived.length(),
                 local.w, local.x, local.y, local.z, local.length());
        LOG_INFO(ZAnimation,
                 "SKINDIAG|S i={} sx={} sy={} sz={} px={} py={} pz={}",
                 i, scale.x, scale.y, scale.z, position.x, position.y, position.z);

        Matrix3x3 rot3x3;
        derived.ToRotationMatrix(rot3x3);
        LOG_INFO(ZAnimation,
                 "SKINDIAG|R i={} {} {} {} {} {} {} {} {} {}",
                 i,
                 rot3x3[0][0], rot3x3[0][1], rot3x3[0][2],
                 rot3x3[1][0], rot3x3[1][1], rot3x3[1][2],
                 rot3x3[2][0], rot3x3[2][1], rot3x3[2][2]);
    }
}  // namespace

Skeleton::~Skeleton()
{
    delete[] m_Bones;
}

void Skeleton::ResetSkeleton()
{
    for (size_t i = 0; i < m_BoneCount; i++)
        m_Bones[i].ResetToInitialPose();
}

void Skeleton::MakeBindPose(const RawBone& in_bone, Vector3& out_position, Quaternion& out_rotation, Vector3& out_scale)
{
    out_position = in_bone.binding_pose.m_Position.ToVector3();
    out_rotation = in_bone.binding_pose.m_Rotation;
    out_scale = in_bone.binding_pose.m_Scale;
}

void Skeleton::BuildSkeleton(SkeletonData& skeleton_definition)
{
    if (m_Bones != nullptr)
    {
        delete[] m_Bones;
        m_Bones = nullptr;
    }
    m_BoneCount = 0;
    m_InverseBindMatrices.clear();

    // Copy before sorting: the definition is shared cached data.
    m_BoneDefinitions = skeleton_definition.bones_map;

    // The old code bailed out silently here unless the asset was already flat
    // AND topologically ordered, which is how "the character never animates"
    // went undiagnosed for months. Sorting is cheap and always safe.
    std::vector<size_t> order;
    if (!AnimationSkinning::EnsureTopologicalOrder(m_BoneDefinitions, &order))
    {
        LOG_ERROR(ZAnimation,
                  "Skeleton '{}' has a cyclic bone hierarchy ({} bones); animation disabled for this skeleton",
                  skeleton_definition.bones_map.size() > 0 ? std::string(skeleton_definition.bones_map[0].name.c_str())
                                                           : std::string("<empty>"),
                  skeleton_definition.bones_map.size());
        m_BoneDefinitions.clear();
        return;
    }

    m_IsFlat = true;  // EnsureTopologicalOrder renumbers flat: slot == index.
    m_BoneCount = static_cast<int>(m_BoneDefinitions.size());

    // Unity's SkinnedMeshRenderer keeps m_OptimizedBones.skeletonIndices so the
    // global skeleton pose (topological order) can be paired with mesh bindposes
    // (authored/JOINTS_0 order). order[new_slot] == original slot.
    // Unity SkinnedMeshRendererManager.cpp::TryPrepareSingleRenderer:560-685.
    // boneHierarchyIndices[i] is the hierarchy (topological) index of the
    // Transform bound to bindpose i; here that is m_SkeletonIndices.
    const int kTempTransformIdentityIndex = 0;
    const int kTempTransformPrefixCount = 1;
    m_SkeletonIndices.assign(static_cast<size_t>(m_BoneCount), -1);
    for (size_t new_slot = 0; new_slot < order.size(); ++new_slot)
    {
        const size_t original_slot = order[new_slot];
        if (original_slot < m_SkeletonIndices.size())
        {
            m_SkeletonIndices[original_slot] = static_cast<int32_t>(new_slot);
        }
    }

    AnimationSkinning::ComputeInverseBindMatrices(m_BoneDefinitions, m_InverseBindMatrices);

    const int hierarchy_index_count = m_BoneCount;
    std::vector<uint8_t> hierarchy_index_mapped(static_cast<size_t>(hierarchy_index_count), 0);
    std::vector<int32_t> map_hierarchy_to_temp(static_cast<size_t>(hierarchy_index_count), -1);
    std::vector<int32_t> map_temp_to_hierarchy(
        static_cast<size_t>(kTempTransformPrefixCount + hierarchy_index_count), -1);
    std::vector<int32_t> new_hierarchy_indices(static_cast<size_t>(hierarchy_index_count), -1);

    int temp_transform_count = kTempTransformPrefixCount;
    for (int i = 0; i < m_BoneCount; ++i)
    {
        int32_t hierarchy_index = m_SkeletonIndices[static_cast<size_t>(i)];
        int new_hierarchy_index_count = 0;
        while (hierarchy_index != -1 && !hierarchy_index_mapped[static_cast<size_t>(hierarchy_index)])
        {
            new_hierarchy_indices[static_cast<size_t>(new_hierarchy_index_count)] = hierarchy_index;
            ++new_hierarchy_index_count;
            hierarchy_index_mapped[static_cast<size_t>(hierarchy_index)] = 1;
            hierarchy_index = m_BoneDefinitions[static_cast<size_t>(hierarchy_index)].parent_index;
        }
        for (int j = new_hierarchy_index_count - 1; j >= 0; --j)
        {
            const int32_t index = new_hierarchy_indices[static_cast<size_t>(j)];
            map_temp_to_hierarchy[static_cast<size_t>(temp_transform_count)] = index;
            map_hierarchy_to_temp[static_cast<size_t>(index)] = temp_transform_count;
            ++temp_transform_count;
        }
    }

    m_TempTransformCount = temp_transform_count;
    m_TempParentIndices.assign(static_cast<size_t>(temp_transform_count), kTempTransformIdentityIndex);
    m_TempTransformHierarchyIndices.assign(static_cast<size_t>(temp_transform_count), 0);
    m_BoneTransformIndices.assign(static_cast<size_t>(m_BoneCount), kTempTransformIdentityIndex);
    m_TempTransforms.assign(static_cast<size_t>(temp_transform_count), Matrix4x4::IDENTITY);

    m_TempParentIndices[kTempTransformIdentityIndex] = 0;
    m_TempTransformHierarchyIndices[kTempTransformIdentityIndex] = 0;
    for (int temp_transform_index = kTempTransformPrefixCount;
         temp_transform_index < temp_transform_count; ++temp_transform_index)
    {
        const int32_t hierarchy_index =
            map_temp_to_hierarchy[static_cast<size_t>(temp_transform_index)];
        m_TempTransformHierarchyIndices[static_cast<size_t>(temp_transform_index)] = hierarchy_index;
        const int32_t parent_hierarchy_index =
            m_BoneDefinitions[static_cast<size_t>(hierarchy_index)].parent_index;
        m_TempParentIndices[static_cast<size_t>(temp_transform_index)] =
            (parent_hierarchy_index == -1)
                ? kTempTransformIdentityIndex
                : map_hierarchy_to_temp[static_cast<size_t>(parent_hierarchy_index)];
    }
    for (int i = 0; i < m_BoneCount; ++i)
    {
        const int32_t hierarchy_index = m_SkeletonIndices[static_cast<size_t>(i)];
        m_BoneTransformIndices[static_cast<size_t>(i)] =
            (hierarchy_index != -1) ? map_hierarchy_to_temp[static_cast<size_t>(hierarchy_index)]
                                    : kTempTransformIdentityIndex;
    }

    m_Bones = new Bone[m_BoneCount];
    for (int i = 0; i < m_BoneCount; i++)
    {
        RawBone& bone_definition = m_BoneDefinitions[static_cast<size_t>(i)];
        // Topological order guarantees the parent is already initialised.
        Bone* parent_bone =
            (bone_definition.parent_index >= 0 && bone_definition.parent_index < i) ? &m_Bones[bone_definition.parent_index]
                                                                                   : nullptr;
        m_Bones[i].Initialize(&bone_definition, parent_bone);
    }
}

void Skeleton::SetInverseBindMatrices(const std::vector<Matrix4x4>& bindposes)
{
    if (bindposes.empty())
        return;
    m_InverseBindMatrices = bindposes;
    LOG_INFO(ZAnimation, "SKINDIAG|SET inverse_bind count={}", m_InverseBindMatrices.size());
    for (int i = 0; i < std::min<int>(8, static_cast<int>(m_InverseBindMatrices.size())); ++i)
    {
        LogSkinDiagMatrix("SET", i, m_InverseBindMatrices[static_cast<size_t>(i)]);
    }
}

void Skeleton::ApplyAnimation(const BlendStateWithClipData& blend_state)
{
    if (!m_Bones)
    {
        return;
    }

    // Reset first: every channel in this engine is a DELTA on the bind pose, so
    // accumulating onto a pose left over from the previous frame compounds it.
    ResetSkeleton();

    const size_t bone_count = static_cast<size_t>(m_BoneCount);
    // Reused member scratch (P0.2): assign() first, always -- these carry last
    // frame's values otherwise. Capacity survives, so steady state does not
    // allocate.
    // AccumulateBlend() ADDS contributions, so the accumulator must start at
    // the additive zero. BonePose::Identity() is the NEUTRAL POSE (scale 1,
    // identity rotation) and using it here made every sampled scale 1+1=2,
    // which blows the skinned mesh apart as soon as a bone map resolves.
    AnimationSkinning::BonePose zero_accumulator;
    zero_accumulator.m_Rotation = Quaternion::ZERO;
    zero_accumulator.m_Scale    = Vector3::ZERO;
    m_AccumulatorScratch.assign(bone_count, zero_accumulator);
    m_TotalWeightScratch.assign(bone_count, 0.0f);
    std::vector<AnimationSkinning::BonePose>& accumulator = m_AccumulatorScratch;
    std::vector<float>& total_weight = m_TotalWeightScratch;

    const size_t clip_count = std::min({static_cast<size_t>(std::max(blend_state.clip_count, 0)),
                                        blend_state.blend_clip.size(),
                                        blend_state.blend_anim_skel_map.size()});

    for (size_t clip_index = 0; clip_index < clip_count; clip_index++)
    {
        // The skeleton map is a PPtr and can legitimately resolve to null
        // (asset still loading, or missing on disk). Dereferencing it here
        // crashes the whole frame, so skip this clip instead.
        const AnimSkelMap* anim_skel_map = blend_state.blend_anim_skel_map[clip_index];
        if (anim_skel_map == nullptr)
        {
            continue;
        }

        // Borrowed from AnimationSystem's cache (P0.2): the entry is valid for
        // the duration of this Tick. Guarded anyway -- BuildBlendStateWithClipData
        // never pushes a null, but ApplyAnimation is public and a hand-built
        // BlendStateWithClipData must not be able to fault here.
        const AnimationClip* animation_clip_ptr = blend_state.blend_clip[clip_index];
        if (animation_clip_ptr == nullptr)
        {
            continue;
        }
        const AnimationClip& animation_clip = *animation_clip_ptr;
        const float phase = (clip_index < blend_state.blend_ratio.size()) ? blend_state.blend_ratio[clip_index] : 0.0f;

        // SampleClip assign()s into this, so the reused buffer needs no explicit
        // clear; it was a fresh local (one allocation per clip per frame) before.
        std::vector<AnimationSkinning::BonePose>& poses = m_PoseScratch;
        AnimationSkinning::SampleClip(animation_clip, phase, AnimationSkinning::WrapMode::Loop, poses);
        const size_t node_count = std::min(poses.size(), anim_skel_map->convert.size());
        for (size_t node_index = 0; node_index < node_count; node_index++)
        {
            // convert[] is authored in JOINTS_0 / bindpose order (the clip's
            // node_map names match bones_map[convert[i]]), while m_Bones and the
            // accumulator are in topological slot order. Unity does this pairing
            // with m_OptimizedBones.skeletonIndices; do the same here.
            const int authored_bone_index = anim_skel_map->convert[node_index];
            if (authored_bone_index < 0)
            {
                continue;
            }
            const int bone_index =
                (static_cast<size_t>(authored_bone_index) < m_SkeletonIndices.size() &&
                 m_SkeletonIndices[static_cast<size_t>(authored_bone_index)] >= 0)
                    ? m_SkeletonIndices[static_cast<size_t>(authored_bone_index)]
                    : authored_bone_index;
            if (bone_index < 0 || static_cast<size_t>(bone_index) >= bone_count)
            {
                continue;
            }

            float weight = 1.0f;
            if (clip_index < blend_state.blend_weight.size())
            {
                const std::vector<float>& bone_weights = blend_state.blend_weight[clip_index].blend_weight;
                if (static_cast<size_t>(authored_bone_index) < bone_weights.size())
                {
                    weight = bone_weights[static_cast<size_t>(authored_bone_index)];
                }
            }

            AnimationSkinning::AccumulateBlend(
                poses[node_index], weight, accumulator[static_cast<size_t>(bone_index)],
                total_weight[static_cast<size_t>(bone_index)]);
        }
    }

    for (size_t bone_index = 0; bone_index < bone_count; bone_index++)
    {
        // Unity semantics: AnimationClip curves are ABSOLUTE local TRS of each
        // bone's Transform. SampleClip/AccumulateBlend already produced them;
        // set them on the bone directly (no delta / ComposeDelta conversion).
        AnimationSkinning::BonePose local = accumulator[bone_index];

        if (total_weight[bone_index] > 0.0f)
        {
            AnimationSkinning::NormalizeBlendAccumulator(local, total_weight[bone_index]);
        }
        else
        {
            // No curve bound for this Transform: keep its rest local TRS.
            Vector3 bind_position;
            Quaternion bind_rotation;
            Vector3 bind_scale;
            MakeBindPose(m_BoneDefinitions[bone_index], bind_position, bind_rotation, bind_scale);
            local.m_Position = bind_position;
            local.m_Rotation = bind_rotation;
            local.m_Scale = bind_scale;
        }

        Bone& bone = m_Bones[bone_index];
        bone.SetPosition(local.m_Position);
        bone.SetOrientation(local.m_Rotation);
        bone.SetScale(local.m_Scale);
    }

    for (size_t i = 0; i < bone_count; i++)
    {
        m_Bones[i].Update();
    }

    // Unity SkinnedMeshRendererManager::CalculateSkinningMatrices
    // (Runtime/Graphics/Mesh/SkinnedMeshRendererManager.cpp:273-281):
    //   localX = hierarchy->localTransforms[hierarchyIndex[i]]
    //   tempTransforms[i] = mul(tempTransforms[parentIndex[i]], affineTo4x4(localX))
    // localX here is the bone's local TRS sampled from the clip; SetTRS-equivalent
    // matrix construction is MakeUnityBoneMatrix (QuaternionToMatrix + scale/pos).
    // Unity SkinnedMeshRendererManager.cpp::CalculateSkinningMatrices:257-287
    // (prepared / IsRendererPrepared branch):
    //   tempTransforms[kTempTransformIdentityIndex] = Matrix4x4fTofloat4x4(rootPose);
    //   for (int i = 1; i < info.tempTransformCount; ++i) {
    //       UInt32 hierarchyIndex = info.tempTransformHierarchyIndices[i];
    //       UInt32 parentIndex = info.tempTransformParentIndices[i];
    //       affineX localX; convert(hierarchy->localTransforms[hierarchyIndex], localX);
    //       tempTransforms[i] = mul(tempTransforms[parentIndex], affineTo4x4(localX));
    //   }
    const int kTempTransformIdentityIndex = 0;
    const int kTempTransformPrefixCount = 1;
    m_TempTransforms.assign(static_cast<size_t>(m_TempTransformCount), Matrix4x4::IDENTITY);
    m_TempTransforms[kTempTransformIdentityIndex] = m_RootPose;
    for (int i = kTempTransformPrefixCount; i < m_TempTransformCount; ++i)
    {
        const int32_t hierarchy_index = m_TempTransformHierarchyIndices[static_cast<size_t>(i)];
        const int32_t parent_index = m_TempParentIndices[static_cast<size_t>(i)];
        const Bone& bone = m_Bones[hierarchy_index];
        const Matrix4x4 local_x = MakeUnityBoneMatrix(bone.GetPosition(), bone.GetScale(), bone.GetOrientation());
        m_TempTransforms[static_cast<size_t>(i)] =
            m_TempTransforms[static_cast<size_t>(parent_index)] * local_x;
    }
}

void Skeleton::OutputAnimationResult(AnimationResult& out_result)
{
    AnimationResult& animation_result = out_result;
    // clear() keeps the caller's buffer; this used to build a fresh
    // AnimationResult and return it by value, reallocating every frame.
    animation_result.node.clear();
    if (!m_Bones)
    {
        return;
    }

    static int s_skin_diag_calls = 0;
    // Diagnostics were a one-shot investigation aid; keep them compiled but off.
    const bool dump_skin_diag = false;
    ++s_skin_diag_calls;
    if (dump_skin_diag)
    {
        LOG_INFO(ZAnimation,
                 "SKINDIAG|FRAME call={} bones={} inv={}",
                 s_skin_diag_calls,
                 m_BoneCount,
                 m_InverseBindMatrices.size());
    }

    // Unity: MultiplyMatrices4x4(&poseMatrices[skeletonIndices[i]], &bindPoses[i], &out[i]).
    // i is the mesh bindpose / JOINTS_0 index, m_Bones is topologically ordered.
    animation_result.node.reserve(static_cast<size_t>(m_BoneCount));
    for (int i = 0; i < m_BoneCount; i++)
    {
        // Unity SkinnedMeshRendererManager.cpp::CalculateSkinningMatrices:285
        //   outPoses[i] = mul(tempTransforms[info.boneTransformIndices[i]],
        //                     bindPoses[i]);
        const int32_t bone_slot =
            (static_cast<size_t>(i) < m_BoneTransformIndices.size())
                ? m_BoneTransformIndices[static_cast<size_t>(i)]
                : 0;
        const Bone& bone = m_Bones[bone_slot > 0 ? bone_slot - 1 : 0];

        const Matrix4x4 object_matrix =
            (static_cast<size_t>(bone_slot) < m_TempTransforms.size())
                ? m_TempTransforms[static_cast<size_t>(bone_slot)]
                : Matrix4x4::IDENTITY;
        const Matrix4x4& inverse_bind =
            (static_cast<size_t>(i) < m_InverseBindMatrices.size()) ? m_InverseBindMatrices[static_cast<size_t>(i)]
                                                                   : Matrix4x4::IDENTITY;

        Matrix4x4 skinning_matrix = object_matrix * inverse_bind;

        if (dump_skin_diag && i < 8)
        {
            LogSkinDiagBone(i, bone);
            LogSkinDiagMatrix("OBJ", i, object_matrix);
            LogSkinDiagMatrix("BIN", i, inverse_bind);
            LogSkinDiagMatrix("SKN", i, skinning_matrix);
            LogSkinDiagHex("OBJ", i, object_matrix);
            LogSkinDiagHex("BIN", i, inverse_bind);
            LogSkinDiagHex("SKN", i, skinning_matrix);
        }

        AnimationResultElement element;
        // +1: slot 0 of the GPU palette is the identity root (see Skinning.h).
        element.index = bone.GetID();
        element.transform = skinning_matrix.toMatrix4x4_();
        if (dump_skin_diag && i < 8)
        {
            // Round-trip through the Matrix4x4_ upload chain.
            LogSkinDiagHex("RTP", i, Matrix4x4(element.transform));
        }
        animation_result.node.push_back(element);
    }
}

const Bone* Skeleton::GetBones() const
{
    return m_Bones;
}

int32_t Skeleton::GetBonesCount() const
{
    return m_BoneCount;
}
