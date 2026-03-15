#pragma once

/// @file FlyCamera.h
/// @brief Debug fly camera — WASD movement + mouse look.
/// @details Provides a first-person fly camera for scene navigation during
///          development. Controls:
///            - WASD: Move forward/left/back/right
///            - Q/E:  Move down/up
///            - Right mouse button: Enable mouse look (hold)
///            - Mouse movement: Yaw/pitch while right mouse held
///            - Scroll wheel: Adjust movement speed
///            - Left Shift: Sprint (2x speed)
///
///          Internally tracks yaw/pitch angles and converts to quaternion
///          orientation on the owned Camera. Updates the Camera each frame.

#include <Genesis/Core/Types.h>
#include <Genesis/Scene/Camera.h>

namespace Genesis::Platform
{
class Input;
} // namespace Genesis::Platform

namespace Genesis::Runtime
{

struct EngineContext;

/// @brief Debug fly camera controller.
///
/// Owns a Camera and modifies it based on keyboard/mouse input each frame.
/// Not an ECS system — called explicitly from the main loop variable update.
///
/// Usage:
/// @code
///   FlyCamera flyCamera;
///   flyCamera.Initialize(ctx);
///   // each frame (variable update):
///   flyCamera.Update(dt);
///   Mat4x4 vp = flyCamera.GetCamera().GetViewProjectionMatrix();
/// @endcode
class FlyCamera
{
public:
    FlyCamera() = default;
    ~FlyCamera() = default;

    FlyCamera(const FlyCamera&) = delete;
    FlyCamera& operator=(const FlyCamera&) = delete;

    /// @brief Initializes the fly camera with engine context.
    /// @param ctx Engine context for input and window access.
    void Initialize(EngineContext& ctx);

    /// @brief Shuts down the fly camera.
    void Shutdown();

    /// @brief Updates the camera based on input. Call once per frame (variable timestep).
    /// @param deltaTime Frame delta time in seconds.
    void Update(f32 deltaTime);

    // ── Camera Access ───────────────────────────────────────────────────

    /// @brief Returns a reference to the owned Camera.
    [[nodiscard]] Scene::Camera& GetCamera() { return m_camera; }

    /// @brief Returns a const reference to the owned Camera.
    [[nodiscard]] const Scene::Camera& GetCamera() const { return m_camera; }

    // ── Configuration ───────────────────────────────────────────────────

    /// @brief Sets the base movement speed in units/second.
    void SetMoveSpeed(f32 speed) { m_moveSpeed = speed; }

    /// @brief Returns the current base movement speed.
    [[nodiscard]] f32 GetMoveSpeed() const { return m_moveSpeed; }

    /// @brief Sets the mouse look sensitivity.
    void SetLookSensitivity(f32 sensitivity) { m_lookSensitivity = sensitivity; }

    /// @brief Returns the current mouse look sensitivity.
    [[nodiscard]] f32 GetLookSensitivity() const { return m_lookSensitivity; }

    /// @brief Returns true if the fly camera is initialized.
    [[nodiscard]] bool IsInitialized() const { return m_isInitialized; }

private:
    /// @brief Applies yaw/pitch rotation to the camera orientation.
    void ApplyRotation();

    Scene::Camera       m_camera;
    Platform::Input*    m_input          = nullptr;
    bool                m_isInitialized  = false;

    // ── Euler angles (radians) ──────────────────────────────────────────
    f32 m_yaw   = 0.0f;    ///< Rotation around Y axis (left/right).
    f32 m_pitch = 0.0f;    ///< Rotation around X axis (up/down).

    // ── Configuration ───────────────────────────────────────────────────
    f32 m_moveSpeed       = 5.0f;     ///< Base movement speed (units/second).
    f32 m_lookSensitivity = 0.002f;   ///< Mouse look sensitivity (radians/pixel).
    f32 m_sprintMultiplier = 2.5f;    ///< Speed multiplier when sprinting.
    f32 m_scrollSpeedStep  = 1.0f;    ///< Speed change per scroll tick.
    f32 m_minSpeed         = 0.5f;    ///< Minimum movement speed.
    f32 m_maxSpeed         = 100.0f;  ///< Maximum movement speed.

    // ── Pitch clamping ──────────────────────────────────────────────────
    static constexpr f32 kMaxPitch =  1.5533f;  ///< ~89° in radians.
    static constexpr f32 kMinPitch = -1.5533f;  ///< ~-89° in radians.
};

} // namespace Genesis::Runtime
