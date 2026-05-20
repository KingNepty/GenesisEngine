/// @file EditorCamera.cpp
/// @brief Editor camera implementation — fly and orbit navigation modes.

#include <Genesis/Editor/EditorCamera.h>
#include <Genesis/Runtime/EngineContext.h>
#include <Genesis/Platform/Platform.h>
#include <Genesis/Platform/Input.h>
#include <Genesis/Platform/Window.h>
#include <Genesis/Core/Math/MathCommon.h>
#include <Genesis/Core/Log/Log.h>
#include <Genesis/Core/Assert.h>

#include <cmath>

namespace Genesis::Editor
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Editor;
static constexpr f32 kMinFlyReferenceDistance = 1.0f;
static constexpr f32 kMaxFlyReferenceDistance = 50.0f;
static constexpr f32 kPanSensitivityMultiplier = 1.25f;
static constexpr f32 kZoomSensitivityMultiplier = 48.0f;

[[nodiscard]] static bool HasMouseMotion(f64 dx, f64 dy)
{
    return std::fabs(dx) > static_cast<f64>(kEpsilon) || std::fabs(dy) > static_cast<f64>(kEpsilon);
}
} // anonymous namespace

void EditorCamera::Initialize(Runtime::EngineContext& ctx)
{
    GEN_ASSERT(ctx.platform != nullptr, "EditorCamera: platform is null");

    m_input = &ctx.platform->GetInput();

    m_camera.position  = Vec3(0.0f, 2.5f, 6.0f);
    m_camera.fovY      = 1.0472f;   // ~60 degrees
    m_camera.nearPlane = 0.1f;
    m_camera.farPlane  = 1000.0f;

    u32 fbW = ctx.platform->GetWindow().FramebufferWidth();
    u32 fbH = ctx.platform->GetWindow().FramebufferHeight();
    m_camera.SetAspectRatio(fbW, fbH);

    m_yaw   = 0.0f;
    m_pitch = 0.0f;

    Quat yawQuat   = Quat::FromAxisAngle(Vec3::Up(), m_yaw);
    Quat pitchQuat = Quat::FromAxisAngle(Vec3::Right(), m_pitch);
    m_camera.orientation = yawQuat * pitchQuat;

    m_isInitialized = true;

    GEN_LOG_INFO(kLogCategory,
                 "[EditorCamera] Initialized (pos=%.1f,%.1f,%.1f mode=%s)",
                 m_camera.position.x, m_camera.position.y, m_camera.position.z,
                 m_mode == CameraMode::Fly ? "Fly" : "Orbit");
}

void EditorCamera::Shutdown()
{
    m_input = nullptr;
    m_isInitialized = false;
    GEN_LOG_INFO(kLogCategory, "[EditorCamera] Shutdown");
}

void EditorCamera::Update(f32 deltaTime,
                          bool viewportMouseOwned,
                          bool viewportFocused,
                          bool allowKeyboardInput)
{
    if (!m_isInitialized || m_input == nullptr)
    {
        return;
    }

    using Genesis::Platform::MouseButton;

    const bool rightMouseDown = m_input->IsMouseButtonDown(MouseButton::Right);
    const bool middleMouseDown = m_input->IsMouseButtonDown(MouseButton::Middle);
    if (viewportMouseOwned && (rightMouseDown || middleMouseDown))
    {
        m_mouseNavigationActive = true;
    }
    else if (!rightMouseDown && !middleMouseDown)
    {
        m_mouseNavigationActive = false;
    }

    const bool allowMouseInput = viewportMouseOwned || m_mouseNavigationActive;
    const bool allowScrollInput = viewportMouseOwned;

    if (!allowMouseInput && !viewportFocused)
    {
        return;
    }

    switch (m_mode)
    {
    case CameraMode::Fly:
        UpdateFlyMode(deltaTime, allowKeyboardInput, allowMouseInput, allowScrollInput);
        break;
    case CameraMode::Orbit:
        UpdateOrbitMode(deltaTime, allowMouseInput, allowScrollInput);
        break;
    }

    UpdateFocusTransition(deltaTime);
}

void EditorCamera::UpdateFlyMode(f32 dt, bool allowKeyboardInput, bool allowMouseInput, bool allowScrollInput)
{
    using Genesis::Platform::Key;
    using Genesis::Platform::MouseButton;

    const f32 flyReferenceDistance = Genesis::Clamp(
        m_camera.position.Distance(m_focusPoint),
        kMinFlyReferenceDistance,
        kMaxFlyReferenceDistance);

    // Scroll wheel zooms forward/backward in fly mode.
    f64 scrollY = m_input->ScrollDeltaY();
    if (allowScrollInput && scrollY != 0.0)
    {
        CancelFocusTransition();
        m_camera.position = m_camera.position
            + m_camera.Forward() * (static_cast<f32>(scrollY) * ComputeZoomStep(flyReferenceDistance));
    }

    bool middleMouseDown = m_input->IsMouseButtonDown(MouseButton::Middle);

    if (allowMouseInput && middleMouseDown)
    {
        const f64 dx = m_input->MouseDeltaX();
        const f64 dy = m_input->MouseDeltaY();
        if (HasMouseMotion(dx, dy))
        {
            CancelFocusTransition();

            const f32 panSpeed = ComputePanSpeed(flyReferenceDistance);
            const Vec3 panDelta = (-m_camera.Right() * static_cast<f32>(dx) * panSpeed)
                + (m_camera.Up() * static_cast<f32>(dy) * panSpeed);
            m_camera.position = m_camera.position + panDelta;
            m_focusPoint = m_focusPoint + panDelta;
        }
    }

    // Mouse look (right mouse button held).
    bool rightMouseDown = m_input->IsMouseButtonDown(MouseButton::Right);
    if (allowMouseInput && rightMouseDown && !middleMouseDown)
    {
        f64 dx = m_input->MouseDeltaX();
        f64 dy = m_input->MouseDeltaY();

        if (HasMouseMotion(dx, dy))
        {
            CancelFocusTransition();
            SyncLookAnglesFromCamera();
        }

        m_yaw   -= static_cast<f32>(dx) * m_lookSensitivity;
        m_pitch -= static_cast<f32>(dy) * m_lookSensitivity;
        m_pitch  = Genesis::Clamp(m_pitch, kMinPitch, kMaxPitch);

        Quat yawQuat   = Quat::FromAxisAngle(Vec3::Up(), m_yaw);
        Quat pitchQuat = Quat::FromAxisAngle(Vec3::Right(), m_pitch);
        m_camera.orientation = yawQuat * pitchQuat;
    }

    // Keyboard movement.
    f32 speed = m_moveSpeed;
    if (m_input->IsPhysicalKeyDown(Key::LeftShift) || m_input->IsPhysicalKeyDown(Key::RightShift))
    {
        speed *= m_sprintMultiplier;
    }

    Vec3 moveDir = Vec3::Zero();

    if (allowKeyboardInput)
    {
        if (m_input->IsPhysicalKeyDown(Key::Up)) { moveDir = moveDir + m_camera.Forward(); }
        if (m_input->IsPhysicalKeyDown(Key::Down)) { moveDir = moveDir - m_camera.Forward(); }
        if (m_input->IsPhysicalKeyDown(Key::Left)) { moveDir = moveDir - m_camera.Right(); }
        if (m_input->IsPhysicalKeyDown(Key::Right)) { moveDir = moveDir + m_camera.Right(); }
        if (m_input->IsPhysicalKeyDown(Key::PageUp)) { moveDir = moveDir + Vec3::Up(); }
        if (m_input->IsPhysicalKeyDown(Key::PageDown)) { moveDir = moveDir - Vec3::Up(); }
    }

    if (moveDir.LengthSquared() > kEpsilon)
    {
        CancelFocusTransition();
        moveDir = moveDir.NormalizedSafe();
        m_camera.position = m_camera.position + moveDir * speed * dt;
    }
}

void EditorCamera::UpdateOrbitMode(f32 dt, bool allowMouseInput, bool allowScrollInput)
{
    (void)dt;

    using Genesis::Platform::Key;
    using Genesis::Platform::MouseButton;

    // Scroll wheel adjusts orbit distance.
    f64 scrollY = m_input->ScrollDeltaY();
    if (allowScrollInput && scrollY != 0.0)
    {
        m_orbitDistance -= static_cast<f32>(scrollY) * m_scrollSpeedStep;
        m_orbitDistance = Genesis::Clamp(m_orbitDistance, 0.5f, 500.0f);
    }

    bool middleMouseDown = m_input->IsMouseButtonDown(MouseButton::Middle);
    bool altHeld = m_input->IsPhysicalKeyDown(Key::LeftAlt) || m_input->IsPhysicalKeyDown(Key::RightAlt);

    if (allowMouseInput && middleMouseDown && altHeld)
    {
        // Alt + middle mouse: orbit around focus point.
        f64 dx = m_input->MouseDeltaX();
        f64 dy = m_input->MouseDeltaY();

        if (HasMouseMotion(dx, dy))
        {
            CancelFocusTransition();
            SyncLookAnglesFromCamera();
        }

        m_yaw   -= static_cast<f32>(dx) * m_lookSensitivity;
        m_pitch -= static_cast<f32>(dy) * m_lookSensitivity;
        m_pitch  = Genesis::Clamp(m_pitch, kMinPitch, kMaxPitch);
    }
    else if (allowMouseInput && middleMouseDown)
    {
        // Middle mouse drag: pan in the camera plane.
        f64 dx = m_input->MouseDeltaX();
        f64 dy = m_input->MouseDeltaY();

        if (HasMouseMotion(dx, dy))
        {
            CancelFocusTransition();
        }

        f32 panSpeed = ComputePanSpeed(m_orbitDistance);
        Vec3 right = m_camera.Right();
        Vec3 up    = m_camera.Up();

        m_focusPoint = m_focusPoint - right * static_cast<f32>(dx) * panSpeed;
        m_focusPoint = m_focusPoint + up    * static_cast<f32>(dy) * panSpeed;
    }

    // Recompute camera position from spherical coordinates around focus point.
    m_camera.position = m_focusPoint + ComputeOrbitOffset(m_orbitDistance, m_yaw, m_pitch);
    m_camera.LookAt(m_focusPoint);
}

void EditorCamera::UpdateFocusTransition(f32 dt)
{
    if (!m_focusTransitionActive)
    {
        return;
    }

    m_focusTransitionElapsed += Genesis::Max(dt, 0.0f);
    const f32 duration = Genesis::Max(m_focusTransitionDuration, 0.001f);
    const f32 alpha = Genesis::Clamp(m_focusTransitionElapsed / duration, 0.0f, 1.0f);
    const f32 easedAlpha = Genesis::SmoothStep(alpha);

    m_focusPoint = Vec3::Lerp(m_focusTransitionStartPoint, m_focusTransitionTargetPoint, easedAlpha);
    m_orbitDistance = Genesis::Lerp(m_focusTransitionStartDistance, m_focusTransitionTargetDistance, easedAlpha);
    m_camera.position = Vec3::Lerp(m_focusTransitionStartPosition, m_focusTransitionTargetPosition, easedAlpha);
    m_camera.LookAt(m_focusPoint);
    if (m_mode == CameraMode::Orbit)
    {
        SyncOrbitAnglesFromFocus();
    }
    else
    {
        SyncLookAnglesFromCamera();
    }

    if (alpha >= 1.0f)
    {
        m_focusTransitionActive = false;
        m_focusTransitionElapsed = 0.0f;
        m_focusPoint = m_focusTransitionTargetPoint;
        m_orbitDistance = m_focusTransitionTargetDistance;
        m_camera.position = m_focusTransitionTargetPosition;
        m_camera.LookAt(m_focusPoint);

        if (m_mode == CameraMode::Orbit)
        {
            SyncOrbitAnglesFromFocus();
        }
        else
        {
            SyncLookAnglesFromCamera();
        }
    }
}

void EditorCamera::CancelFocusTransition()
{
    m_focusTransitionActive = false;
    m_focusTransitionElapsed = 0.0f;
}

Vec3 EditorCamera::ComputeOrbitOffset(f32 distance, f32 yaw, f32 pitch) const
{
    const f32 cosP = std::cos(pitch);
    const f32 sinP = std::sin(pitch);
    const f32 cosY = std::cos(yaw);
    const f32 sinY = std::sin(yaw);

    return Vec3(sinY * cosP * distance,
                sinP * distance,
                cosY * cosP * distance);
}

f32 EditorCamera::ComputePanSpeed(f32 referenceDistance) const
{
    const f32 distance = Genesis::Max(referenceDistance, 0.0f);
    return Genesis::Max(distance * Genesis::Max(m_lookSensitivity, 0.0001f) * kPanSensitivityMultiplier, 0.01f);
}

f32 EditorCamera::ComputeZoomStep(f32 referenceDistance) const
{
    const f32 distance = Genesis::Max(referenceDistance, kMinFlyReferenceDistance);
    return Genesis::Max(distance * Genesis::Max(m_lookSensitivity, 0.0001f) * kZoomSensitivityMultiplier * m_scrollSpeedStep, 0.1f);
}

void EditorCamera::ApplyFocusPose(const Vec3& target, f32 distance, f32 yaw, f32 pitch)
{
    m_focusPoint = target;
    m_orbitDistance = Genesis::Clamp(distance, 0.5f, 500.0f);
    m_yaw = yaw;
    m_pitch = Genesis::Clamp(pitch, kMinPitch, kMaxPitch);
    m_camera.position = m_focusPoint + ComputeOrbitOffset(m_orbitDistance, m_yaw, m_pitch);
    m_camera.LookAt(m_focusPoint);

    if (m_mode == CameraMode::Orbit)
    {
        SyncOrbitAnglesFromFocus();
    }
    else
    {
        SyncLookAnglesFromCamera();
    }
}

void EditorCamera::SyncOrbitAnglesFromFocus()
{
    const Vec3 offset = m_camera.position - m_focusPoint;
    const f32 distance = offset.Length();
    if (distance <= kEpsilon)
    {
        return;
    }

    m_yaw = std::atan2(offset.x, offset.z);
    m_pitch = Genesis::Clamp(std::asin(Genesis::Clamp(offset.y / distance, -1.0f, 1.0f)), kMinPitch, kMaxPitch);
}

void EditorCamera::SyncLookAnglesFromCamera()
{
    const Vec3 forward = m_camera.Forward().NormalizedSafe();
    if (forward.LengthSquared() <= kEpsilon)
    {
        return;
    }

    m_yaw = std::atan2(-forward.x, -forward.z);
    m_pitch = Genesis::Clamp(std::asin(Genesis::Clamp(forward.y, -1.0f, 1.0f)), kMinPitch, kMaxPitch);
}

void EditorCamera::FocusOn(const Vec3& target, f32 distance, bool instant)
{
    FocusOn(target, distance, m_yaw, m_pitch, instant);
}

void EditorCamera::FocusOn(const Vec3& target, f32 distance, f32 yaw, f32 pitch, bool instant)
{
    const f32 clampedDistance = Genesis::Clamp(distance, 0.5f, 500.0f);
    const f32 clampedPitch = Genesis::Clamp(pitch, kMinPitch, kMaxPitch);
    const Vec3 targetPosition = target + ComputeOrbitOffset(clampedDistance, yaw, clampedPitch);

    if (instant || !m_isInitialized)
    {
        CancelFocusTransition();
        ApplyFocusPose(target, clampedDistance, yaw, clampedPitch);
    }
    else
    {
        m_focusTransitionActive = true;
        m_focusTransitionElapsed = 0.0f;
        m_focusTransitionStartPoint = m_focusPoint;
        m_focusTransitionTargetPoint = target;
        m_focusTransitionStartPosition = m_camera.position;
        m_focusTransitionTargetPosition = targetPosition;
        m_focusTransitionStartDistance = Genesis::Clamp(m_orbitDistance, 0.5f, 500.0f);
        m_focusTransitionTargetDistance = clampedDistance;
    }

    GEN_LOG_INFO(kLogCategory,
                 "[EditorCamera] FocusOn (%.1f,%.1f,%.1f) dist=%.1f",
                 target.x, target.y, target.z, distance);
}

void EditorCamera::SetYawPitch(f32 yaw, f32 pitch)
{
    m_yaw = yaw;
    m_pitch = Genesis::Clamp(pitch, kMinPitch, kMaxPitch);

    Quat yawQuat = Quat::FromAxisAngle(Vec3::Up(), m_yaw);
    Quat pitchQuat = Quat::FromAxisAngle(Vec3::Right(), m_pitch);
    m_camera.orientation = yawQuat * pitchQuat;
}

void EditorCamera::SetOrbitDistance(f32 distance)
{
    m_orbitDistance = Genesis::Clamp(distance, 0.5f, 500.0f);
}

} // namespace Genesis::Editor
