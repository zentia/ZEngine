#pragma once
#include "Runtime/BaseClasses/Object.h"
#include "Runtime/BaseClasses/PPtr.h"
#include "Runtime/Core/Math/Quaternion.h"
#include "Runtime/Core/Serialize/SerializeUtility.h"
#include "Camera.generated.h"

ZCLASS()
class CameraParameter : public Object
{
    ZGENERATED_BODY(CameraParameter)

public:
    ZPROPERTY(Name="m_fov")
    float m_Fov {50.f};

    virtual ~CameraParameter() {}
};

ZCLASS()
class FirstPersonCameraParameter : public CameraParameter
{
    ZGENERATED_BODY(FirstPersonCameraParameter)

public:
    ZPROPERTY(Name="m_vertical_offset")
    float m_VerticalOffset {0.6f};
};

ZCLASS()
class ThirdPersonCameraParameter : public CameraParameter
{
    ZGENERATED_BODY(ThirdPersonCameraParameter)

public:
    ZPROPERTY(Name="m_horizontal_offset")
    float m_HorizontalOffset {3.f};
    ZPROPERTY(Name="m_vertical_offset")
    float m_VerticalOffset {2.5f};
    ZPROPERTY(Name="m_cursor_pitch")
    Quaternion m_CursorPitch;
    ZPROPERTY(Name="m_cursor_yaw")
    Quaternion m_CursorYaw;

    // --- Third-person orbit / collision tuning (appended, so legacy .zasset
    // payloads that lack these fields keep their defaults) -------------------
    // m_HorizontalOffset is the orbit distance; the two bounds below are for zoom.
    ZPROPERTY(Name="m_min_distance")
    float m_MinDistance {1.0f};
    ZPROPERTY(Name="m_max_distance")
    float m_MaxDistance {12.0f};
    /// Pitch clamp in degrees, measured from horizontal.
    ZPROPERTY(Name="m_min_pitch")
    float m_MinPitch {-30.0f};
    ZPROPERTY(Name="m_max_pitch")
    float m_MaxPitch {45.0f};
    /// Exponential follow damping. 0 = snap (legacy behaviour).
    ZPROPERTY(Name="m_follow_smoothing")
    float m_FollowSmoothing {12.0f};
    /// Radius of the sphere swept from the pivot toward the camera.
    /// 0 disables the sweep: on the smoke scene the cast hits the surrounding
    /// building and pulls the boom into the wall, so the character is hidden
    /// behind architecture instead of being framed by the orbit.
    ZPROPERTY(Name="m_collision_radius")
    float m_CollisionRadius {0.0f};
    ZPROPERTY(Name="m_zoom_speed")
    float m_ZoomSpeed {0.01f};
};

ZCLASS()
class FreeCameraParameter : public CameraParameter
{
    ZGENERATED_BODY(FreeCameraParameter)

public:
    ZPROPERTY(Name="m_speed")
    float m_Speed {1.f};
};

class CameraComponentRes
{
public:
    DECLARE_SERIALIZE(CameraComponentRes)

    PPtr<CameraParameter> m_Parameter;

    CameraComponentRes() = default;

    ~CameraComponentRes();
};

template<typename TransferFunction>
void CameraComponentRes::Transfer(TransferFunction& transfer)
{
    transfer.Transfer(m_Parameter, "parameter");
}