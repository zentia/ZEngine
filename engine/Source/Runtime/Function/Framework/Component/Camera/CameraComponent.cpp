#include "Runtime/Function/Framework/Component/Camera/CameraComponent.h"

#include "Application/Application.h"
#include "Runtime/BaseClasses/GameObject.h"
#include "Runtime/BaseClasses/ObjectManager.h"
#include "Runtime/Core/Serialize/TransferUtility.h"
#include "Runtime/Core/Base/Macro.h"
#include "Runtime/Core/Math/MathHeaders.h"
#include "Runtime/Core/Memory/MemoryManager.h"
#include "Runtime/Function/Character/Character.h"
#include "Runtime/Function/Framework/Component/Transform/Transform.h"
#include "Runtime/Function/Framework/Level/Level.h"
#include "Runtime/Function/Framework/World/WorldManager.h"
#include "Runtime/Function/Input/EnhancedInputSystem.h"
#include "Runtime/Function/Input/InputSystem.h"
#include "Runtime/Function/Physics/Physics.h"
#include "Runtime/Function/Physics/PhysicsQuery.h"
#include "Runtime/Function/Render/RenderCamera.h"
#include "Runtime/Function/Render/RenderSwapContext.h"
#include "Runtime/Function/Render/RenderSystem.h"
#include "Runtime/BaseClasses/Cast.h"
#include "Runtime/Function/Render/WindowSystem.h"

#include <algorithm>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace
{
    /// Which camera owns which default parameter (parameter instance ID -> owning camera).
    /// The parameter itself carries no owner and file-loaded parameters look identical to a
    /// default one from the outside, so "who frees this" needs its own record. A side table
    /// rather than a field on CameraParameter: no change to a serialized resource class.
    struct OwnedParameterRegistry
    {
        std::mutex mutex;
        std::unordered_map<int32_t, const void*> owner_of;
        static OwnedParameterRegistry& Get()
        {
            static OwnedParameterRegistry registry;
            return registry;
        }
        void Set(int32_t parameter_id, const void* owner)
        {
            std::lock_guard<std::mutex> lock(mutex);
            owner_of[parameter_id] = owner;
        }
        void Erase(int32_t parameter_id)
        {
            std::lock_guard<std::mutex> lock(mutex);
            owner_of.erase(parameter_id);
        }
        bool IsOwnedByAnother(int32_t parameter_id, const void* me)
        {
            std::lock_guard<std::mutex> lock(mutex);
            auto it = owner_of.find(parameter_id);
            return it != owner_of.end() && it->second != me;
        }
    };

    /// Build the default parameter for `mode` THROUGH ObjectManager::NewObject, which gives it
    /// a real (negative) instance ID. A bare MemoryManager::CreateObject leaves the ID at 0,
    /// and PPtr<T>(ptr) keys on the ID -- so the old code stored a PPtr that read back NULL,
    /// PostLoadResource returned early ("camera parameter is null") and the render hand-off
    /// behind it was dead code. Pairing: NewObject is mimalloc, released with
    /// MemoryManager::DestroyObject (see ReleaseOwnedDefaultParameter).
    CameraParameter* createDefaultCameraParameter(CameraMode mode)
    {
        ObjectManager* object_manager = GET_SYSTEM(ObjectManager);
        if (object_manager == nullptr)
            return nullptr;
        switch (mode)
        {
            case CameraMode::third_person:
                return object_manager->NewObject<ThirdPersonCameraParameter>();
            case CameraMode::free:
                return object_manager->NewObject<FreeCameraParameter>();
            case CameraMode::first_person:
            case CameraMode::invalid:
            default:
                return object_manager->NewObject<FirstPersonCameraParameter>();
        }
    }
}  // namespace

namespace
{
    /// The render swap context, or null in a process without a RenderSystem (editor tools,
    /// headless tests, a server). A camera still has to LOAD there -- PostLoadResource and
    /// OnSerializedFieldsUpdated run when a prefab holding one is instantiated or an
    /// Inspector field is committed. Dereferencing GET_SYSTEM(RenderSystem) unguarded
    /// crashes natively (SIGSEGV at the swap-data offset) while wasm, which does not trap
    /// on low addresses, silently writes through it -- so only a native run shows it.
    RenderSwapContext* TryGetSwapContext()
    {
        RenderSystem* render_system = GET_SYSTEM(RenderSystem);
        return render_system != nullptr ? &render_system->GetSwapContext() : nullptr;
    }
    /// 场景里活着的 `CameraComponent`。
    ///
    /// 为什么需要它：`GameObject::FindObjectsOfType` 要活动关卡，headless 下
    /// `WorldManager::getCurrentActiveLevel()` 恒为 nullptr（见
    /// `TestObjectLifecycle` 的 AM1），于是那条路在测试里永远返回空 —— "没找到
    /// 相机"和"相机看不见"长得一模一样，是最难查的那类假阴性。
    ///
    /// 用 `vector` 而不是 `set`：数量是个位数，而且顺序得稳定（第 0 台就是第 0
    /// 台，`isVisible` 的判定顺序因此可复现）。
    struct CameraComponentRegistry
    {
        std::mutex mutex;
        std::vector<CameraComponent*> cameras;

        static CameraComponentRegistry& Get()
        {
            static CameraComponentRegistry registry;
            return registry;
        }
        void Add(CameraComponent* camera)
        {
            std::lock_guard<std::mutex> lock_guard(mutex);
            cameras.push_back(camera);
        }
        void Remove(CameraComponent* camera)
        {
            std::lock_guard<std::mutex> lock_guard(mutex);
            cameras.erase(std::remove(cameras.begin(), cameras.end(), camera), cameras.end());
        }
    };
}  // namespace

CameraComponent::CameraComponent()
{
    CameraComponentRegistry::Get().Add(this);
}

CameraComponent::~CameraComponent()
{
    CameraComponentRegistry::Get().Remove(this);
    ReleaseOwnedDefaultParameter();
}

void CameraComponent::ReleaseOwnedDefaultParameter()
{
    if (m_OwnedDefaultParameterId == 0)
        return;

    // Only destroy it if it is still THE parameter this component holds. If something
    // replaced it (Initialize with an external one, a field edit), whoever replaced it
    // owns the new one and the default is already unreachable from here -- but it is
    // still ours to free, so look it up by the remembered ID rather than by the PPtr.
    ObjectManager* object_manager = GET_SYSTEM(ObjectManager);
    Object* owned = object_manager != nullptr ? object_manager->IDToPointer(m_OwnedDefaultParameterId) : nullptr;
    OwnedParameterRegistry::Get().Erase(m_OwnedDefaultParameterId);
    // Clearing the ID is belt-and-braces: heap IDs only count down and are never reused
    // (ObjectManager::m_NextHeapInstanceID), so a second pass would look up a de-registered ID
    // and find nothing. Kept so correctness does not rest on that external invariant.
    m_OwnedDefaultParameterId = 0;
    if (owned != nullptr)
    {
        // NewObject -> MemoryManager::CreateObject (mimalloc) -> MemoryManager::DestroyObject.
        MemoryManager::DestroyObject(owned);
    }
}

void CameraComponent::CreateOwnedDefaultParameter()
{
    ReleaseOwnedDefaultParameter();
    CameraParameter* created = createDefaultCameraParameter(m_CameraMode);
    m_CameraRes.m_Parameter = PPtr<CameraParameter>(created);
    m_OwnedDefaultParameterId = created != nullptr ? created->GetInstanceID() : 0;
    if (m_OwnedDefaultParameterId != 0)
        OwnedParameterRegistry::Get().Set(m_OwnedDefaultParameterId, this);
}

void CameraComponent::DetachFromParameterOwnedElsewhere()
{
    CameraParameter* shared = m_CameraRes.m_Parameter;
    if (shared == nullptr || shared->GetInstanceID() == m_OwnedDefaultParameterId)
        return;
    if (!OwnedParameterRegistry::Get().IsOwnedByAnother(shared->GetInstanceID(), this))
        return;

    // Copy the values into a fresh NewObject of the same type (NOT CloneObjectViaSerialization:
    // that allocates with Produce / `new`, which would not pair with the DestroyObject this
    // camera frees its default with). If the shared parameter is not the type this camera's
    // mode asks for, the fresh default stands -- the same rule OnSerializedFieldsUpdated uses.
    CameraParameter* fresh = createDefaultCameraParameter(m_CameraMode);
    if (fresh == nullptr)
        return;
    if (fresh->GetType() == shared->GetType())
    {
        std::vector<uint8_t> bytes;
        TransferUtility::WriteObjectToVector(*shared, bytes);
        if (!bytes.empty())
            TransferUtility::ReadObjectFromVector(*fresh, bytes);
    }
    ReleaseOwnedDefaultParameter();  // normally nothing: a clone owns no default yet
    m_CameraRes.m_Parameter = PPtr<CameraParameter>(fresh);
    m_OwnedDefaultParameterId = fresh->GetInstanceID();
    OwnedParameterRegistry::Get().Set(m_OwnedDefaultParameterId, this);
}

void CameraComponent::Initialize(CameraMode mode, CameraParameter* parameter)
{
    // An externally supplied parameter replaces whatever default we made; that default is
    // ours to free, the new one is not.
    ReleaseOwnedDefaultParameter();
    m_CameraMode = mode;
    m_CameraRes.m_Parameter = PPtr<CameraParameter>(parameter);
}

CameraParameter* CameraComponent::GetCameraParameter() const
{
    return m_CameraRes.m_Parameter;
}

//-------------------------------------------------------------------------------
Vector3 CameraComponent::GetEyePosition() const
{
    if (m_ParentObject != nullptr)
    {
        if (const Transform* transform_component = m_ParentObject->tryGetComponent(Transform))
        {
            return transform_component->GetPosition();
        }
    }
    return m_Position;
}

float CameraComponent::GetFieldOfView() const
{
    const CameraParameter* parameter = GetCameraParameter();
    // 50 是 `CameraParameter::m_Fov` 的初值；没有参数对象时与它保持一致，
    // 免得"没初始化"和"设了 50"给出两个不同的视锥。
    return parameter != nullptr ? parameter->m_Fov : 50.f;
}

float CameraComponent::GetAspect() const
{
    if (const WindowSystem* window_system = GET_SYSTEM(WindowSystem))
    {
        const std::array<int, 2> size = window_system->GetWindowSize();
        if (size[1] > 0)
        {
            return static_cast<float>(size[0]) / static_cast<float>(size[1]);
        }
    }
    return 16.f / 9.f;
}

Matrix4x4 CameraComponent::GetWorldToClipMatrix() const
{
    const Vector3 eye = GetEyePosition();
    const Matrix4x4 view = Math::MakeLookAtMatrix(eye, eye + m_Forward, m_Up);
    const Matrix4x4 projection = Math::MakePerspectiveMatrix(
        Radian(Math::DegreesToRadians(GetFieldOfView())), GetAspect(), m_NearClipPlane,
        m_FarClipPlane);
    return projection * view;
}

bool CameraComponent::CanSeeAnything() const
{
    // 停用的相机不渲染 —— 那它就不该让任何东西"可见"。
    if (!isEnabled())
    {
        return false;
    }
    return m_ParentObject == nullptr || m_ParentObject->IsActiveInHierarchy();
}

const std::vector<CameraComponent*>& CameraComponent::GetAllCameraComponents()
{
    return CameraComponentRegistry::Get().cameras;
}

void CameraComponent::OnSerializedFieldsUpdated()
{
    if (m_CameraMode == CameraMode::invalid)
    {
        m_CameraMode = CameraMode::first_person;
    }

    CameraParameter* parameter = m_CameraRes.m_Parameter;
    bool should_reset_parameter = (parameter == nullptr);
    if (!should_reset_parameter)
    {
        switch (m_CameraMode)
        {
            case CameraMode::first_person:
                should_reset_parameter = Cast<FirstPersonCameraParameter>(parameter) == nullptr;
                break;
            case CameraMode::third_person:
                should_reset_parameter = Cast<ThirdPersonCameraParameter>(parameter) == nullptr;
                break;
            case CameraMode::free:
                should_reset_parameter = Cast<FreeCameraParameter>(parameter) == nullptr;
                break;
            case CameraMode::invalid:
            default:
                should_reset_parameter = true;
                break;
        }
    }

    if (should_reset_parameter)
    {
        CreateOwnedDefaultParameter();
        parameter = m_CameraRes.m_Parameter;
    }

    if (parameter != nullptr)
    {
        if (RenderSwapContext* swap_context = TryGetSwapContext())
        {
            CameraSwapData camera_swap_data;
            camera_swap_data.m_FovX = parameter->m_Fov;
            swap_context->GetLogicSwapData().m_CameraSwapData = camera_swap_data;
        }
    }

    if (m_IsMainCamera && m_ParentObject != nullptr)
    {
        // Same null story as the render system: the code already tolerates "no active
        // level", it just forgot "no WorldManager at all" (headless prefab instantiate).
        WorldManager* world_manager = GET_SYSTEM(WorldManager);
        Level* current_level = world_manager != nullptr ? world_manager->getCurrentActiveLevel() : nullptr;
        if (current_level != nullptr)
        {
            current_level->SetMainCamera(m_ParentObject->GetID());
        }
    }
}

void CameraComponent::PostLoadResource(GameObject* parent_object)

{
    m_ParentObject = parent_object;

    if (m_CameraMode == CameraMode::invalid)
    {
        m_CameraMode = CameraMode::first_person;
    }
    if (m_CameraRes.m_Parameter == nullptr)
    {
        CreateOwnedDefaultParameter();
    }
    else
    {
        DetachFromParameterOwnedElsewhere();
    }

    if (m_CameraRes.m_Parameter == nullptr)
    {
        LOG_ERROR(ZCamera, "camera parameter is null");
        return;
    }

    if (RenderSwapContext* swap_context = TryGetSwapContext())
    {
        CameraSwapData camera_swap_data;
        camera_swap_data.m_FovX = m_CameraRes.m_Parameter->m_Fov;
        swap_context->GetLogicSwapData().m_CameraSwapData = camera_swap_data;
    }
}

void CameraComponent::Tick(float delta_time)
{
    if (!m_ParentObject)
        return;

    Level* current_level = GET_SYSTEM(WorldManager)->getCurrentActiveLevel();
    std::shared_ptr<Character> current_character = current_level->getCurrentActiveCharacter().lock();
    if (current_character == nullptr)
        return;

    if (current_character->GetObjectID() != m_ParentObject->GetID())
        return;

    switch (m_CameraMode)
    {
        case CameraMode::first_person:
            TickFirstPersonCamera(delta_time);
            break;
        case CameraMode::third_person:
            TickThirdPersonCamera(delta_time);
            break;
        case CameraMode::free:
            TickFreeCamera(delta_time);
            break;
        default:
            break;
    }
}
bool CameraComponent::ApplyRenderTexture()
{
    return true;
}

void CameraComponent::ApplyToGameRenderCamera(RenderCamera& render_camera) const
{
    if (m_CameraRes.m_Parameter != nullptr)
    {
        render_camera.setFOVx(m_CameraRes.m_Parameter->m_Fov);
    }

    Vector3 position = m_Position;
    Vector3 forward = m_Forward;
    Vector3 up = m_Up;

    bool use_runtime_camera_pose = false;
    if (g_isPlaying && m_ParentObject != nullptr)
    {
        Level* current_level = GET_SYSTEM(WorldManager)->getCurrentActiveLevel();
        if (current_level != nullptr)
        {
            std::shared_ptr<Character> current_character = current_level->getCurrentActiveCharacter().lock();
            use_runtime_camera_pose = current_character != nullptr && current_character->GetObjectID() == m_ParentObject->GetID();
        }
    }

    if (!use_runtime_camera_pose && m_ParentObject != nullptr)
    {
        const Transform* transform_component = m_ParentObject->tryGetComponentConst(Transform);
        if (transform_component != nullptr)
        {
            const Quaternion rotation = transform_component->GetRotation();
            position = transform_component->GetPosition();
            forward = rotation * Vector3::NEGATIVE_UNIT_Y;
            up = rotation * Vector3::UNIT_Z;
        }
    }

    if (forward.isZeroLength())
    {
        forward = Vector3::NEGATIVE_UNIT_Y;
    }
    else
    {
        forward.normalise();
    }

    if (up.isZeroLength())
    {
        up = Vector3::UNIT_Z;
    }
    else
    {
        up.normalise();
    }

    const Matrix4x4 desired_mat = Math::MakeLookAtMatrix(position, position + forward, up);
    render_camera.LookAt(position, position + forward, up);
    render_camera.SetMainViewMatrix(desired_mat, RenderCameraType::Game);
}

void CameraComponent::TickFirstPersonCamera(float delta_time)
{
    Level* current_level = GET_SYSTEM(WorldManager)->getCurrentActiveLevel();
    std::shared_ptr<Character> current_character = current_level->getCurrentActiveCharacter().lock();
    if (current_character == nullptr)
        return;

    Quaternion q_yaw, q_pitch;

    q_yaw.FromAngleAxis(GET_SYSTEM(InputSystem)->m_CursorDeltaYaw, Vector3::UNIT_Z);
    q_pitch.FromAngleAxis(GET_SYSTEM(InputSystem)->m_CursorDeltaPitch, m_Left);

    const float offset =
        static_cast<FirstPersonCameraParameter*>((CameraParameter*)m_CameraRes.m_Parameter)->m_VerticalOffset;
    m_Position = current_character->GetPosition() + offset * Vector3::UNIT_Z;

    m_Forward = q_yaw * q_pitch * m_Forward;
    m_Left = q_yaw * q_pitch * m_Left;
    m_Up = m_Forward.crossProduct(m_Left);

    Matrix4x4 desired_mat = Math::MakeLookAtMatrix(m_Position, m_Position + m_Forward, m_Up);

    // Only the hand-off to the renderer is optional; the camera's own state above and the
    // character rotation below must still update.
    if (RenderSwapContext* swap_context = TryGetSwapContext())
    {
        CameraSwapData camera_swap_data;
        camera_swap_data.m_CameraType = RenderCameraType::Game;
        camera_swap_data.m_ViewMatrix = desired_mat;
        swap_context->GetLogicSwapData().m_CameraSwapData = camera_swap_data;
    }

    Vector3 object_facing = m_Forward - m_Forward.dotProduct(Vector3::UNIT_Z) * Vector3::UNIT_Z;
    Vector3 object_left = Vector3::UNIT_Z.crossProduct(object_facing);
    Quaternion object_rotation;
    object_rotation.FromAxes(object_left, -object_facing, Vector3::UNIT_Z);
    current_character->SetRotation(object_rotation);
}

void CameraComponent::TickThirdPersonCamera(float delta_time)
{
    Level* current_level = GET_SYSTEM(WorldManager)->getCurrentActiveLevel();
    std::shared_ptr<Character> current_character = current_level->getCurrentActiveCharacter().lock();
    if (current_character == nullptr || m_CameraRes.m_Parameter == nullptr)
        return;

    ThirdPersonCameraParameter* param =
        static_cast<ThirdPersonCameraParameter*>((CameraParameter*)m_CameraRes.m_Parameter);
    InputSystem* input = GET_SYSTEM(InputSystem);

    // ---- Orbit angles -------------------------------------------------------
    // m_CursorPitch is a stored quaternion (legacy asset field). Keep using it as
    // the rotation carrier, but clamp the accumulated angle so the orbit cannot
    // flip over the pole. m_CursorYaw lives on the character rotation.
    Radian yaw_delta = input->m_CursorDeltaYaw;
    Radian pitch_delta = input->m_CursorDeltaPitch;

    Quaternion q_yaw;
    q_yaw.FromAngleAxis(yaw_delta, Vector3::UNIT_Z);
    current_character->SetRotation(q_yaw * current_character->getRotation());

    Radian current_pitch(0.0f);
    Vector3 pitch_axis = Vector3::UNIT_X;
    param->m_CursorPitch.ToAngleAxis(current_pitch, pitch_axis);
    // ToAngleAxis returns [0, 2pi); fold to signed angle around +X.
    float signed_pitch = current_pitch.valueRadians();
    if (pitch_axis.x < 0.0f) { signed_pitch = -signed_pitch; }
    if (signed_pitch > Math_PI) { signed_pitch -= Math_TWO_PI; }
    const float min_pitch = Math::DegreesToRadians(param->m_MinPitch);
    const float max_pitch = Math::DegreesToRadians(param->m_MaxPitch);
    signed_pitch = Math::Clamp(signed_pitch + pitch_delta.valueRadians(), min_pitch, max_pitch);
    param->m_CursorPitch = Quaternion::GetQuaternionFromAngleAxis(Radian(signed_pitch), Vector3::UNIT_X);

    // ---- Zoom ---------------------------------------------------------------
    float zoom = 0.0f;
    if (EnhancedInputSystem* enhanced = input->GetEnhancedInput())
    {
        zoom += enhanced->GetScrollDeltaY();
        // Two-finger pinch: use the distance change between the two lowest ids.
        if (enhanced->GetTouchCount() >= 2)
        {
            const int id_a = enhanced->GetTouchIdAt(0);
            const int id_b = enhanced->GetTouchIdAt(1);
            float ax, ay, bx, by;
            if (id_a >= 0 && id_b >= 0 &&
                enhanced->GetTouchPosition(id_a, ax, ay) && enhanced->GetTouchPosition(id_b, bx, by))
            {
                const float pinch_distance = std::hypot(bx - ax, by - ay);
                if (m_PinchDistance > 0.0f)
                {
                    // Opening the fingers (distance grows) zooms in.
                    zoom += (pinch_distance - m_PinchDistance);
                }
                m_PinchDistance = pinch_distance;
            }
        }
        else
        {
            m_PinchDistance = 0.0f;
        }
    }
    param->m_HorizontalOffset = Math::Clamp(param->m_HorizontalOffset - zoom * param->m_ZoomSpeed,
                                            param->m_MinDistance, param->m_MaxDistance);

    // ---- Desired orbit placement --------------------------------------------
    const float vertical_offset = param->m_VerticalOffset;
    const Quaternion orbit = current_character->getRotation() * param->m_CursorPitch;
    Vector3 pivot = current_character->GetPosition() + Vector3::UNIT_Z * vertical_offset;
    Vector3 boom = orbit * Vector3(0.0f, param->m_HorizontalOffset, 0.0f);
    Vector3 desired_position = pivot + boom;

    // Keep the camera out of walls: sweep a sphere from pivot toward the boom
    // tip and pull in to just before the nearest hit.
    float boom_length = boom.length();
    if (boom_length > 1e-4f && param->m_CollisionRadius > 0.0f)
    {
        Vector3 dir = boom / boom_length;
        RaycastHit hit = Physics::SphereCast(pivot, param->m_CollisionRadius, dir, boom_length, -1);
        if (hit.valid)
        {
            boom_length = std::max(param->m_MinDistance, hit.distance - param->m_CollisionRadius);
            desired_position = pivot + dir * boom_length;
        }
    }

    // ---- Smooth follow ------------------------------------------------------
    if (m_ThirdPersonInitialized && param->m_FollowSmoothing > 0.0f && delta_time > 0.0f)
    {
        const float alpha = 1.0f - std::exp(-param->m_FollowSmoothing * delta_time);
        m_Position += (desired_position - m_Position) * alpha;
    }
    else
    {
        m_Position = desired_position;
    }
    m_ThirdPersonInitialized = true;

    m_Forward = pivot - m_Position;
    if (m_Forward.squaredLength() > 1e-8f) { m_Forward.normalise(); }
    m_Up = orbit * Vector3::UNIT_Z;
    m_Left = m_Up.crossProduct(m_Forward);

    static uint32_t s_up_diag = 0;
    if (++s_up_diag >= 60)
    {
        s_up_diag = 0;
        LOG_INFO(ZCamera, "tp up=({:.2f},{:.2f},{:.2f}) fwd=({:.2f},{:.2f},{:.2f}) left=({:.2f},{:.2f},{:.2f})",
                 m_Up.x, m_Up.y, m_Up.z, m_Forward.x, m_Forward.y, m_Forward.z,
                 m_Left.x, m_Left.y, m_Left.z);
    }
    Matrix4x4 desired_mat = Math::MakeLookAtMatrix(m_Position, m_Position + m_Forward, m_Up);

    if (RenderSwapContext* swap_context = TryGetSwapContext())
    {
        CameraSwapData camera_swap_data;
        camera_swap_data.m_CameraType = RenderCameraType::Game;
        camera_swap_data.m_ViewMatrix = desired_mat;
        swap_context->GetLogicSwapData().m_CameraSwapData = camera_swap_data;
    }
}

void CameraComponent::TickFreeCamera(float delta_time)
{
    unsigned int command = GET_SYSTEM(InputSystem)->getGameCommand();
    if (command >= (unsigned int)GameCommand::invalid)
        return;

    Level* current_level = GET_SYSTEM(WorldManager)->getCurrentActiveLevel();
    std::shared_ptr<Character> current_character = current_level->getCurrentActiveCharacter().lock();
    if (current_character == nullptr)
        return;

    Quaternion q_yaw, q_pitch;

    q_yaw.FromAngleAxis(GET_SYSTEM(InputSystem)->m_CursorDeltaYaw, Vector3::UNIT_Z);
    q_pitch.FromAngleAxis(GET_SYSTEM(InputSystem)->m_CursorDeltaPitch, m_Left);

    m_Forward = q_yaw * q_pitch * m_Forward;
    m_Left = q_yaw * q_pitch * m_Left;
    m_Up = m_Forward.crossProduct(m_Left);

    bool has_move_command = ((unsigned int)GameCommand::forward | (unsigned int)GameCommand::backward |
                             (unsigned int)GameCommand::left | (unsigned int)GameCommand::right) &
                            command;
    if (has_move_command)
    {
        Vector3 move_direction = Vector3::ZERO;

        if ((unsigned int)GameCommand::forward & command)
        {
            move_direction += m_Forward;
        }

        if ((unsigned int)GameCommand::backward & command)
        {
            move_direction -= m_Forward;
        }

        if ((unsigned int)GameCommand::left & command)
        {
            move_direction += m_Left;
        }

        if ((unsigned int)GameCommand::right & command)
        {
            move_direction -= m_Left;
        }

        m_Position += move_direction * 2.0f * delta_time;
    }

    Matrix4x4 desired_mat = Math::MakeLookAtMatrix(m_Position, m_Position + m_Forward, m_Up);

    // Only the hand-off to the renderer is optional; the camera's own state above and the
    // character rotation below must still update.
    if (RenderSwapContext* swap_context = TryGetSwapContext())
    {
        CameraSwapData camera_swap_data;
        camera_swap_data.m_CameraType = RenderCameraType::Game;
        camera_swap_data.m_ViewMatrix = desired_mat;
        swap_context->GetLogicSwapData().m_CameraSwapData = camera_swap_data;
    }
}