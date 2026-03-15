/// @file Camera.cpp
/// @brief Implementation of Camera — view/projection matrix computation.

#include <Genesis/Scene/Camera.h>

#include <Genesis/Core/Math/MathCommon.h>

namespace Genesis::Scene
{

// ── Direction Vectors ───────────────────────────────────────────────────────

Vec3 Camera::Forward() const
{
    // Camera forward is -Z in local space.
    // Rotate the -Z unit vector by the camera's orientation.
    return orientation.RotateVector(Vec3::Forward());
}

Vec3 Camera::Right() const
{
    // Camera right is +X in local space.
    return orientation.RotateVector(Vec3::Right());
}

Vec3 Camera::Up() const
{
    // Camera up is +Y in local space.
    return orientation.RotateVector(Vec3::Up());
}

// ── Matrix Computation ──────────────────────────────────────────────────────

Mat4x4 Camera::GetViewMatrix() const
{
    // View matrix: look from 'position' toward 'position + forward', with 'up' as up.
    Vec3 fwd = Forward();
    Vec3 up  = Up();
    return Mat4x4::LookAt(position, position + fwd, up);
}

Mat4x4 Camera::GetProjectionMatrix() const
{
    switch (projectionMode)
    {
        case ProjectionMode::Perspective:
        {
            return Mat4x4::Perspective(fovY, aspectRatio, nearPlane, farPlane);
        }
        case ProjectionMode::Orthographic:
        {
            f32 halfW = orthoSize * aspectRatio;
            f32 halfH = orthoSize;
            return Mat4x4::Ortho(-halfW, halfW, -halfH, halfH, nearPlane, farPlane);
        }
        default:
        {
            return Mat4x4::Perspective(fovY, aspectRatio, nearPlane, farPlane);
        }
    }
}

Mat4x4 Camera::GetViewProjectionMatrix() const
{
    return GetProjectionMatrix() * GetViewMatrix();
}

Frustum Camera::GetFrustum() const
{
    return Frustum(GetViewProjectionMatrix());
}

// ── Utility ─────────────────────────────────────────────────────────────────

void Camera::SetAspectRatio(u32 width, u32 height)
{
    if (height > 0)
    {
        aspectRatio = static_cast<f32>(width) / static_cast<f32>(height);
    }
}

void Camera::LookAt(Vec3 target, Vec3 up)
{
    Vec3 dir = Vec3(target - position).NormalizedSafe();
    if (dir.LengthSquared() < kEpsilon)
    {
        return;
    }

    // Build a rotation from the default forward (-Z) to the desired direction.
    // Using GLM's quatLookAtRH which produces a quaternion for a right-handed look-at.
    orientation = Quat(glm::quatLookAtRH(dir.Glm(), up.Glm()));
}

} // namespace Genesis::Scene
