#pragma once

/// @file Plane.h
/// @brief Plane type for spatial partitioning, frustum culling, and collision.
/// @details A plane is defined by a normal vector and a signed distance from
///          the origin. The plane equation is: dot(normal, point) + distance = 0.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/Vec3.h>
#include <Genesis/Core/Math/MathCommon.h>

namespace Genesis
{

/// @brief A 3D plane defined by a normal and distance from origin.
///
/// The plane divides space into a positive half-space (in the direction of the
/// normal) and a negative half-space. Points on the plane satisfy:
///   dot(normal, point) + distance = 0
struct Plane
{
    Vec3 normal   = Vec3::Up();
    f32  distance = 0.0f;

    // ── Construction ────────────────────────────────────────────────────────

    /// @brief Default constructor. XZ plane (normal = up, distance = 0).
    constexpr Plane() = default;

    /// @brief Constructs a plane from a normal and distance.
    /// @param inNormal Plane normal (should be normalized).
    /// @param inDistance Signed distance from origin along normal.
    constexpr Plane(Vec3 inNormal, f32 inDistance)
        : normal(inNormal)
        , distance(inDistance)
    {
    }

    /// @brief Constructs a plane from a normal and a point on the plane.
    /// @param inNormal Plane normal (should be normalized).
    /// @param pointOnPlane Any point lying on the plane.
    constexpr Plane(Vec3 inNormal, Vec3 pointOnPlane)
        : normal(inNormal)
        , distance(-inNormal.Dot(pointOnPlane))
    {
    }

    // ── Operations ──────────────────────────────────────────────────────────

    /// @brief Returns the signed distance from a point to the plane.
    /// @param point The point to test.
    /// @return Positive if on the normal side, negative if behind, zero if on the plane.
    [[nodiscard]] constexpr f32 DistanceTo(Vec3 point) const
    {
        return normal.Dot(point) + distance;
    }

    /// @brief Returns the closest point on the plane to the given point.
    [[nodiscard]] constexpr Vec3 ClosestPoint(Vec3 point) const
    {
        return point - normal * DistanceTo(point);
    }

    /// @brief Checks if a point is on the positive side of the plane.
    [[nodiscard]] constexpr bool IsInFront(Vec3 point) const
    {
        return DistanceTo(point) > 0.0f;
    }

    /// @brief Checks if a point is on the negative side of the plane.
    [[nodiscard]] constexpr bool IsBehind(Vec3 point) const
    {
        return DistanceTo(point) < 0.0f;
    }

    /// @brief Checks if a point is approximately on the plane.
    [[nodiscard]] constexpr bool IsOnPlane(Vec3 point, f32 epsilon = kEpsilon) const
    {
        return Abs(DistanceTo(point)) <= epsilon;
    }

    /// @brief Normalizes the plane (ensures normal is unit length, adjusts distance).
    inline void Normalize()
    {
        f32 len = normal.Length();
        GEN_ASSERT(!ApproxZero(len), "Cannot normalize plane with zero normal");
        f32 invLen = 1.0f / len;
        normal = normal * invLen;
        distance *= invLen;
    }

    /// @brief Returns a normalized copy of this plane.
    [[nodiscard]] inline Plane Normalized() const
    {
        Plane result = *this;
        result.Normalize();
        return result;
    }
};

/// @brief Constructs a plane from three points (counter-clockwise winding).
/// @param a First point.
/// @param b Second point.
/// @param c Third point.
/// @return Plane with normal = normalize(cross(b-a, c-a)).
[[nodiscard]] inline Plane PlaneFromPoints(Vec3 a, Vec3 b, Vec3 c)
{
    Vec3 edge1 = b - a;
    Vec3 edge2 = c - a;
    Vec3 normal = edge1.Cross(edge2).Normalized();
    return Plane(normal, a);
}

} // namespace Genesis
