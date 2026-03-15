#pragma once

/// @file Vec3.h
/// @brief 3D floating-point vector type.
/// @details Thin wrapper over glm::vec3 providing Genesis-style API.
///          The primary spatial vector type in the engine.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Math/GlmConfig.h>
#include <Genesis/Core/Math/MathCommon.h>

namespace Genesis
{

// Forward declarations
struct Vec2;

/// @brief 3D floating-point vector.
///
/// Inherits from glm::vec3 for full GLM interop. Used for positions,
/// directions, velocities. All heavy math delegated to GLM.
struct Vec3 : public glm::vec3
{
    using glm::vec3::vec;

    /// @brief Default constructor. Zero-initialized.
    constexpr Vec3()
        : glm::vec3(0.0f, 0.0f, 0.0f)
    {
    }

    /// @brief Implicit conversion from glm::vec3.
    constexpr Vec3(const glm::vec3& v)
        : glm::vec3(v)
    {
    }

    /// @brief Constructs a vector with all components set to the same scalar.
    constexpr explicit Vec3(f32 scalar)
        : glm::vec3(scalar, scalar, scalar)
    {
    }

    /// @brief Constructs from a Vec2 and a z component.
    constexpr Vec3(Vec2 xy, f32 inZ);

    // ── Static Factories ────────────────────────────────────────────────────

    [[nodiscard]] static constexpr Vec3 Zero()    { return Vec3(0.0f, 0.0f, 0.0f); }
    [[nodiscard]] static constexpr Vec3 One()     { return Vec3(1.0f, 1.0f, 1.0f); }
    [[nodiscard]] static constexpr Vec3 Right()   { return Vec3(1.0f, 0.0f, 0.0f); }
    [[nodiscard]] static constexpr Vec3 Left()    { return Vec3(-1.0f, 0.0f, 0.0f); }
    [[nodiscard]] static constexpr Vec3 Up()      { return Vec3(0.0f, 1.0f, 0.0f); }
    [[nodiscard]] static constexpr Vec3 Down()    { return Vec3(0.0f, -1.0f, 0.0f); }
    [[nodiscard]] static constexpr Vec3 Forward() { return Vec3(0.0f, 0.0f, -1.0f); }
    [[nodiscard]] static constexpr Vec3 Back()    { return Vec3(0.0f, 0.0f, 1.0f); }

    // ── Genesis-Style Member Functions ───────────────────────────────────────

    [[nodiscard]] constexpr f32 Dot(Vec3 rhs) const
    {
        return x * rhs.x + y * rhs.y + z * rhs.z;
    }

    [[nodiscard]] constexpr Vec3 Cross(Vec3 rhs) const
    {
        return Vec3(
            y * rhs.z - z * rhs.y,
            z * rhs.x - x * rhs.z,
            x * rhs.y - y * rhs.x);
    }

    [[nodiscard]] constexpr f32 LengthSquared() const
    {
        return x * x + y * y + z * z;
    }

    [[nodiscard]] f32 Length() const { return glm::length(Glm()); }

    [[nodiscard]] Vec3 Normalized() const
    {
        f32 len = Length();
        GEN_ASSERT(!Genesis::ApproxZero(len), "Cannot normalize zero-length Vec3");
        return glm::normalize(Glm());
    }

    void Normalize() { *this = Normalized(); }

    [[nodiscard]] Vec3 NormalizedSafe() const
    {
        f32 lenSq = LengthSquared();
        if (lenSq < kEpsilon * kEpsilon) [[unlikely]]
            return Zero();
        return glm::normalize(Glm());
    }

    [[nodiscard]] f32 Distance(Vec3 other) const { return glm::distance(Glm(), other.Glm()); }

    [[nodiscard]] constexpr f32 DistanceSquared(Vec3 other) const
    {
        f32 dx = x - other.x;
        f32 dy = y - other.y;
        f32 dz = z - other.z;
        return dx * dx + dy * dy + dz * dz;
    }

    [[nodiscard]] Vec3 Reflect(Vec3 normal) const { return glm::reflect(Glm(), normal.Glm()); }

    [[nodiscard]] Vec3 Project(Vec3 onto) const { return glm::proj(Glm(), onto.Glm()); }

    [[nodiscard]] Vec3 Reject(Vec3 from) const { return Vec3(Glm() - glm::proj(Glm(), from.Glm())); }

    [[nodiscard]] bool ApproxEqual(Vec3 rhs, f32 epsilon = kEpsilon) const
    {
        return Genesis::ApproxEqual(x, rhs.x, epsilon)
            && Genesis::ApproxEqual(y, rhs.y, epsilon)
            && Genesis::ApproxEqual(z, rhs.z, epsilon);
    }

    [[nodiscard]] f32* Data() { return &x; }
    [[nodiscard]] const f32* Data() const { return &x; }

    // ── Free-Function Style Statics ─────────────────────────────────────────

    [[nodiscard]] static Vec3 Lerp(Vec3 a, Vec3 b, f32 t) { return glm::mix(a.Glm(), b.Glm(), t); }

    [[nodiscard]] static constexpr Vec3 Min(Vec3 a, Vec3 b)
    {
        return Vec3(
            a.x < b.x ? a.x : b.x,
            a.y < b.y ? a.y : b.y,
            a.z < b.z ? a.z : b.z);
    }

    [[nodiscard]] static constexpr Vec3 Max(Vec3 a, Vec3 b)
    {
        return Vec3(
            a.x > b.x ? a.x : b.x,
            a.y > b.y ? a.y : b.y,
            a.z > b.z ? a.z : b.z);
    }

    [[nodiscard]] static constexpr Vec3 Clamp(Vec3 v, Vec3 minV, Vec3 maxV)
    {
        return Vec3(
            Genesis::Clamp(v.x, minV.x, maxV.x),
            Genesis::Clamp(v.y, minV.y, maxV.y),
            Genesis::Clamp(v.z, minV.z, maxV.z));
    }

    /// @brief Access as base glm::vec3.
    [[nodiscard]] const glm::vec3& Glm() const { return *this; }
    [[nodiscard]] glm::vec3& Glm() { return *this; }
};

/// @brief Scalar * Vec3.
[[nodiscard]] inline Vec3 operator*(f32 scalar, Vec3 v) { return Vec3(scalar * v.Glm()); }

/// @brief Free-function dot product.
[[nodiscard]] inline f32 Dot(Vec3 a, Vec3 b) { return a.Dot(b); }

/// @brief Free-function cross product.
[[nodiscard]] inline Vec3 Cross(Vec3 a, Vec3 b) { return a.Cross(b); }

} // namespace Genesis

// ── Deferred Inline Implementations (require Vec2 definition) ───────────────

#include <Genesis/Core/Math/Vec2.h>

namespace Genesis
{

constexpr Vec3::Vec3(Vec2 xy, f32 inZ)
    : glm::vec3(xy.x, xy.y, inZ)
{
}

} // namespace Genesis
