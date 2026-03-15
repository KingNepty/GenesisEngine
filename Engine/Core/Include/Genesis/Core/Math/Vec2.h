#pragma once

/// @file Vec2.h
/// @brief 2D floating-point vector type.
/// @details Thin wrapper over glm::vec2 providing Genesis-style API (member
///          functions, static factories, ApproxEqual). Binary-compatible with
///          glm::vec2 — pass directly to any GLM function.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Math/GlmConfig.h>
#include <Genesis/Core/Math/MathCommon.h>

namespace Genesis
{

/// @brief 2D floating-point vector.
///
/// Inherits from glm::vec2 for full GLM compatibility while providing
/// Genesis-style member functions and static factories.
struct Vec2 : public glm::vec2
{
    // Inherit all glm::vec2 constructors
    using glm::vec2::vec;

    /// @brief Default constructor. Zero-initialized.
    constexpr Vec2()
        : glm::vec2(0.0f, 0.0f)
    {
    }

    /// @brief Implicit conversion from glm::vec2.
    constexpr Vec2(const glm::vec2& v)
        : glm::vec2(v)
    {
    }

    /// @brief Constructs a vector with all components set to the same scalar.
    constexpr explicit Vec2(f32 scalar)
        : glm::vec2(scalar, scalar)
    {
    }

    // ── Static Factories ────────────────────────────────────────────────────

    [[nodiscard]] static constexpr Vec2 Zero()  { return Vec2(0.0f, 0.0f); }
    [[nodiscard]] static constexpr Vec2 One()   { return Vec2(1.0f, 1.0f); }
    [[nodiscard]] static constexpr Vec2 UnitX() { return Vec2(1.0f, 0.0f); }
    [[nodiscard]] static constexpr Vec2 UnitY() { return Vec2(0.0f, 1.0f); }

    // ── Genesis-Style Member Functions ───────────────────────────────────────

    /// @brief Dot product.
    [[nodiscard]] constexpr f32 Dot(Vec2 rhs) const { return x * rhs.x + y * rhs.y; }

    /// @brief 2D cross product (scalar z-component of 3D cross).
    [[nodiscard]] constexpr f32 Cross(Vec2 rhs) const { return x * rhs.y - y * rhs.x; }

    /// @brief Squared length (avoids sqrt).
    [[nodiscard]] constexpr f32 LengthSquared() const { return x * x + y * y; }

    /// @brief Length (magnitude).
    [[nodiscard]] f32 Length() const { return glm::length(Glm()); }

    /// @brief Returns a normalized copy. Asserts if zero-length in debug.
    [[nodiscard]] Vec2 Normalized() const
    {
        f32 len = Length();
        GEN_ASSERT(!Genesis::ApproxZero(len), "Cannot normalize zero-length Vec2");
        return glm::normalize(Glm());
    }

    /// @brief Normalizes this vector in-place.
    void Normalize() { *this = Normalized(); }

    /// @brief Returns a safe normalized copy (returns Zero if near-zero length).
    [[nodiscard]] Vec2 NormalizedSafe() const
    {
        f32 lenSq = LengthSquared();
        if (lenSq < kEpsilon * kEpsilon) [[unlikely]]
            return Zero();
        return glm::normalize(Glm());
    }

    /// @brief Distance to another point.
    [[nodiscard]] f32 Distance(Vec2 other) const { return glm::distance(Glm(), other.Glm()); }

    /// @brief Squared distance to another point.
    [[nodiscard]] f32 DistanceSquared(Vec2 other) const
    {
        glm::vec2 d = Glm() - other.Glm();
        return glm::dot(d, d);
    }

    /// @brief Returns a vector perpendicular to this one (90° CCW).
    [[nodiscard]] constexpr Vec2 Perpendicular() const { return Vec2(-y, x); }

    /// @brief Reflects this vector off a surface with the given normal.
    [[nodiscard]] Vec2 Reflect(Vec2 normal) const { return glm::reflect(Glm(), normal.Glm()); }

    /// @brief Approximate equality comparison.
    [[nodiscard]] bool ApproxEqual(Vec2 rhs, f32 epsilon = kEpsilon) const
    {
        return Genesis::ApproxEqual(x, rhs.x, epsilon)
            && Genesis::ApproxEqual(y, rhs.y, epsilon);
    }

    /// @brief Returns a pointer to the first component (for GPU upload, etc.).
    [[nodiscard]] f32* Data() { return &x; }
    [[nodiscard]] const f32* Data() const { return &x; }

    // ── Free-Function Style Statics ─────────────────────────────────────────

    [[nodiscard]] static Vec2 Lerp(Vec2 a, Vec2 b, f32 t) { return glm::mix(a.Glm(), b.Glm(), t); }
    [[nodiscard]] static Vec2 Min(Vec2 a, Vec2 b) { return glm::min(a.Glm(), b.Glm()); }
    [[nodiscard]] static Vec2 Max(Vec2 a, Vec2 b) { return glm::max(a.Glm(), b.Glm()); }

    /// @brief Access as base glm::vec2 (for passing to GLM functions).
    [[nodiscard]] const glm::vec2& Glm() const { return *this; }
    [[nodiscard]] glm::vec2& Glm() { return *this; }
};

/// @brief Scalar * Vec2.
[[nodiscard]] inline Vec2 operator*(f32 scalar, Vec2 v) { return Vec2(scalar * v.Glm()); }

/// @brief Free-function dot product.
[[nodiscard]] inline f32 Dot(Vec2 a, Vec2 b) { return a.Dot(b); }

} // namespace Genesis
