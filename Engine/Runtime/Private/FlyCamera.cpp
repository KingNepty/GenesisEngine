/// @file FlyCamera.cpp
/// @brief Implementation of FlyCamera — debug WASD + mouse look camera.

#include <Genesis/Runtime/FlyCamera.h>
#include <Genesis/Runtime/EngineContext.h>

#include <Genesis/Core/Log/Log.h>
#include <Genesis/Core/Math/MathCommon.h>
#include <Genesis/Platform/Platform.h>
#include <Genesis/Platform/Window.h>
#include <Genesis/Platform/Input.h>

#include <cmath>

namespace Genesis::Runtime
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Core;
} // anonymous namespace

void FlyCamera::Initialize(EngineContext& ctx)
{
    GEN_ASSERT(ctx.platform != nullptr, "FlyCamera: platform is null");

    m_input = &ctx.platform->GetInput();

    // Set default camera position and orientation.
    m_camera.position    = Vec3(0.0f, 1.0f, 5.0f);
    m_camera.fovY        = 1.0472f;   // 60° in radians
    m_camera.nearPlane   = 0.1f;
    m_camera.farPlane    = 20000.0f;

    // Update aspect ratio from current window dimensions.
    u32 fbW = ctx.platform->GetWindow().FramebufferWidth();
    u32 fbH = ctx.platform->GetWindow().FramebufferHeight();
    m_camera.SetAspectRatio(fbW, fbH);

    m_yaw   = 0.0f;
    m_pitch = 0.0f;
    ApplyRotation();

    m_isInitialized = true;

    GEN_LOG_INFO(kLogCategory, "[FlyCamera] Initialized (pos=%.1f,%.1f,%.1f speed=%.1f)",
                 m_camera.position.x, m_camera.position.y, m_camera.position.z,
                 m_moveSpeed);
}

void FlyCamera::Shutdown()
{
    m_input = nullptr;
    m_isInitialized = false;
    GEN_LOG_INFO(kLogCategory, "[FlyCamera] Shutdown");
}

void FlyCamera::Update(f32 deltaTime)
{
    if (!m_isInitialized || m_input == nullptr)
    {
        return;
    }

    using Genesis::Platform::Key;
    using Genesis::Platform::MouseButton;

    // ── Scroll wheel adjusts speed ──────────────────────────────────────
    f64 scrollY = m_input->ScrollDeltaY();
    if (scrollY != 0.0)
    {
        m_moveSpeed += static_cast<f32>(scrollY) * m_scrollSpeedStep;
        m_moveSpeed = Genesis::Clamp(m_moveSpeed, m_minSpeed, m_maxSpeed);
    }

    // ── Mouse look (right mouse button held) ────────────────────────────
    bool rightMouseDown = m_input->IsMouseButtonDown(MouseButton::Right);
    if (rightMouseDown)
    {
        f64 dx = m_input->MouseDeltaX();
        f64 dy = m_input->MouseDeltaY();

        m_yaw   -= static_cast<f32>(dx) * m_lookSensitivity;
        m_pitch -= static_cast<f32>(dy) * m_lookSensitivity;

        // Clamp pitch to prevent flipping.
        m_pitch = Genesis::Clamp(m_pitch, kMinPitch, kMaxPitch);

        ApplyRotation();
    }

    // ── Keyboard movement ───────────────────────────────────────────────
    f32 speed = m_moveSpeed;
    if (m_input->IsKeyDown(Key::LeftShift))
    {
        speed *= m_sprintMultiplier;
    }

    Vec3 moveDir = Vec3::Zero();

    // Forward / backward (W/S)
    if (m_input->IsKeyDown(Key::W)) { moveDir = moveDir + m_camera.Forward(); }
    if (m_input->IsKeyDown(Key::S)) { moveDir = moveDir - m_camera.Forward(); }

    // Left / right strafe (A/D)
    if (m_input->IsKeyDown(Key::A)) { moveDir = moveDir - m_camera.Right(); }
    if (m_input->IsKeyDown(Key::D)) { moveDir = moveDir + m_camera.Right(); }

    // Up / down (E/Q)
    if (m_input->IsKeyDown(Key::E)) { moveDir = moveDir + Vec3::Up(); }
    if (m_input->IsKeyDown(Key::Q)) { moveDir = moveDir - Vec3::Up(); }

    // Normalize and apply speed.
    if (moveDir.LengthSquared() > kEpsilon)
    {
        moveDir = moveDir.NormalizedSafe();
        m_camera.position = m_camera.position + moveDir * speed * deltaTime;
    }
}

void FlyCamera::ApplyRotation()
{
    // Build orientation from yaw (Y axis) and pitch (X axis).
    // Order: yaw first, then pitch (standard FPS camera).
    Quat yawQuat   = Quat::FromAxisAngle(Vec3::Up(), m_yaw);
    Quat pitchQuat = Quat::FromAxisAngle(Vec3::Right(), m_pitch);
    m_camera.orientation = yawQuat * pitchQuat;
}

} // namespace Genesis::Runtime
