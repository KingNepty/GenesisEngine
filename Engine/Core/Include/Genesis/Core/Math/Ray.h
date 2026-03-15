#pragma once

/// @file Ray.h
/// @brief Ray type for raycasting and intersection tests.
/// @details A ray has an origin point and a normalized direction. Used for
///          picking, collision queries, and visibility tests.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/Vec3.h>

namespace Genesis
{

/// @brief A ray defined by an origin and direction.
///
/// Direction should be normalized for correct distance calculations.
/// The ray extends infinitely in the positive direction.
struct Ray
{
    Vec3 origin    = Vec3::Zero();
    Vec3 direction = Vec3::Forward();

    // ── Construction ────────────────────────────────────────────────────────

    /// @brief Default constructor. Ray at origin pointing forward (-Z).
    constexpr Ray() = default;

    /// @brief Constructs a ray from origin and direction.
    /// @param inOrigin Ray starting point.
    /// @param inDirection Ray direction (should be normalized).
    constexpr Ray(Vec3 inOrigin, Vec3 inDirection)
        : origin(inOrigin)
        , direction(inDirection)
    {
    }

    // ── Operations ──────────────────────────────────────────────────────────

    /// @brief Returns the point at distance t along the ray.
    /// @param t Distance along the ray (can be negative for backward).
    [[nodiscard]] constexpr Vec3 PointAt(f32 t) const
    {
        return origin + direction * t;
    }
};

} // namespace Genesis
