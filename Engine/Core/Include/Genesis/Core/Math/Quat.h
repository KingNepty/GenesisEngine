#pragma once

/// @file Quat.h
/// @brief Quaternion type for 3D rotations.
/// @details Thin wrapper over glm::quat providing Genesis-style API.
///          NOTE: Genesis constructor order is Quat(x, y, z, w) while
///          GLM stores (w, x, y, z). The wrapper handles this transparently.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Math/GlmConfig.h>
#include <Genesis/Core/Math/MathCommon.h>
#include <Genesis/Core/Math/Vec3.h>
#include <Genesis/Core/Math/Mat4x4.h>

namespace Genesis
{

/// @brief Quaternion for representing 3D rotations.
///
/// Inherits from glm::quat for full GLM interop. All heavy rotation
/// math is delegated to GLM. The Genesis convention stores components
/// as (x, y, z, w), but the constructor Quat(x, y, z, w) maps to
/// GLM's internal (w, x, y, z) layout transparently.
struct Quat : public glm::quat
{
    // ── Constructors ────────────────────────────────────────────────────────

    /// @brief Default constructor — identity quaternion (0, 0, 0, 1).
    Quat()
        : glm::quat(1.0f, 0.0f, 0.0f, 0.0f)   // GLM order: w, x, y, z
    {
    }

    /// @brief Implicit conversion from glm::quat.
    Quat(const glm::quat& q)
        : glm::quat(q)
    {
    }

    /// @brief Constructs from components in Genesis order: (x, y, z, w).
    /// @details Maps to GLM's (w, x, y, z) constructor internally.
    Quat(f32 inX, f32 inY, f32 inZ, f32 inW)
        : glm::quat(inW, inX, inY, inZ)   // GLM constructor: quat(w, x, y, z)
    {
    }

    // ── Static Factories ────────────────────────────────────────────────────

    /// @brief Returns the identity quaternion (no rotation).
    [[nodiscard]] static Quat Identity() { return Quat(); }

    /// @brief Creates a quaternion from an axis and angle.
    /// @param axis Normalized rotation axis.
    /// @param radians Rotation angle in radians.
    [[nodiscard]] static Quat FromAxisAngle(Vec3 axis, f32 radians)
    {
        return Quat(glm::angleAxis(radians, axis.Glm()));
    }

    /// @brief Creates a quaternion from Euler angles (pitch, yaw, roll).
    /// @param pitch Rotation around X axis (radians).
    /// @param yaw Rotation around Y axis (radians).
    /// @param roll Rotation around Z axis (radians).
    [[nodiscard]] static Quat FromEuler(f32 pitch, f32 yaw, f32 roll)
    {
        return Quat(glm::quat(glm::vec3(pitch, yaw, roll)));
    }

    // ── Rotation ────────────────────────────────────────────────────────────

    /// @brief Rotates a vector by this quaternion.
    [[nodiscard]] Vec3 RotateVector(Vec3 v) const
    {
        return Vec3(Glm() * v.Glm());
    }

    /// @brief Converts this quaternion to a 4x4 rotation matrix.
    [[nodiscard]] Mat4x4 ToMat4x4() const
    {
        return Mat4x4(glm::mat4_cast(Glm()));
    }

    // ── Euler Extraction ────────────────────────────────────────────────────

    /// @brief Extracts Euler angles (pitch, yaw, roll) from this quaternion.
    /// @param[out] pitch Rotation around X axis (radians).
    /// @param[out] yaw Rotation around Y axis (radians).
    /// @param[out] roll Rotation around Z axis (radians).
    /// @details Uses matrix decomposition with atan2 for numerical stability
    ///          (GLM's asin-based extraction is imprecise near ±90° yaw).
    ///          Convention: ZYX extrinsic (= XYZ intrinsic) matching GLM's
    ///          quat(vec3 eulerAngles) constructor.
    void ToEuler(f32& pitch, f32& yaw, f32& roll) const
    {
        glm::mat3 m = glm::mat3_cast(Glm());

        // m[0][2] = -sin(yaw) in the ZYX convention
        f32 sy = -m[0][2];
        f32 cy = Genesis::Sqrt(m[0][0] * m[0][0] + m[0][1] * m[0][1]);
        yaw = Genesis::Atan2(sy, cy);

        if (cy > kSmallEpsilon)
        {
            pitch = Genesis::Atan2(m[1][2], m[2][2]);
            roll  = Genesis::Atan2(m[0][1], m[0][0]);
        }
        else
        {
            // Gimbal lock — combine pitch and roll
            pitch = Genesis::Atan2(-m[2][1], m[1][1]);
            roll  = 0.0f;
        }
    }

    // ── Axis / Angle ────────────────────────────────────────────────────────

    /// @brief Returns the rotation axis (undefined for identity).
    [[nodiscard]] Vec3 GetAxis() const
    {
        return Vec3(glm::axis(Glm()));
    }

    /// @brief Returns the rotation angle in radians [0, pi].
    [[nodiscard]] f32 GetAngle() const
    {
        return glm::angle(Glm());
    }

    // ── Quaternion Operations ───────────────────────────────────────────────

    /// @brief Dot product of two quaternions.
    [[nodiscard]] f32 Dot(Quat rhs) const
    {
        return glm::dot(Glm(), rhs.Glm());
    }

    /// @brief Squared length.
    [[nodiscard]] f32 LengthSquared() const
    {
        return w * w + x * x + y * y + z * z;
    }

    /// @brief Length (magnitude).
    [[nodiscard]] f32 Length() const
    {
        return glm::length(Glm());
    }

    /// @brief Returns a normalized copy.
    [[nodiscard]] Quat Normalized() const
    {
        return Quat(glm::normalize(Glm()));
    }

    /// @brief Returns the conjugate (negated xyz, same w).
    [[nodiscard]] Quat Conjugate() const
    {
        return Quat(glm::conjugate(Glm()));
    }

    /// @brief Returns the inverse quaternion.
    [[nodiscard]] Quat Inverse() const
    {
        return Quat(glm::inverse(Glm()));
    }

    // ── Direction Helpers ───────────────────────────────────────────────────

    /// @brief Returns the local forward direction (-Z) after rotation.
    [[nodiscard]] Vec3 GetForward() const { return RotateVector(Vec3::Forward()); }

    /// @brief Returns the local right direction (+X) after rotation.
    [[nodiscard]] Vec3 GetRight() const { return RotateVector(Vec3::Right()); }

    /// @brief Returns the local up direction (+Y) after rotation.
    [[nodiscard]] Vec3 GetUp() const { return RotateVector(Vec3::Up()); }

    // ── Interpolation ───────────────────────────────────────────────────────

    /// @brief Spherical linear interpolation.
    [[nodiscard]] static Quat Slerp(Quat a, Quat b, f32 t)
    {
        return Quat(glm::slerp(a.Glm(), b.Glm(), t));
    }

    /// @brief Normalized linear interpolation (cheaper than Slerp).
    [[nodiscard]] static Quat Nlerp(Quat a, Quat b, f32 t)
    {
        // Ensure shortest-path interpolation
        if (glm::dot(a.Glm(), b.Glm()) < 0.0f)
        {
            b = Quat(-b.x, -b.y, -b.z, -b.w);
        }

        // Component-wise lerp then normalize
        glm::quat lerped = a.Glm() * (1.0f - t) + b.Glm() * t;
        return Quat(glm::normalize(lerped));
    }

    // ── Comparison ──────────────────────────────────────────────────────────

    /// @brief Approximate equality test (handles double-cover: q ≈ -q).
    [[nodiscard]] bool ApproxEqual(Quat rhs, f32 epsilon = kEpsilon) const
    {
        // Check both q == rhs and q == -rhs (quaternion double cover)
        bool same = Genesis::ApproxEqual(x, rhs.x, epsilon)
                 && Genesis::ApproxEqual(y, rhs.y, epsilon)
                 && Genesis::ApproxEqual(z, rhs.z, epsilon)
                 && Genesis::ApproxEqual(w, rhs.w, epsilon);

        bool negated = Genesis::ApproxEqual(x, -rhs.x, epsilon)
                    && Genesis::ApproxEqual(y, -rhs.y, epsilon)
                    && Genesis::ApproxEqual(z, -rhs.z, epsilon)
                    && Genesis::ApproxEqual(w, -rhs.w, epsilon);

        return same || negated;
    }

    /// @brief Access as base glm::quat.
    [[nodiscard]] const glm::quat& Glm() const { return *this; }
    [[nodiscard]] glm::quat& Glm() { return *this; }
};

// ── Deferred: Mat4x4::TRS (requires Quat to be fully defined) ──────────────

inline Mat4x4 Mat4x4::TRS(Vec3 translation, Quat rotation, Vec3 scale)
{
    return Mat4x4(
        glm::translate(glm::mat4(1.0f), translation.Glm()) *
        glm::mat4_cast(rotation.Glm()) *
        glm::scale(glm::mat4(1.0f), scale.Glm()));
}

} // namespace Genesis
