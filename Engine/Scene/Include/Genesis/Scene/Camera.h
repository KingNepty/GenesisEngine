#pragma once

/// @file Camera.h
/// @brief Camera data type — projection, view matrix, frustum extraction.
/// @details Pure data type representing a camera in 3D space. Stores position,
///          orientation, and projection parameters. Computes view/projection
///          matrices and frustum on demand. Does NOT store computed matrices —
///          they are derived each query to avoid stale data.
///
///          Supports both perspective and orthographic projection modes.
///          Uses right-handed coordinate system with Vulkan depth [0,1] and Y-flip.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/Vec3.h>
#include <Genesis/Core/Math/Quat.h>
#include <Genesis/Core/Math/Mat4x4.h>
#include <Genesis/Core/Math/Frustum.h>

namespace Genesis::Scene
{

/// @brief Projection mode for the camera.
enum class ProjectionMode : u8
{
    Perspective,     ///< Standard perspective projection (fovY + aspect).
    Orthographic     ///< Orthographic projection (orthoSize + aspect).
};

/// @brief Camera data type — position, orientation, projection parameters.
///
/// Computes view and projection matrices on demand. The view matrix is
/// derived from position and orientation. The projection matrix is derived
/// from fovY/orthoSize, aspect ratio, and near/far planes.
///
/// Coordinate system: right-handed (Y-up, -Z forward).
/// Projection: Vulkan clip space (depth [0,1], Y-flipped).
///
/// Usage:
/// @code
///   Camera cam;
///   cam.position = Vec3(0.0f, 2.0f, 5.0f);
///   cam.fovY = glm::radians(60.0f);
///   cam.aspectRatio = 16.0f / 9.0f;
///   Mat4x4 vp = cam.GetViewProjectionMatrix();
///   Frustum frustum = cam.GetFrustum();
/// @endcode
struct Camera
{
    // ── Transform ───────────────────────────────────────────────────────
    Vec3 position    = Vec3(0.0f, 0.0f, 5.0f);  ///< World-space position.
    Quat orientation = Quat::Identity();          ///< World-space orientation.

    // ── Projection ──────────────────────────────────────────────────────
    ProjectionMode projectionMode = ProjectionMode::Perspective;

    f32 fovY        = 1.0472f;    ///< Vertical field of view in radians (~60°).
    f32 aspectRatio = 16.0f / 9.0f; ///< Width / height.
    f32 nearPlane   = 0.1f;       ///< Near clipping plane distance.
    f32 farPlane    = 20000.0f;   ///< Far clipping plane distance.

    f32 orthoSize   = 10.0f;      ///< Half-height for orthographic projection.

    // ── Direction Vectors ───────────────────────────────────────────────

    /// @brief Returns the camera's forward direction (-Z in local space).
    [[nodiscard]] Vec3 Forward() const;

    /// @brief Returns the camera's right direction (+X in local space).
    [[nodiscard]] Vec3 Right() const;

    /// @brief Returns the camera's up direction (+Y in local space).
    [[nodiscard]] Vec3 Up() const;

    // ── Matrix Computation ──────────────────────────────────────────────

    /// @brief Computes the view matrix from position and orientation.
    /// @return Right-handed view matrix (world → view space).
    [[nodiscard]] Mat4x4 GetViewMatrix() const;

    /// @brief Computes the projection matrix from projection parameters.
    /// @return Vulkan-compatible projection matrix (depth [0,1], Y-flipped).
    [[nodiscard]] Mat4x4 GetProjectionMatrix() const;

    /// @brief Computes the combined view-projection matrix.
    /// @return projection * view.
    [[nodiscard]] Mat4x4 GetViewProjectionMatrix() const;

    /// @brief Extracts the view frustum from the view-projection matrix.
    /// @return Frustum with six inward-pointing planes.
    [[nodiscard]] Frustum GetFrustum() const;

    // ── Utility ─────────────────────────────────────────────────────────

    /// @brief Sets the aspect ratio from framebuffer dimensions.
    /// @param width  Framebuffer width in pixels.
    /// @param height Framebuffer height in pixels.
    void SetAspectRatio(u32 width, u32 height);

    /// @brief Orients the camera to look at a target point.
    /// @param target World-space point to look at.
    /// @param up     Up vector (default: world Y-up).
    void LookAt(Vec3 target, Vec3 up = Vec3::Up());
};

} // namespace Genesis::Scene
