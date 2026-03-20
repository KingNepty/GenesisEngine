#include <Genesis/Physics/PhysicsNarrowphase.h>

#include <Genesis/Core/Math/MathCommon.h>

#include <algorithm>
#include <cmath>

namespace Genesis::Physics
{

namespace
{
[[nodiscard]] static Vec3 ClosestPointOnSegment(const Vec3& a, const Vec3& b, const Vec3& p)
{
    const Vec3 ab = Vec3(b - a);
    const f32 abLenSq = ab.LengthSquared();
    if (abLenSq <= kEpsilon)
    {
        return a;
    }

    const f32 t = std::clamp(Vec3(p - a).Dot(ab) / abLenSq, 0.0f, 1.0f);
    return Vec3(a + ab * t);
}

[[nodiscard]] static Vec3 ClosestPointOnAABB(const AABB& box, const Vec3& p)
{
    return box.ClosestPoint(p);
}

[[nodiscard]] static f32 SegmentSegmentDistanceSquared(
    const Vec3& p1,
    const Vec3& q1,
    const Vec3& p2,
    const Vec3& q2,
    Vec3& outC1,
    Vec3& outC2)
{
    const Vec3 d1 = Vec3(q1 - p1);
    const Vec3 d2 = Vec3(q2 - p2);
    const Vec3 r = Vec3(p1 - p2);
    const f32 a = d1.Dot(d1);
    const f32 e = d2.Dot(d2);
    const f32 f = d2.Dot(r);

    f32 s = 0.0f;
    f32 t = 0.0f;

    if (a <= kEpsilon && e <= kEpsilon)
    {
        outC1 = p1;
        outC2 = p2;
        return Vec3(outC1 - outC2).LengthSquared();
    }

    if (a <= kEpsilon)
    {
        s = 0.0f;
        t = std::clamp(f / e, 0.0f, 1.0f);
    }
    else
    {
        const f32 c = d1.Dot(r);
        if (e <= kEpsilon)
        {
            t = 0.0f;
            s = std::clamp(-c / a, 0.0f, 1.0f);
        }
        else
        {
            const f32 b = d1.Dot(d2);
            const f32 denom = a * e - b * b;
            if (denom != 0.0f)
            {
                s = std::clamp((b * f - c * e) / denom, 0.0f, 1.0f);
            }
            else
            {
                s = 0.0f;
            }

            t = (b * s + f) / e;
            if (t < 0.0f)
            {
                t = 0.0f;
                s = std::clamp(-c / a, 0.0f, 1.0f);
            }
            else if (t > 1.0f)
            {
                t = 1.0f;
                s = std::clamp((b - c) / a, 0.0f, 1.0f);
            }
        }
    }

    outC1 = Vec3(p1 + d1 * s);
    outC2 = Vec3(p2 + d2 * t);
    return Vec3(outC1 - outC2).LengthSquared();
}

[[nodiscard]] static bool SolveAABBAABB(const AABB& a, const AABB& b, Vec3& outNormal, f32& outPenetration)
{
    if (!a.Intersects(b))
    {
        return false;
    }

    const Vec3 overlap = Vec3(Vec3::Min(a.max, b.max) - Vec3::Max(a.min, b.min));
    outPenetration = overlap.x;
    outNormal = Vec3::Right();

    if (overlap.y < outPenetration)
    {
        outPenetration = overlap.y;
        outNormal = Vec3::Up();
    }
    if (overlap.z < outPenetration)
    {
        outPenetration = overlap.z;
        outNormal = Vec3::Forward();
    }

    const Vec3 toB = Vec3(b.Center() - a.Center());
    if (outNormal.Dot(toB) < 0.0f)
    {
        outNormal = outNormal * -1.0f;
    }

    return outPenetration > 0.0f;
}

[[nodiscard]] static bool SolveSphereSphere(
    const Vec3& centerA,
    f32 radiusA,
    const Vec3& centerB,
    f32 radiusB,
    Vec3& outNormal,
    f32& outPenetration)
{
    const Vec3 delta = Vec3(centerB - centerA);
    const f32 distSq = delta.LengthSquared();
    const f32 combined = radiusA + radiusB;
    if (distSq >= combined * combined)
    {
        return false;
    }

    const f32 dist = std::sqrt(std::max(distSq, kEpsilon));
    outNormal = (dist > kEpsilon) ? (delta / dist) : Vec3::Up();
    outPenetration = combined - dist;
    return true;
}

[[nodiscard]] static bool SolveCapsuleCapsule(
    const Capsule& a,
    const Capsule& b,
    Vec3& outNormal,
    f32& outPenetration)
{
    Vec3 c1 = Vec3::Zero();
    Vec3 c2 = Vec3::Zero();
    const f32 distSq = SegmentSegmentDistanceSquared(a.pointA, a.pointB, b.pointA, b.pointB, c1, c2);
    const f32 combined = a.radius + b.radius;
    if (distSq >= combined * combined)
    {
        return false;
    }

    const f32 dist = std::sqrt(std::max(distSq, kEpsilon));
    outNormal = (dist > kEpsilon) ? Vec3((c2 - c1) / dist) : Vec3::Up();
    outPenetration = combined - dist;
    return true;
}

[[nodiscard]] static bool SolveCapsuleAABB(
    const Capsule& capsule,
    const AABB& box,
    Vec3& outNormal,
    f32& outPenetration)
{
    const Vec3 cA = ClosestPointOnAABB(box, capsule.pointA);
    const Vec3 cB = ClosestPointOnAABB(box, capsule.pointB);
    const Vec3 sA = ClosestPointOnSegment(capsule.pointA, capsule.pointB, cA);
    const Vec3 sB = ClosestPointOnSegment(capsule.pointA, capsule.pointB, cB);

    const f32 dA = Vec3(sA - cA).LengthSquared();
    const f32 dB = Vec3(sB - cB).LengthSquared();
    const bool useA = dA < dB;

    const Vec3 segPoint = useA ? sA : sB;
    const Vec3 boxPoint = useA ? cA : cB;
    const Vec3 delta = Vec3(segPoint - boxPoint);
    const f32 distSq = delta.LengthSquared();
    if (distSq >= capsule.radius * capsule.radius)
    {
        return false;
    }

    const f32 dist = std::sqrt(std::max(distSq, kEpsilon));
    outNormal = (dist > kEpsilon) ? (delta / dist) : Vec3::Up();
    outPenetration = capsule.radius - dist;
    return true;
}
} // namespace

AABB ComputeWorldAABB(const Scene::TransformComponent& tx, const ColliderComponent& collider)
{
    const Vec3 center = tx.localPosition + collider.centerOffset;
    switch (collider.type)
    {
        case ColliderType::Box:
        {
            const Vec3 extents = collider.useMeshBounds ? collider.meshBoundsHalfExtents : collider.halfExtents;
            return AABB::FromCenterExtents(center, extents);
        }
        case ColliderType::Sphere:
            return AABB::FromCenterExtents(center, Vec3(collider.radius));
        case ColliderType::Capsule:
        {
            const f32 halfHeight = std::max(collider.height * 0.5f - collider.radius, 0.0f);
            const Vec3 extents(collider.radius, halfHeight + collider.radius, collider.radius);
            return AABB::FromCenterExtents(center, extents);
        }
        case ColliderType::Plane:
            return AABB::FromCenterExtents(center, collider.planeExtents);
        default:
            return AABB::FromCenterExtents(center, Vec3(0.5f));
    }
}

Capsule ComputeWorldCapsule(const Scene::TransformComponent& tx, const ColliderComponent& collider)
{
    Capsule capsule{};
    capsule.radius = collider.radius;
    const f32 halfHeight = std::max(collider.height * 0.5f - collider.radius, 0.0f);
    const Vec3 center = tx.localPosition + collider.centerOffset;
    capsule.pointA = center + Vec3(0.0f, -halfHeight, 0.0f);
    capsule.pointB = center + Vec3(0.0f, halfHeight, 0.0f);
    return capsule;
}

bool ComputeContact(
    ECS::Entity entityA,
    const Scene::TransformComponent& txA,
    const ColliderComponent& colA,
    ECS::Entity entityB,
    const Scene::TransformComponent& txB,
    const ColliderComponent& colB,
    ContactManifold& outContact)
{
    if (!LayersCanCollide(colA, colB))
    {
        return false;
    }

    Vec3 normal = Vec3::Up();
    f32 penetration = 0.0f;
    bool hit = false;

    if (colA.type == ColliderType::Box && colB.type == ColliderType::Box)
    {
        hit = SolveAABBAABB(ComputeWorldAABB(txA, colA), ComputeWorldAABB(txB, colB), normal, penetration);
    }
    else if (colA.type == ColliderType::Sphere && colB.type == ColliderType::Sphere)
    {
        const Vec3 centerA = txA.localPosition + colA.centerOffset;
        const Vec3 centerB = txB.localPosition + colB.centerOffset;
        hit = SolveSphereSphere(centerA, colA.radius, centerB, colB.radius,
                                normal, penetration);
    }
    else if (colA.type == ColliderType::Capsule && colB.type == ColliderType::Capsule)
    {
        hit = SolveCapsuleCapsule(ComputeWorldCapsule(txA, colA), ComputeWorldCapsule(txB, colB), normal, penetration);
    }
    else if (colA.type == ColliderType::Capsule && colB.type == ColliderType::Box)
    {
        hit = SolveCapsuleAABB(ComputeWorldCapsule(txA, colA), ComputeWorldAABB(txB, colB), normal, penetration);
    }
    else if (colA.type == ColliderType::Box && colB.type == ColliderType::Capsule)
    {
        hit = SolveCapsuleAABB(ComputeWorldCapsule(txB, colB), ComputeWorldAABB(txA, colA), normal, penetration);
        normal = normal * -1.0f;
    }
    else
    {
        // Fallback: broad AABB check only.
        hit = SolveAABBAABB(ComputeWorldAABB(txA, colA), ComputeWorldAABB(txB, colB), normal, penetration);
    }

    if (!hit)
    {
        return false;
    }

    outContact.entityA = entityA;
    outContact.entityB = entityB;
    outContact.normal = normal;
    outContact.penetration = penetration;
    outContact.trigger = colA.isTrigger || colB.isTrigger;
    return true;
}

} // namespace Genesis::Physics
