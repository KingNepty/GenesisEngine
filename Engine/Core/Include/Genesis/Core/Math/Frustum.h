#pragma once

/// @file Frustum.h
/// @brief View frustum for visibility culling.
/// @details Defined by six planes (near, far, left, right, top, bottom).
///          Constructed from a view-projection matrix. Used for frustum culling
///          of AABBs and points.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/Vec3.h>
#include <Genesis/Core/Math/Vec4.h>
#include <Genesis/Core/Math/Mat4x4.h>
#include <Genesis/Core/Math/Plane.h>
#include <Genesis/Core/Math/AABB.h>

namespace Genesis
{

/// @brief Frustum plane indices.
enum class FrustumPlane : u8
{
    Left   = 0,
    Right  = 1,
    Bottom = 2,
    Top    = 3,
    Near   = 4,
    Far    = 5,
    Count  = 6
};

/// @brief Result of a frustum containment test.
enum class FrustumResult : u8
{
    Outside,     ///< Completely outside the frustum.
    Intersects,  ///< Partially inside the frustum.
    Inside       ///< Completely inside the frustum.
};

/// @brief View frustum defined by six planes.
///
/// Extracted from a view-projection matrix. All plane normals point inward
/// (toward the visible volume). Used for culling objects that are outside
/// the camera's view.
struct Frustum
{
    Plane planes[static_cast<u8>(FrustumPlane::Count)];

    // ── Construction ────────────────────────────────────────────────────────

    /// @brief Default constructor (all planes at default).
    Frustum() = default;

    /// @brief Constructs a frustum from a view-projection matrix.
    /// @param viewProjection Combined view * projection matrix.
    /// @details Extracts six planes using the Gribb-Hartmann method.
    explicit Frustum(const Mat4x4& viewProjection)
    {
        ExtractPlanes(viewProjection);
    }

    // ── Extraction ──────────────────────────────────────────────────────────

    /// @brief Extracts frustum planes from a view-projection matrix.
    /// @param vp Combined view * projection matrix.
    /// @details Uses the Gribb-Hartmann plane extraction method.
    ///          All planes are normalized and point inward.
    void ExtractPlanes(const Mat4x4& vp)
    {
        // Row access helper (since our matrix is column-major, we extract rows)
        auto Row = [&](usize r) -> Vec4 {
            return Vec4(vp(r, 0), vp(r, 1), vp(r, 2), vp(r, 3));
        };

        Vec4 r0 = Row(0);
        Vec4 r1 = Row(1);
        Vec4 r2 = Row(2);
        Vec4 r3 = Row(3);

        // Left:   row3 + row0
        Vec4 left = r3 + r0;
        planes[0] = Plane(Vec3(left.x, left.y, left.z), left.w);

        // Right:  row3 - row0
        Vec4 right = r3 - r0;
        planes[1] = Plane(Vec3(right.x, right.y, right.z), right.w);

        // Bottom: row3 + row1
        Vec4 bottom = r3 + r1;
        planes[2] = Plane(Vec3(bottom.x, bottom.y, bottom.z), bottom.w);

        // Top:    row3 - row1
        Vec4 top = r3 - r1;
        planes[3] = Plane(Vec3(top.x, top.y, top.z), top.w);

        // Near: reversed-Z in Vulkan maps near to z=w, so near plane is row3 - row2.
        Vec4 near = r3 - r2;
        planes[4] = Plane(Vec3(near.x, near.y, near.z), near.w);

        // Far: reversed-Z maps far to z=0, so far plane is row2.
        Vec4 far = r2;
        planes[5] = Plane(Vec3(far.x, far.y, far.z), far.w);

        // Normalize all planes
        for (u8 i = 0; i < static_cast<u8>(FrustumPlane::Count); ++i)
        {
            planes[i].Normalize();
        }
    }

    // ── Containment Tests ───────────────────────────────────────────────────

    /// @brief Tests if a point is inside the frustum.
    [[nodiscard]] bool ContainsPoint(Vec3 point) const
    {
        for (u8 i = 0; i < static_cast<u8>(FrustumPlane::Count); ++i)
        {
            if (planes[i].DistanceTo(point) < 0.0f)
            {
                return false;
            }
        }
        return true;
    }

    /// @brief Tests an AABB against the frustum.
    /// @param aabb The box to test.
    /// @return Outside, Intersects, or Inside.
    [[nodiscard]] FrustumResult TestAABB(const AABB& aabb) const
    {
        bool allInside = true;

        for (u8 i = 0; i < static_cast<u8>(FrustumPlane::Count); ++i)
        {
            const Plane& plane = planes[i];

            // Find the positive vertex (farthest in the direction of the normal)
            Vec3 pVertex(
                plane.normal.x >= 0.0f ? aabb.max.x : aabb.min.x,
                plane.normal.y >= 0.0f ? aabb.max.y : aabb.min.y,
                plane.normal.z >= 0.0f ? aabb.max.z : aabb.min.z);

            // Find the negative vertex (farthest against the normal)
            Vec3 nVertex(
                plane.normal.x >= 0.0f ? aabb.min.x : aabb.max.x,
                plane.normal.y >= 0.0f ? aabb.min.y : aabb.max.y,
                plane.normal.z >= 0.0f ? aabb.min.z : aabb.max.z);

            if (plane.DistanceTo(pVertex) < 0.0f)
            {
                return FrustumResult::Outside;
            }

            if (plane.DistanceTo(nVertex) < 0.0f)
            {
                allInside = false;
            }
        }

        return allInside ? FrustumResult::Inside : FrustumResult::Intersects;
    }

    /// @brief Tests a sphere against the frustum.
    /// @param center Sphere center.
    /// @param radius Sphere radius.
    /// @return Outside, Intersects, or Inside.
    [[nodiscard]] FrustumResult TestSphere(Vec3 center, f32 radius) const
    {
        bool allInside = true;

        for (u8 i = 0; i < static_cast<u8>(FrustumPlane::Count); ++i)
        {
            f32 dist = planes[i].DistanceTo(center);

            if (dist < -radius)
            {
                return FrustumResult::Outside;
            }

            if (dist < radius)
            {
                allInside = false;
            }
        }

        return allInside ? FrustumResult::Inside : FrustumResult::Intersects;
    }

    // ── Accessors ───────────────────────────────────────────────────────────

    /// @brief Access a plane by FrustumPlane enum.
    [[nodiscard]] const Plane& GetPlane(FrustumPlane p) const
    {
        return planes[static_cast<u8>(p)];
    }
};

} // namespace Genesis
