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
                          bool viewportHovered,
                          bool viewportFocused,
                          bool allowKeyboardInput)
{
    if (!m_isInitialized || m_input == nullptr)
    {
        return;
    }

    if (!viewportHovered && !viewportFocused)
    {
        return;
    }

    switch (m_mode)
    {
    case CameraMode::Fly:
        UpdateFlyMode(deltaTime, allowKeyboardInput);
        break;
    case CameraMode::Orbit:
        UpdateOrbitMode(deltaTime);
        break;
    }
}

void EditorCamera::UpdateFlyMode(f32 dt, bool allowKeyboardInput)
{
    using Genesis::Platform::Key;
    using Genesis::Platform::MouseButton;

    // Scroll wheel adjusts move speed.
    f64 scrollY = m_input->ScrollDeltaY();
    if (scrollY != 0.0)
    {
        m_moveSpeed += static_cast<f32>(scrollY) * m_scrollSpeedStep;
        m_moveSpeed = Genesis::Clamp(m_moveSpeed, m_minSpeed, m_maxSpeed);
    }

    // Mouse look (right mouse button held).
    bool rightMouseDown = m_input->IsMouseButtonDown(MouseButton::Right);
    if (rightMouseDown)
    {
        f64 dx = m_input->MouseDeltaX();
        f64 dy = m_input->MouseDeltaY();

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
        moveDir = moveDir.NormalizedSafe();
        m_camera.position = m_camera.position + moveDir * speed * dt;
    }
}

void EditorCamera::UpdateOrbitMode(f32 dt)
{
    (void)dt;

    using Genesis::Platform::Key;
    using Genesis::Platform::MouseButton;

    // Scroll wheel adjusts orbit distance.
    f64 scrollY = m_input->ScrollDeltaY();
    if (scrollY != 0.0)
    {
        m_orbitDistance -= static_cast<f32>(scrollY) * m_scrollSpeedStep;
        m_orbitDistance = Genesis::Clamp(m_orbitDistance, 0.5f, 500.0f);
    }

    bool middleMouseDown = m_input->IsMouseButtonDown(MouseButton::Middle);
    bool altHeld = m_input->IsPhysicalKeyDown(Key::LeftAlt) || m_input->IsPhysicalKeyDown(Key::RightAlt);

    if (middleMouseDown && altHeld)
    {
        // Alt + middle mouse: pan the focus point.
        f64 dx = m_input->MouseDeltaX();
        f64 dy = m_input->MouseDeltaY();

        f32 panSpeed = m_orbitDistance * 0.002f;
        Vec3 right = m_camera.Right();
        Vec3 up    = m_camera.Up();

        m_focusPoint = m_focusPoint - right * static_cast<f32>(dx) * panSpeed;
        m_focusPoint = m_focusPoint + up    * static_cast<f32>(dy) * panSpeed;
    }
    else if (middleMouseDown)
    {
        // Middle mouse drag: orbit around focus point.
        f64 dx = m_input->MouseDeltaX();
        f64 dy = m_input->MouseDeltaY();

        m_yaw   -= static_cast<f32>(dx) * m_lookSensitivity;
        m_pitch -= static_cast<f32>(dy) * m_lookSensitivity;
        m_pitch  = Genesis::Clamp(m_pitch, kMinPitch, kMaxPitch);
    }

    // Recompute camera position from spherical coordinates around focus point.
    f32 cosP = std::cos(m_pitch);
    f32 sinP = std::sin(m_pitch);
    f32 cosY = std::cos(m_yaw);
    f32 sinY = std::sin(m_yaw);

    Vec3 offset(sinY * cosP * m_orbitDistance,
                sinP * m_orbitDistance,
                cosY * cosP * m_orbitDistance);

    m_camera.position = m_focusPoint + offset;
    m_camera.LookAt(m_focusPoint);
}

void EditorCamera::FocusOn(const Vec3& target, f32 distance)
{
    m_focusPoint    = target;
    m_orbitDistance  = distance;

    // Position the camera at the current yaw/pitch from the target.
    f32 cosP = std::cos(m_pitch);
    f32 sinP = std::sin(m_pitch);
    f32 cosY = std::cos(m_yaw);
    f32 sinY = std::sin(m_yaw);

    Vec3 offset(sinY * cosP * m_orbitDistance,
                sinP * m_orbitDistance,
                cosY * cosP * m_orbitDistance);

    m_camera.position = m_focusPoint + offset;
    m_camera.LookAt(m_focusPoint);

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
