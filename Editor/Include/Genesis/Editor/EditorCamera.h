#pragma once

/// @file EditorCamera.h
/// @brief Editor camera with orbit and fly modes.

#include <Genesis/Core/Types.h>
#include <Genesis/Scene/Camera.h>

namespace Genesis::Platform { class Input; }

namespace Genesis::Runtime { struct EngineContext; }

namespace Genesis::Editor
{

/// @brief Camera mode for editor navigation.
enum class CameraMode : u8
{
    Fly,        ///< FPS-style: arrow-key movement + right-mouse look.
    Orbit,      ///< Orbit around a focus point: middle-mouse drag.
};

/// @brief Editor camera with fly and orbit navigation modes.
///
/// Independent from the game camera. Controlled via mouse and keyboard
/// input when the viewport is focused/hovered.
class EditorCamera
{
public:
    EditorCamera() = default;
    ~EditorCamera() = default;

    EditorCamera(const EditorCamera&) = delete;
    EditorCamera& operator=(const EditorCamera&) = delete;

    /// @brief Initializes the editor camera with engine context.
    void Initialize(Runtime::EngineContext& ctx);

    /// @brief Shuts down the editor camera.
    void Shutdown();

    /// @brief Updates camera from input. Call once per frame.
    /// @param deltaTime Frame delta time in seconds.
    /// @param viewportMouseOwned Whether the mouse is over the viewport image or a viewport mouse drag is held.
    /// @param viewportFocused Whether the viewport panel is focused.
    /// @param allowKeyboardInput Whether camera keyboard movement is currently allowed.
    void Update(f32 deltaTime, bool viewportMouseOwned, bool viewportFocused, bool allowKeyboardInput);

    /// @brief Returns a reference to the underlying camera.
    [[nodiscard]] Scene::Camera& GetCamera() { return m_camera; }
    [[nodiscard]] const Scene::Camera& GetCamera() const { return m_camera; }

    /// @brief Sets the camera mode.
    void SetMode(CameraMode mode) { m_mode = mode; }
    [[nodiscard]] CameraMode GetMode() const { return m_mode; }

    /// @brief Sets the orbit focus point.
    void SetFocusPoint(const Vec3& point) { m_focusPoint = point; }
    [[nodiscard]] const Vec3& GetFocusPoint() const { return m_focusPoint; }

    /// @brief Frames the camera to look at a given point from a distance.
    void FocusOn(const Vec3& target, f32 distance, bool instant = false);

    /// @brief Frames the camera using an explicit orbit yaw/pitch.
    void FocusOn(const Vec3& target, f32 distance, f32 yaw, f32 pitch, bool instant = false);

    void SetMoveSpeed(f32 speed) { m_moveSpeed = speed; }
    [[nodiscard]] f32 GetMoveSpeed() const { return m_moveSpeed; }

    void SetLookSensitivity(f32 sens) { m_lookSensitivity = sens; }
    [[nodiscard]] f32 GetLookSensitivity() const { return m_lookSensitivity; }

    void SetYawPitch(f32 yaw, f32 pitch);
    [[nodiscard]] f32 GetYaw() const { return m_yaw; }
    [[nodiscard]] f32 GetPitch() const { return m_pitch; }

    void SetOrbitDistance(f32 distance);
    [[nodiscard]] f32 GetOrbitDistance() const { return m_orbitDistance; }

    [[nodiscard]] bool IsInitialized() const { return m_isInitialized; }

private:
    void UpdateFlyMode(f32 dt, bool allowKeyboardInput, bool allowMouseInput, bool allowScrollInput);
    void UpdateOrbitMode(f32 dt, bool allowMouseInput, bool allowScrollInput);
    void UpdateFocusTransition(f32 dt);
    void CancelFocusTransition();
    void ApplyFocusPose(const Vec3& target, f32 distance, f32 yaw, f32 pitch);
    [[nodiscard]] Vec3 ComputeOrbitOffset(f32 distance, f32 yaw, f32 pitch) const;
    void SyncOrbitAnglesFromFocus();
    void SyncLookAnglesFromCamera();
    [[nodiscard]] f32 ComputePanSpeed(f32 referenceDistance) const;
    [[nodiscard]] f32 ComputeZoomStep(f32 referenceDistance) const;

    Scene::Camera    m_camera;
    Platform::Input* m_input           = nullptr;
    bool             m_isInitialized   = false;

    CameraMode m_mode = CameraMode::Fly;
    Vec3       m_focusPoint     = Vec3::Zero();
    f32        m_orbitDistance   = 10.0f;
    f32        m_yaw            = 0.0f;
    f32        m_pitch          = 0.0f;

    f32 m_moveSpeed        = 5.0f;
    f32 m_lookSensitivity  = 0.002f;
    f32 m_sprintMultiplier = 2.5f;
    f32 m_scrollSpeedStep  = 1.0f;
    f32 m_minSpeed         = 0.5f;
    f32 m_maxSpeed         = 100.0f;
    f32 m_focusTransitionDuration = 0.28f;

    bool m_focusTransitionActive = false;
    bool m_mouseNavigationActive = false;
    f32  m_focusTransitionElapsed = 0.0f;
    Vec3 m_focusTransitionStartPoint = Vec3::Zero();
    Vec3 m_focusTransitionTargetPoint = Vec3::Zero();
    Vec3 m_focusTransitionStartPosition = Vec3::Zero();
    Vec3 m_focusTransitionTargetPosition = Vec3::Zero();
    f32  m_focusTransitionStartDistance = 10.0f;
    f32  m_focusTransitionTargetDistance = 10.0f;

    static constexpr f32 kMaxPitch =  1.5533f;
    static constexpr f32 kMinPitch = -1.5533f;
};

} // namespace Genesis::Editor
