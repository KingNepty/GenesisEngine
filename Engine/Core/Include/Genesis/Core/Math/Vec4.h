#pragma once

/// @file Vec4.h
/// @brief 4D floating-point vector type.
/// @details Thin wrapper over glm::vec4 providing Genesis-style API.
///          16-byte aligned for SIMD via GLM_FORCE_DEFAULT_ALIGNED_GENTYPES.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Math/GlmConfig.h>
#include <Genesis/Core/Math/MathCommon.h>

namespace Genesis
{

// Forward declarations
struct Vec2;
struct Vec3;

/// @brief 4D floating-point vector.
///
/// Inherits from glm::vec4 (16-byte aligned with GLM_FORCE_DEFAULT_ALIGNED_GENTYPES).
/// Used for homogeneous coordinates, RGBA colors, and SIMD-friendly data.
struct Vec4 : public glm::vec4
{
    using glm::vec4::vec;

    /// @brief Default constructor. Zero-initialized.
    constexpr Vec4()
        : glm::vec4(0.0f, 0.0f, 0.0f, 0.0f)
    {
    }

    /// @brief Implicit conversion from glm::vec4.
    constexpr Vec4(const glm::vec4& v)
        : glm::vec4(v)
    {
    }

    /// @brief Constructs a vector with all components set to the same scalar.
    constexpr explicit Vec4(f32 scalar)
        : glm::vec4(scalar, scalar, scalar, scalar)
    {
    }

    /// @brief Constructs from a Vec3 and a w component.
    constexpr Vec4(Vec3 xyz, f32 inW);

    /// @brief Constructs from a Vec2, z, and w.
    constexpr Vec4(Vec2 xy, f32 inZ, f32 inW);

    // ── Static Factories ────────────────────────────────────────────────────

    [[nodiscard]] static constexpr Vec4 Zero()  { return Vec4(0.0f, 0.0f, 0.0f, 0.0f); }
    [[nodiscard]] static constexpr Vec4 One()   { return Vec4(1.0f, 1.0f, 1.0f, 1.0f); }
    [[nodiscard]] static constexpr Vec4 UnitX() { return Vec4(1.0f, 0.0f, 0.0f, 0.0f); }
    [[nodiscard]] static constexpr Vec4 UnitY() { return Vec4(0.0f, 1.0f, 0.0f, 0.0f); }
    [[nodiscard]] static constexpr Vec4 UnitZ() { return Vec4(0.0f, 0.0f, 1.0f, 0.0f); }
    [[nodiscard]] static constexpr Vec4 UnitW() { return Vec4(0.0f, 0.0f, 0.0f, 1.0f); }

    // ── Genesis-Style Member Functions ───────────────────────────────────────

    [[nodiscard]] constexpr f32 Dot(Vec4 rhs) const
    {
        return x * rhs.x + y * rhs.y + z * rhs.z + w * rhs.w;
    }

    [[nodiscard]] constexpr f32 LengthSquared() const
    {
        return x * x + y * y + z * z + w * w;
    }

    [[nodiscard]] f32 Length() const { return glm::length(Glm()); }

    [[nodiscard]] Vec4 Normalized() const
    {
        f32 len = Length();
        GEN_ASSERT(!Genesis::ApproxZero(len), "Cannot normalize zero-length Vec4");
        return glm::normalize(Glm());
    }

    void Normalize() { *this = Normalized(); }

    [[nodiscard]] Vec4 NormalizedSafe() const
    {
        f32 lenSq = LengthSquared();
        if (lenSq < kEpsilon * kEpsilon) [[unlikely]]
            return Zero();
        return glm::normalize(Glm());
    }

    /// @brief Returns the xyz components as a Vec3 (truncation).
    [[nodiscard]] constexpr Vec3 XYZ() const;

    /// @brief Returns the xy components as a Vec2 (truncation).
    [[nodiscard]] constexpr Vec2 XY() const;

    [[nodiscard]] bool ApproxEqual(Vec4 rhs, f32 epsilon = kEpsilon) const
    {
        return Genesis::ApproxEqual(x, rhs.x, epsilon)
            && Genesis::ApproxEqual(y, rhs.y, epsilon)
            && Genesis::ApproxEqual(z, rhs.z, epsilon)
            && Genesis::ApproxEqual(w, rhs.w, epsilon);
    }

    [[nodiscard]] f32* Data() { return &x; }
    [[nodiscard]] const f32* Data() const { return &x; }

    // ── Free-Function Style Statics ─────────────────────────────────────────

    [[nodiscard]] static Vec4 Lerp(Vec4 a, Vec4 b, f32 t) { return glm::mix(a.Glm(), b.Glm(), t); }
    [[nodiscard]] static Vec4 Min(Vec4 a, Vec4 b) { return glm::min(a.Glm(), b.Glm()); }
    [[nodiscard]] static Vec4 Max(Vec4 a, Vec4 b) { return glm::max(a.Glm(), b.Glm()); }

    /// @brief Access as base glm::vec4.
    [[nodiscard]] const glm::vec4& Glm() const { return *this; }
    [[nodiscard]] glm::vec4& Glm() { return *this; }
};

/// @brief Scalar * Vec4.
[[nodiscard]] inline Vec4 operator*(f32 scalar, Vec4 v) { return Vec4(scalar * v.Glm()); }

/// @brief Free-function dot product.
[[nodiscard]] inline f32 Dot(Vec4 a, Vec4 b) { return a.Dot(b); }

} // namespace Genesis

// ── Deferred Inline Implementations (require Vec2/Vec3 definitions) ─────────

#include <Genesis/Core/Math/Vec2.h>
#include <Genesis/Core/Math/Vec3.h>

namespace Genesis
{

constexpr Vec4::Vec4(Vec3 xyz, f32 inW)
    : glm::vec4(xyz.x, xyz.y, xyz.z, inW)
{
}

constexpr Vec4::Vec4(Vec2 xy, f32 inZ, f32 inW)
    : glm::vec4(xy.x, xy.y, inZ, inW)
{
}

constexpr Vec3 Vec4::XYZ() const
{
    return Vec3(x, y, z);
}

constexpr Vec2 Vec4::XY() const
{
    return Vec2(x, y);
}

} // namespace Genesis
