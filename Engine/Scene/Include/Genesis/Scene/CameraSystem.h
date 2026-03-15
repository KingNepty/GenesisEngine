#pragma once

/// @file CameraSystem.h
/// @brief ECS system for camera management — active camera query.
/// @details Queries all entities with CameraComponent, finds the active one,
///          and caches a pointer to it for fast access by other systems
///          (e.g., RenderPrepSystem). Only one camera may be active at a time;
///          if multiple are active, the first one found wins.

#include <Genesis/Core/Types.h>
#include <Genesis/ECS/System.h>
#include <Genesis/Scene/Camera.h>

namespace Genesis::Scene
{

struct CameraComponent;

/// @brief ECS system that tracks the active camera entity.
///
/// Iterates all entities with CameraComponent to find the active camera.
/// Provides read-only access to the active camera for rendering systems.
///
/// This system only Reads CameraComponent — it never modifies it.
/// Camera position/orientation is modified externally by controllers
/// (FlyCamera, CameraController, etc.) before this system runs.
///
/// @note The active camera pointer is valid for the current frame only.
///       It is refreshed every Update().
class CameraSystem final : public ECS::System
{
public:
    CameraSystem();

    void Initialize() override;
    void Shutdown() override;
    void Update(f32 deltaTime, ECS::Registry& registry, ECS::CommandBuffer& commandBuffer) override;

    // ── Active Camera Access ────────────────────────────────────────────

    /// @brief Returns a pointer to the active camera, or nullptr if none.
    /// @note Valid for the current frame only. Refreshed every Update().
    [[nodiscard]] const Camera* GetActiveCamera() const { return m_activeCamera; }

    /// @brief Returns a mutable pointer to the active camera, or nullptr.
    [[nodiscard]] Camera* GetActiveCameraMutable() { return m_activeCameraMut; }

private:
    const Camera* m_activeCamera   = nullptr;   ///< Read-only active camera (current frame).
    Camera*       m_activeCameraMut = nullptr;   ///< Mutable active camera (current frame).
};

} // namespace Genesis::Scene
