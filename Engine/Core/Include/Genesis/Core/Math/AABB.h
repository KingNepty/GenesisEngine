#pragma once

/// @file AABB.h
/// @brief Axis-Aligned Bounding Box for spatial queries and culling.
/// @details Defined by minimum and maximum corner points. Used for broadphase
///          collision detection, frustum culling, and spatial partitioning.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/Vec3.h>
#include <Genesis/Core/Math/MathCommon.h>

namespace Genesis
{

// Forward declaration
struct Ray;

/// @brief Axis-Aligned Bounding Box (AABB).
///
/// Defined by min and max corners. All faces are axis-aligned.
/// An "invalid" AABB has min > max, which naturally expands correctly
/// when the first point is added via Expand().
struct AABB
{
    Vec3 min = Vec3( kF32Max,  kF32Max,  kF32Max);
    Vec3 max = Vec3(kF32Lowest, kF32Lowest, kF32Lowest);

    // ── Construction ────────────────────────────────────────────────────────

    /// @brief Default constructor. Creates an invalid (empty) AABB.
    constexpr AABB() = default;

    /// @brief Constructs an AABB from min and max corners.
    constexpr AABB(Vec3 inMin, Vec3 inMax)
        : min(inMin)
        , max(inMax)
    {
    }

    // ── Static Factories ────────────────────────────────────────────────────

    /// @brief Creates an AABB from center and half-extents.
    [[nodiscard]] static constexpr AABB FromCenterExtents(Vec3 center, Vec3 halfExtents)
    {
        return AABB(center - halfExtents, center + halfExtents);
    }

    /// @brief Creates a zero-size AABB at a point.
    [[nodiscard]] static constexpr AABB FromPoint(Vec3 point)
    {
        return AABB(point, point);
    }

    // ── Queries ─────────────────────────────────────────────────────────────

    /// @brief Returns the center of the AABB.
    [[nodiscard]] constexpr Vec3 Center() const
    {
        return (min + max) * 0.5f;
    }

    /// @brief Returns the half-extents (half-size along each axis).
    [[nodiscard]] constexpr Vec3 Extents() const
    {
        return (max - min) * 0.5f;
    }

    /// @brief Returns the full size along each axis.
    [[nodiscard]] constexpr Vec3 Size() const
    {
        return max - min;
    }

    /// @brief Checks if this AABB is valid (min <= max on all axes).
    [[nodiscard]] constexpr bool IsValid() const
    {
        return min.x <= max.x && min.y <= max.y && min.z <= max.z;
    }

    // ── Containment Tests ───────────────────────────────────────────────────

    /// @brief Checks if this AABB contains a point.
    [[nodiscard]] constexpr bool Contains(Vec3 point) const
    {
        return point.x >= min.x && point.x <= max.x
            && point.y >= min.y && point.y <= max.y
            && point.z >= min.z && point.z <= max.z;
    }

    /// @brief Checks if this AABB fully contains another AABB.
    [[nodiscard]] constexpr bool Contains(const AABB& other) const
    {
        return other.min.x >= min.x && other.max.x <= max.x
            && other.min.y >= min.y && other.max.y <= max.y
            && other.min.z >= min.z && other.max.z <= max.z;
    }

    /// @brief Checks if this AABB intersects another AABB.
    [[nodiscard]] constexpr bool Intersects(const AABB& other) const
    {
        return min.x <= other.max.x && max.x >= other.min.x
            && min.y <= other.max.y && max.y >= other.min.y
            && min.z <= other.max.z && max.z >= other.min.z;
    }

    // ── Expansion ───────────────────────────────────────────────────────────

    /// @brief Expands this AABB to include a point.
    constexpr void Expand(Vec3 point)
    {
        min = Vec3::Min(min, point);
        max = Vec3::Max(max, point);
    }

    /// @brief Expands this AABB to include another AABB.
    constexpr void Expand(const AABB& other)
    {
        min = Vec3::Min(min, other.min);
        max = Vec3::Max(max, other.max);
    }

    /// @brief Returns an AABB expanded to include a point.
    [[nodiscard]] constexpr AABB Expanded(Vec3 point) const
    {
        AABB result = *this;
        result.Expand(point);
        return result;
    }

    /// @brief Returns the union of two AABBs.
    [[nodiscard]] constexpr AABB Expanded(const AABB& other) const
    {
        AABB result = *this;
        result.Expand(other);
        return result;
    }

    /// @brief Returns the intersection of two AABBs. May be invalid if they don't overlap.
    [[nodiscard]] constexpr AABB Intersection(const AABB& other) const
    {
        return AABB(Vec3::Max(min, other.min), Vec3::Min(max, other.max));
    }

    /// @brief Pads the AABB by a uniform amount on all sides.
    [[nodiscard]] constexpr AABB Padded(f32 amount) const
    {
        Vec3 pad(amount);
        return AABB(min - pad, max + pad);
    }

    // ── Closest Point ───────────────────────────────────────────────────────

    /// @brief Returns the closest point on or inside the AABB to the given point.
    [[nodiscard]] constexpr Vec3 ClosestPoint(Vec3 point) const
    {
        return Vec3::Clamp(point, min, max);
    }

    /// @brief Returns the squared distance from a point to the closest point on the AABB.
    [[nodiscard]] constexpr f32 DistanceSquared(Vec3 point) const
    {
        return ClosestPoint(point).DistanceSquared(point);
    }

    // ── Ray Intersection ────────────────────────────────────────────────────

    /// @brief Tests ray-AABB intersection. Returns true if the ray hits the AABB.
    /// @param rayOrigin Ray origin point.
    /// @param rayDirInv Reciprocal of ray direction (1/dir for each component).
    /// @param tMin Minimum ray distance (out).
    /// @param tMax Maximum ray distance (out).
    [[nodiscard]] inline bool IntersectsRay(
        Vec3 rayOrigin,
        Vec3 rayDirInv,
        f32& tMin,
        f32& tMax) const
    {
        Vec3 t0 = (min - rayOrigin) * rayDirInv;
        Vec3 t1 = (max - rayOrigin) * rayDirInv;

        Vec3 tNear = Vec3::Min(t0, t1);
        Vec3 tFar  = Vec3::Max(t0, t1);

        tMin = Genesis::Max(Genesis::Max(tNear.x, tNear.y), tNear.z);
        tMax = Genesis::Min(Genesis::Min(tFar.x, tFar.y), tFar.z);

        return tMax >= tMin && tMax >= 0.0f;
    }
};

} // namespace Genesis
