#pragma once

/// @file CameraComponent.h
/// @brief ECS component for camera entities.
/// @details Wraps a Camera data type with an active flag. Entities with
///          CameraComponent represent viewpoints in the scene. Only one
///          camera should be active at a time — the CameraSystem enforces this.

#include <Genesis/Scene/Camera.h>

namespace Genesis::Scene
{

/// @brief ECS component marking an entity as a camera.
///
/// Stores the full Camera data (position, orientation, projection params)
/// and an active flag. The CameraSystem queries all CameraComponent entities
/// and tracks the active one for rendering.
///
/// Usage:
/// @code
///   Entity camEntity = registry.CreateEntity();
///   auto& cam = registry.AddComponent<CameraComponent>(camEntity);
///   cam.isActive = true;
///   cam.camera.position = Vec3(0.0f, 2.0f, 5.0f);
///   cam.camera.fovY = glm::radians(60.0f);
/// @endcode
struct CameraComponent
{
    Camera camera;            ///< Camera data (transform + projection).
    bool   isActive = false;  ///< True if this is the active rendering camera.
};

} // namespace Genesis::Scene
