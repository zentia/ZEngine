#include "Runtime/Function/Framework/Component/Animation/AnimationComponent.h"

#include "Runtime/BaseClasses/GameObject.h"
#include "Runtime/Core/Base/Macro.h"
#include "Runtime/Function/Animation/AnimationSystem.h"
#include "Runtime/Function/Framework/Component/Mesh/SkinMeshRenderer.h"
#include "Runtime/Function/Framework/Component/Transform/Transform.h"
#include "Runtime/Resource/ResType/Data/MeshData.h"
#include "Runtime/Function/Framework/Component/Motor/MotorComponent.h"
#include "Runtime/Resource/Asset/AssetManager.h"

#include <algorithm>
#include <cmath>

namespace
{
    // BlendState stores parallel vectors; slot `slot` is only usable when the
    // matching entry exists, so grow-with-default rather than push_back()
    // (which would leave the other arrays a slot short).
    void EnsureSlot(std::vector<float>& values, size_t slot, float fallback)
    {
        if (values.size() <= slot)
        {
            values.resize(slot + 1, fallback);
        }
    }
}  // namespace



void AnimationComponent::PostLoadResource(GameObject* parent_object)
{
    m_ParentObject = parent_object;

    SkeletonData* skeleton_res = AnimationSystem::TryLoadSkeleton(m_AnimationRes.skeleton_file_path);
    if (skeleton_res == nullptr)
    {
        // Used to dereference null here and take the whole process down on a
        // missing .skeleton asset. A component that cannot animate is far
        // cheaper than a crash on level load.
        LOG_ERROR(ZAnimation, "AnimationComponent: skeleton '{}' could not be loaded",
                  m_AnimationRes.skeleton_file_path.c_str());
        return;
    }

    m_Skeleton.BuildSkeleton(*skeleton_res);

    // Unity's SkinnedMeshRenderer owns bindposes[] on the mesh; use them when
    // authored, otherwise fall back to the matrices derived from binding_pose.
    if (m_ParentObject != nullptr)
    {
        if (const SkinMeshRenderer* smr = m_ParentObject->tryGetComponentConst(SkinMeshRenderer))
        {
            const auto& subs = smr->getSubMeshes();
            LOG_INFO(ZAnimation, "SKINDIAG|LOAD submeshes={}", subs.size());
            if (!subs.empty())
            {
                if (auto* am = GET_SYSTEM(AssetManager); am != nullptr)
                {
                    MeshData* mesh = am->loadAsset<MeshData>(subs[0].m_MeshAsset);
                    LOG_INFO(ZAnimation,
                             "SKINDIAG|LOAD mesh_bindposes={}",
                             mesh != nullptr ? mesh->bindposes.size() : static_cast<size_t>(0));
                    if (mesh != nullptr && !mesh->bindposes.empty())
                    {
                        std::vector<Matrix4x4> bp;
                        bp.reserve(mesh->bindposes.size());
                        for (const auto& m : mesh->bindposes) bp.emplace_back(m);
                        m_Skeleton.SetInverseBindMatrices(bp);
                    }
                }
            }
        }
    }

    // PR-SK3: an optional state machine. A missing / unreadable controller is
    // reported and the component falls back to the old blend state, so a broken
    // reference degrades to "plays the old way" instead of a dead character.
    if (m_AnimationRes.controller_file_path.empty())
    {
        return;
    }

    auto* asset_manager = GET_SYSTEM(AssetManager);
    if (asset_manager == nullptr)
    {
        return;
    }

    AnimatorController* controller =
        asset_manager->loadAsset<AnimatorController>(m_AnimationRes.controller_file_path);
    if (controller == nullptr)
    {
        LOG_ERROR(ZAnimation, "AnimationComponent: controller '{}' could not be loaded",
                  m_AnimationRes.controller_file_path.c_str());
        return;
    }

    std::string error;
    if (!m_Animator.Initialize(*controller, error))
    {
        LOG_ERROR(ZAnimation, "AnimationComponent: {}", error);
        return;
    }
    m_Controller = controller;

    // P0.1: complete any state whose length was left unfilled from the clip's
    // own baked duration. This is the only layer that may touch assets --
    // AnimatorInstance stays asset-free so it remains headless-drivable and
    // shareable across instances.
    //
    // The authored length still WINS when it is set: it is the artist's
    // deliberate override (retimed state, or a clip authored at the wrong
    // length), and silently replacing it from the asset would make the
    // Inspector field a lie.
    for (size_t state_index = 0; state_index < controller->states.size(); ++state_index)
    {
        const AnimatorState& state = controller->states[state_index];
        if (state.clip_length > 0.0f || state.clip_file_path.empty())
        {
            continue;
        }
        const std::shared_ptr<AnimationClip> clip = AnimationSystem::TryLoadAnimation(state.clip_file_path);
        if (clip == nullptr || !(clip->duration > 0.0f))
        {
            // Clips baked before `duration` existed read back as 0. The state
            // keeps length 0, i.e. "hold at time 0" -- exactly the behaviour
            // before P0.1, so an un-reimported project does not change.
            continue;
        }
        m_Animator.SetStateClipLength(static_cast<int>(state_index), clip->duration);
        LOG_INFO(ZAnimation, "AnimationComponent: state '{}' took its {}s length from clip '{}'",
                 state.name.c_str(), clip->duration, state.clip_file_path.c_str());
    }
}

void AnimationComponent::Tick(float delta_time)
{
    // Unity SkinnedMeshRenderer.cpp:469 / UnoptimizedGenerateMatricesJob:503-508:
    //   rootPose = GetActualRootBone().GetWorldToLocalMatrixNoScale();
    // GetActualRootBone() (SkinnedMeshRenderer.cpp:1467-1477) returns
    // m_RootBone when set, else the renderer's own Transform. This engine has
    // no m_RootBone field, so the component's Transform is the root bone.
    if (m_ParentObject != nullptr)
    {
        if (const Transform* transform_component = m_ParentObject->tryGetComponentConst(Transform))
        {
            m_Skeleton.SetRootPose(transform_component->GetWorldToLocalMatrix());
        }
    }

    // A Timeline animation clip owns the pose while it is active: sample its clip at
    // the phase the Timeline set, and advance nothing (neither the state machine nor
    // the authored blend state), so both resume exactly where they were afterwards.
    if (m_HasTimelineOverride)
    {
        AnimationSystem::BuildBlendStateWithClipData(m_TimelineBlendState, m_ClipDataScratch);
        m_Skeleton.ApplyAnimation(m_ClipDataScratch);
        m_Skeleton.OutputAnimationResult(m_AnimationRes.animation_result);
        return;
    }

    // PR-SK3: a controller supersedes the hand-authored blend state entirely.
    // The state machine emits a BlendState of its own (one clip, or two during
    // a crossfade) so both paths share the one sampler.
    if (m_Controller != nullptr)
    {
        // Drive the locomotion state machine from the same motor speed the
        // legacy blend path scales playback by, so idle/walk/run transitions
        // agree with actual movement instead of a second source of truth.
        if (m_ParentObject != nullptr)
        {
            if (const MotorComponent* motor = m_ParentObject->tryGetComponentConst(MotorComponent))
            {
                m_Animator.SetFloat("speed", Math::Clamp(motor->getSpeedRatio(), 0.0f, 1.0f));
            }
        }
        m_Animator.Tick(delta_time);
        // AnimatorInstance builds a minimal BlendState ("a crossfade blends
        // every bone", no masks). This skeleton's authored blend state carries
        // masks and other per-clip metadata that BuildBlendStateWithClipData()
        // uses to decide which bones stay at their bind pose. Start from that
        // authored state and overlay only the state machine's clip choices,
        // otherwise helper bones get animated and the skinned mesh tears apart.
        const BlendState& animator_state = m_Animator.GetBlendState();
        BlendState controller_state = m_AnimationRes.blend_state;
        controller_state.clip_count = animator_state.clip_count;
        controller_state.blend_clip_file_path = animator_state.blend_clip_file_path;
        // Keep the authored bone map: the AnimatorState's .zasset map resolves
        // to a different PPtr than the prefab's .json one, and the two produce
        // different bind-pose bones. Only clips come from the state machine.
        controller_state.blend_clip_file_length = animator_state.blend_clip_file_length;
        controller_state.blend_weight = animator_state.blend_weight;
        controller_state.blend_ratio = animator_state.blend_ratio;
        AnimationSystem::BuildBlendStateWithClipData(controller_state, m_ClipDataScratch);
        m_Skeleton.ApplyAnimation(m_ClipDataScratch);
        m_Skeleton.OutputAnimationResult(m_AnimationRes.animation_result);
        return;
    }

    BlendState& blend_state = m_AnimationRes.blend_state;

    // A component authored without a clip (or whose clip list is still empty
    // while streaming) used to index [0] unconditionally and crash.
    if (blend_state.blend_clip_file_length.empty() || blend_state.blend_ratio.empty())
    {
        return;
    }

    // Advance every clip's phase and wrap it into [0, 1). The mixer samples with
    // WrapMode::Loop, so a phase outside that range would be meaningless.
    // Locomotion clips should follow the character's actual speed: a standing
    // character holds the pose, a moving one cycles the walk at a matching rate.
    float playback_scale = 1.0f;
    if (m_ParentObject != nullptr)
    {
        if (const MotorComponent* motor = m_ParentObject->tryGetComponentConst(MotorComponent))
        {
            playback_scale = Math::Clamp(motor->getSpeedRatio(), 0.0f, 1.0f);
        }
    }

    const size_t clip_count = std::min(blend_state.blend_clip_file_length.size(), blend_state.blend_ratio.size());
    for (size_t clip_index = 0; clip_index < clip_count; ++clip_index)
    {
        const float length = blend_state.blend_clip_file_length[clip_index];
        if (length <= 0.0f)
        {
            continue;  // Zero/negative length: hold the current phase.
        }

        float ratio = blend_state.blend_ratio[clip_index] + (delta_time / length) * playback_scale;
        ratio -= std::floor(ratio);
        blend_state.blend_ratio[clip_index] = ratio;
    }

    AnimationSystem::BuildBlendStateWithClipData(blend_state, m_ClipDataScratch);
    m_Skeleton.ApplyAnimation(m_ClipDataScratch);
    m_Skeleton.OutputAnimationResult(m_AnimationRes.animation_result);
}

// ---- Editor-facing slot access ---------------------------------------------

eastl::string AnimationComponent::GetClipPath() const
{
    const std::vector<eastl::string>& clips = m_AnimationRes.blend_state.blend_clip_file_path;
    return clips.empty() ? eastl::string() : clips.front();
}

eastl::string AnimationComponent::GetAnimSkelMapPath() const
{
    const std::vector<eastl::string>& maps = m_AnimationRes.blend_state.blend_anim_skel_map_path;
    return maps.empty() ? eastl::string() : maps.front();
}

float AnimationComponent::GetClipLength() const
{
    const std::vector<float>& lengths = m_AnimationRes.blend_state.blend_clip_file_length;
    return lengths.empty() ? 0.0f : lengths.front();
}

void AnimationComponent::SetControllerPath(const char* path)
{
    m_AnimationRes.controller_file_path = (path != nullptr) ? path : "";
}

void AnimationComponent::SetSkeletonPath(const char* path)
{
    m_AnimationRes.skeleton_file_path = (path != nullptr) ? path : "";
}

void AnimationComponent::SetClipPath(const eastl::string& path)
{
    SetClipPath(path.c_str());
}

void AnimationComponent::SetClipPath(const char* path)
{
    BlendState& blend_state = m_AnimationRes.blend_state;
    if (blend_state.blend_clip_file_path.empty())
    {
        blend_state.blend_clip_file_path.emplace_back();
    }
    blend_state.blend_clip_file_path[0] = (path != nullptr) ? path : "";

    // Without length / ratio / weight, Tick() bails out before it ever samples a
    // clip, so a "clip assigned" component would stand perfectly still.
    EnsureSlot(blend_state.blend_clip_file_length, 0, 1.0f);
    EnsureSlot(blend_state.blend_ratio, 0, 0.0f);
    EnsureSlot(blend_state.blend_weight, 0, 1.0f);
    blend_state.clip_count = static_cast<int>(blend_state.blend_clip_file_path.size());
}

void AnimationComponent::SetAnimSkelMapPath(const char* path)
{
    BlendState& blend_state = m_AnimationRes.blend_state;
    if (blend_state.blend_anim_skel_map_path.empty())
    {
        blend_state.blend_anim_skel_map_path.emplace_back();
    }
    blend_state.blend_anim_skel_map_path[0] = (path != nullptr) ? path : "";
    // AnimationSystem only counts a clip as usable when its bone map is present,
    // so keep the two lists the same length.
    if (blend_state.blend_anim_skel_map_path.size() > blend_state.blend_clip_file_path.size())
    {
        blend_state.blend_clip_file_path.resize(blend_state.blend_anim_skel_map_path.size());
    }
    blend_state.clip_count = static_cast<int>(blend_state.blend_clip_file_path.size());
}

void AnimationComponent::SetClipLength(float seconds)
{
    EnsureSlot(m_AnimationRes.blend_state.blend_clip_file_length, 0, 1.0f);
    m_AnimationRes.blend_state.blend_clip_file_length[0] = seconds;
}

bool AnimationComponent::SetTimelineOverride(const eastl::string& clip_path, float phase)
{
    if (clip_path.empty())
    {
        return false;
    }

    // The override samples through a bone map the component already has: the authored
    // slot 0, else whatever the state machine is currently sampling through. Without
    // one, BuildBlendStateWithClipData() would reject the state (and log) every frame.
    eastl::string bone_map;
    const BlendState& authored = m_AnimationRes.blend_state;
    if (!authored.blend_anim_skel_map_path.empty() && !authored.blend_anim_skel_map_path[0].empty())
    {
        bone_map = authored.blend_anim_skel_map_path[0];
    }
    else if (m_Controller != nullptr)
    {
        const BlendState& animator_state = m_Animator.GetBlendState();
        if (!animator_state.blend_anim_skel_map_path.empty() && !animator_state.blend_anim_skel_map_path[0].empty())
        {
            bone_map = animator_state.blend_anim_skel_map_path[0];
        }
    }
    if (bone_map.empty())
    {
        return false;
    }

    // Rebuilt in place each call: the vectors keep their capacity, so a Timeline that
    // updates the phase every frame does not allocate every frame.
    BlendState& state = m_TimelineBlendState;
    state.clip_count = 1;
    state.blend_clip_file_path.resize(1);
    state.blend_clip_file_path[0] = clip_path;
    state.blend_clip_file_length.assign(1, 1.0f);
    state.blend_anim_skel_map_path.resize(1);
    state.blend_anim_skel_map_path[0] = bone_map;
    state.blend_weight.assign(1, 1.0f);
    state.blend_mask_file_path.clear();
    state.blend_ratio.assign(1, std::clamp(std::isfinite(phase) ? phase : 0.0f, 0.0f, std::nextafter(1.0f, 0.0f)));
    m_HasTimelineOverride = true;
    return true;
}

void AnimationComponent::ClearTimelineOverride()
{
    m_HasTimelineOverride = false;
}

const AnimationResult& AnimationComponent::GetResult() const
{
    return m_AnimationRes.animation_result;
}

const Skeleton& AnimationComponent::GetSkeleton() const
{
    return m_Skeleton;
}

eastl::string AnimationComponent::GetFiredEvent(int index) const
{
    const std::vector<eastl::string>& events = m_Animator.GetFiredEvents();
    if (index < 0 || index >= static_cast<int>(events.size()))
    {
        return eastl::string();
    }
    return events[static_cast<size_t>(index)];
}
