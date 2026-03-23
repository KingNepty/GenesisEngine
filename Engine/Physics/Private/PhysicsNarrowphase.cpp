#include <Genesis/Physics/PhysicsNarrowphase.h>

#include <Genesis/Core/Math/MathCommon.h>
#include <Genesis/Core/Log/Log.h>

#include <algorithm>
#include <chrono>
#include <cmath>

namespace Genesis::Physics
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Physics;
static constexpr f32 kPlaneHalfThickness = 0.02f;

[[nodiscard]] static Vec3 AbsVec3(Vec3 v)
{
    return Vec3(std::fabs(v.x), std::fabs(v.y), std::fabs(v.z));
}

[[nodiscard]] static f32 Max3(f32 a, f32 b, f32 c)
{
    return std::max(a, std::max(b, c));
}

[[nodiscard]] static Mat4x4 EffectiveWorldMatrix(const Scene::TransformComponent& tx)
{
    // For root entities, local TRS is authoritative and immediately updated by gameplay.
    // For parented entities, consume evaluated world matrix to preserve hierarchy alignment.
    if (!tx.parent.IsValid())
    {
        return Mat4x4::TRS(tx.localPosition, tx.localRotation, tx.localScale);
    }
    return tx.worldMatrix;
}

[[nodiscard]] static Vec3 ComputeWorldCenter(const Scene::TransformComponent& tx, const ColliderComponent& collider)
{
    const Mat4x4 world = EffectiveWorldMatrix(tx);
    return world.TransformPoint(collider.centerOffset);
}

[[nodiscard]] static Vec3 ComputeWorldBoxHalfExtents(const Scene::TransformComponent& tx, const ColliderComponent& collider)
{
    const Mat4x4 world = EffectiveWorldMatrix(tx);
    const Vec3 localHalfExtents = collider.useMeshBounds ? collider.meshBoundsHalfExtents : collider.halfExtents;
    const Vec3 worldX = world.TransformDirection(Vec3(localHalfExtents.x, 0.0f, 0.0f));
    const Vec3 worldY = world.TransformDirection(Vec3(0.0f, localHalfExtents.y, 0.0f));
    const Vec3 worldZ = world.TransformDirection(Vec3(0.0f, 0.0f, localHalfExtents.z));
    return AbsVec3(worldX) + AbsVec3(worldY) + AbsVec3(worldZ);
}

struct OrientedBox
{
    Vec3 center = Vec3::Zero();
    Quat rotation = Quat::Identity();
    Vec3 halfExtents = Vec3(0.5f);
};

[[nodiscard]] static OrientedBox ComputeWorldOrientedBox(const Scene::TransformComponent& tx, const ColliderComponent& collider)
{
    const Mat4x4 world = EffectiveWorldMatrix(tx);

    const Vec3 sourceHalfExtents = (collider.type == ColliderType::Mesh || collider.useMeshBounds)
        ? collider.meshBoundsHalfExtents
        : collider.halfExtents;

    const f32 scaleX = world.TransformDirection(Vec3::Right()).Length();
    const f32 scaleY = world.TransformDirection(Vec3::Up()).Length();
    const f32 scaleZ = world.TransformDirection(Vec3::Forward()).Length();

    glm::mat3 worldBasis(world.Glm());
    if (scaleX > kEpsilon) { worldBasis[0] /= scaleX; }
    if (scaleY > kEpsilon) { worldBasis[1] /= scaleY; }
    if (scaleZ > kEpsilon) { worldBasis[2] /= scaleZ; }

    OrientedBox out{};
    out.center = world.TransformPoint(collider.centerOffset);
    out.rotation = Quat(glm::quat_cast(worldBasis)).Normalized();
    out.halfExtents = Vec3(std::fabs(sourceHalfExtents.x * scaleX),
                           std::fabs(sourceHalfExtents.y * scaleY),
                           std::fabs(sourceHalfExtents.z * scaleZ));
    return out;
}

[[nodiscard]] static OrientedBox ComputeWorldOrientedPlaneBox(const Scene::TransformComponent& tx, const ColliderComponent& collider)
{
    const Mat4x4 world = EffectiveWorldMatrix(tx);

    const f32 scaleX = world.TransformDirection(Vec3::Right()).Length();
    const f32 scaleZ = world.TransformDirection(Vec3::Forward()).Length();
    const f32 planeHalfY = std::min(std::fabs(collider.planeExtents.y), kPlaneHalfThickness);

    glm::mat3 worldBasis(world.Glm());
    if (scaleX > kEpsilon) { worldBasis[0] /= scaleX; }
    // Keep plane local-up orientation, but do not amplify collision thickness by Y scale.
    const f32 basisYLen = glm::length(worldBasis[1]);
    if (basisYLen > kEpsilon)
    {
        worldBasis[1] /= basisYLen;
    }
    else
    {
        worldBasis[1] = glm::vec3(0.0f, 1.0f, 0.0f);
    }
    if (scaleZ > kEpsilon) { worldBasis[2] /= scaleZ; }

    OrientedBox out{};
    out.center = ComputeWorldCenter(tx, collider);
    out.rotation = Quat(glm::quat_cast(worldBasis)).Normalized();
    out.halfExtents = Vec3(std::fabs(collider.planeExtents.x * scaleX),
                           planeHalfY,
                           std::fabs(collider.planeExtents.z * scaleZ));
    return out;
}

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

[[nodiscard]] static bool SolveSphereAABB(
    const Vec3& sphereCenter,
    f32 sphereRadius,
    const AABB& box,
    Vec3& outNormal,
    f32& outPenetration)
{
    const Vec3 closest = ClosestPointOnAABB(box, sphereCenter);
    const Vec3 delta = Vec3(sphereCenter - closest);
    const f32 distSq = delta.LengthSquared();
    const f32 radiusSq = sphereRadius * sphereRadius;
    if (distSq >= radiusSq)
    {
        return false;
    }

    if (distSq > kEpsilon)
    {
        const f32 dist = std::sqrt(distSq);
        outNormal = delta / dist;
        outPenetration = sphereRadius - dist;
        return outPenetration > 0.0f;
    }

    // Sphere center is inside box: choose nearest face normal for stable push-out.
    const Vec3 fromCenter = Vec3(sphereCenter - box.Center());
    const Vec3 extents = box.Extents();
    const Vec3 gap(extents.x - std::fabs(fromCenter.x),
                   extents.y - std::fabs(fromCenter.y),
                   extents.z - std::fabs(fromCenter.z));

    outNormal = Vec3::Right();
    f32 minGap = gap.x;
    if (fromCenter.x < 0.0f)
    {
        outNormal = outNormal * -1.0f;
    }

    if (gap.y < minGap)
    {
        minGap = gap.y;
        outNormal = Vec3::Up();
        if (fromCenter.y < 0.0f)
        {
            outNormal = outNormal * -1.0f;
        }
    }

    if (gap.z < minGap)
    {
        minGap = gap.z;
        outNormal = Vec3::Forward();
        if (fromCenter.z < 0.0f)
        {
            outNormal = outNormal * -1.0f;
        }
    }

    outPenetration = sphereRadius + minGap;
    return outPenetration > 0.0f;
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

[[nodiscard]] static bool SolveSphereCapsule(
    const Vec3& sphereCenter,
    f32 sphereRadius,
    const Capsule& capsule,
    Vec3& outNormal,
    f32& outPenetration)
{
    const Vec3 capsuleClosest = ClosestPointOnSegment(capsule.pointA, capsule.pointB, sphereCenter);
    return SolveSphereSphere(sphereCenter,
                             sphereRadius,
                             capsuleClosest,
                             capsule.radius,
                             outNormal,
                             outPenetration);
}

[[nodiscard]] static bool SolveCapsuleAABB(
    const Capsule& capsule,
    const AABB& box,
    Vec3& outNormal,
    f32& outPenetration)
{
    bool hit = false;
    f32 bestPenetration = 0.0f;
    Vec3 bestNormal = Vec3::Up();

    auto testSphereAt = [&](const Vec3& center)
    {
        Vec3 n = Vec3::Up();
        f32 p = 0.0f;
        if (!SolveSphereAABB(center, capsule.radius, box, n, p))
        {
            return;
        }

        if (!hit || p > bestPenetration)
        {
            hit = true;
            bestPenetration = p;
            bestNormal = n;
        }
    };

    // Segment endpoints and midpoint cover the dominant deep-overlap floor cases.
    testSphereAt(capsule.pointA);
    testSphereAt(capsule.pointB);
    testSphereAt(Vec3((capsule.pointA + capsule.pointB) * 0.5f));

    // Additional support points anchored by AABB projection improve side contact stability.
    const Vec3 cA = ClosestPointOnAABB(box, capsule.pointA);
    const Vec3 cB = ClosestPointOnAABB(box, capsule.pointB);
    testSphereAt(ClosestPointOnSegment(capsule.pointA, capsule.pointB, cA));
    testSphereAt(ClosestPointOnSegment(capsule.pointA, capsule.pointB, cB));
    testSphereAt(ClosestPointOnSegment(capsule.pointA, capsule.pointB, box.Center()));

    if (!hit)
    {
        return false;
    }

    outNormal = bestNormal;
    outPenetration = bestPenetration;
    return true;
}

[[nodiscard]] static bool SolveCapsuleOBB(
    const Capsule& capsule,
    const OrientedBox& box,
    Vec3& outNormal,
    f32& outPenetration)
{
    const Quat invRotation = box.rotation.Inverse();

    Capsule localCapsule{};
    localCapsule.radius = capsule.radius;
    localCapsule.pointA = invRotation.RotateVector(capsule.pointA - box.center);
    localCapsule.pointB = invRotation.RotateVector(capsule.pointB - box.center);

    const AABB localBox = AABB::FromCenterExtents(Vec3::Zero(), box.halfExtents);

    Vec3 localNormal = Vec3::Up();
    if (!SolveCapsuleAABB(localCapsule, localBox, localNormal, outPenetration))
    {
        return false;
    }

    outNormal = box.rotation.RotateVector(localNormal).NormalizedSafe();
    return true;
}

[[nodiscard]] static bool SolveSphereOBB(
    const Vec3& sphereCenter,
    f32 sphereRadius,
    const OrientedBox& box,
    Vec3& outNormal,
    f32& outPenetration)
{
    const Quat invRotation = box.rotation.Inverse();
    const Vec3 localCenter = invRotation.RotateVector(sphereCenter - box.center);
    const AABB localBox = AABB::FromCenterExtents(Vec3::Zero(), box.halfExtents);

    Vec3 localNormal = Vec3::Up();
    if (!SolveSphereAABB(localCenter, sphereRadius, localBox, localNormal, outPenetration))
    {
        return false;
    }

    outNormal = box.rotation.RotateVector(localNormal).NormalizedSafe();
    return true;
}
} // namespace

void SyncColliderWorldData(const Scene::TransformComponent& tx, ColliderComponent& collider)
{
    const auto startTime = std::chrono::high_resolution_clock::now();
    static u32 s_syncCalls = 0;
    static u32 s_syncRecompute = 0;
    static f64 s_syncMs = 0.0;

    ++s_syncCalls;
    if (!collider.dirty && collider.syncedTransformVersion == tx.version)
    {
        s_syncMs += std::chrono::duration<f64, std::milli>(std::chrono::high_resolution_clock::now() - startTime).count();
        if (s_syncCalls >= 240u)
        {
         
            s_syncCalls = 0;
            s_syncRecompute = 0;
            s_syncMs = 0.0;
        }
        return;
    }
    ++s_syncRecompute;

    collider.worldCenter = ComputeWorldCenter(tx, collider);

    switch (collider.type)
    {
        case ColliderType::Box:
        {
            collider.worldHalfExtents = ComputeWorldBoxHalfExtents(tx, collider);
            collider.worldRadius = Max3(collider.worldHalfExtents.x,
                                        collider.worldHalfExtents.y,
                                        collider.worldHalfExtents.z);
            collider.worldHeight = collider.worldHalfExtents.y * 2.0f;
            collider.worldBounds = AABB::FromCenterExtents(collider.worldCenter, collider.worldHalfExtents);
            break;
        }
        case ColliderType::Mesh:
        {
            collider.worldHalfExtents = ComputeWorldBoxHalfExtents(tx, collider);
            collider.worldRadius = Max3(collider.worldHalfExtents.x,
                                        collider.worldHalfExtents.y,
                                        collider.worldHalfExtents.z);
            collider.worldHeight = collider.worldHalfExtents.y * 2.0f;
            collider.worldBounds = AABB::FromCenterExtents(collider.worldCenter, collider.worldHalfExtents);
            break;
        }
        case ColliderType::Sphere:
        {
            const Mat4x4 world = EffectiveWorldMatrix(tx);
            const f32 radiusScale = Max3(
                world.TransformDirection(Vec3::Right()).Length(),
                world.TransformDirection(Vec3::Up()).Length(),
                world.TransformDirection(Vec3::Forward()).Length());
            collider.worldRadius = std::max(collider.radius * radiusScale, 0.0f);
            collider.worldHalfExtents = Vec3(collider.worldRadius);
            collider.worldHeight = collider.worldRadius * 2.0f;
            collider.worldBounds = AABB::FromCenterExtents(collider.worldCenter, collider.worldHalfExtents);
            break;
        }
        case ColliderType::Capsule:
        {
            const Mat4x4 world = EffectiveWorldMatrix(tx);
            const f32 rightScale = world.TransformDirection(Vec3::Right()).Length();
            const f32 upScale = world.TransformDirection(Vec3::Up()).Length();
            const f32 forwardScale = world.TransformDirection(Vec3::Forward()).Length();
            const f32 radiusScale = std::max(rightScale, forwardScale);
            const f32 heightScale = upScale;
            collider.worldRadius = std::max(collider.radius * radiusScale, 0.0f);
            collider.worldHeight = std::max(collider.height * heightScale, collider.worldRadius * 2.0f);

            const f32 segmentHalfHeight = std::max(collider.worldHeight * 0.5f - collider.worldRadius, 0.0f);
            const Vec3 upAxis = world.TransformDirection(Vec3::Up()).NormalizedSafe();
            const Vec3 endA = collider.worldCenter - upAxis * segmentHalfHeight;
            const Vec3 endB = collider.worldCenter + upAxis * segmentHalfHeight;
            const Vec3 minP = Vec3::Min(endA, endB) - Vec3(collider.worldRadius);
            const Vec3 maxP = Vec3::Max(endA, endB) + Vec3(collider.worldRadius);

            collider.worldBounds = AABB(minP, maxP);
            collider.worldHalfExtents = collider.worldBounds.Extents();
            break;
        }
        case ColliderType::Plane:
        {
            const Mat4x4 world = EffectiveWorldMatrix(tx);
            const Vec3 worldX = world.TransformDirection(Vec3(collider.planeExtents.x, 0.0f, 0.0f));
            const Vec3 upAxis = world.TransformDirection(Vec3::Up()).NormalizedSafe();
            const f32 planeHalfY = std::min(std::fabs(collider.planeExtents.y), kPlaneHalfThickness);
            const Vec3 worldY = upAxis * planeHalfY;
            const Vec3 worldZ = world.TransformDirection(Vec3(0.0f, 0.0f, collider.planeExtents.z));

            collider.worldHalfExtents = AbsVec3(worldX) + AbsVec3(worldY) + AbsVec3(worldZ);
            collider.worldRadius = Max3(collider.worldHalfExtents.x,
                                        collider.worldHalfExtents.y,
                                        collider.worldHalfExtents.z);
            collider.worldHeight = planeHalfY * 2.0f;
            collider.worldBounds = AABB::FromCenterExtents(collider.worldCenter, collider.worldHalfExtents);
            break;
        }
        default:
        {
            collider.worldHalfExtents = Vec3(0.5f);
            collider.worldRadius = 0.5f;
            collider.worldHeight = 1.0f;
            collider.worldBounds = AABB::FromCenterExtents(collider.worldCenter, collider.worldHalfExtents);
            break;
        }
    }

    collider.dirty = false;
    collider.syncedTransformVersion = tx.version;

    s_syncMs += std::chrono::duration<f64, std::milli>(std::chrono::high_resolution_clock::now() - startTime).count();
    if (s_syncCalls >= 240u)
    {
        
        s_syncCalls = 0;
        s_syncRecompute = 0;
        s_syncMs = 0.0;
    }
}

AABB ComputeWorldAABB(const Scene::TransformComponent& tx, const ColliderComponent& collider)
{
    (void)tx;
    return collider.worldBounds;
}

Capsule ComputeWorldCapsule(const Scene::TransformComponent& tx, const ColliderComponent& collider)
{
    Capsule capsule{};
    capsule.radius = collider.worldRadius;
    const f32 halfHeight = std::max(collider.worldHeight * 0.5f - collider.worldRadius, 0.0f);
    const Vec3 upAxis = EffectiveWorldMatrix(tx).TransformDirection(Vec3::Up()).NormalizedSafe();
    capsule.pointA = collider.worldCenter - upAxis * halfHeight;
    capsule.pointB = collider.worldCenter + upAxis * halfHeight;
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

    const ColliderType typeA = (colA.type == ColliderType::Mesh) ? ColliderType::Box : colA.type;
    const ColliderType typeB = (colB.type == ColliderType::Mesh) ? ColliderType::Box : colB.type;

    if (typeA == ColliderType::Box && typeB == ColliderType::Box)
    {
        hit = SolveAABBAABB(ComputeWorldAABB(txA, colA), ComputeWorldAABB(txB, colB), normal, penetration);
    }
    else if (typeA == ColliderType::Sphere && typeB == ColliderType::Sphere)
    {
        hit = SolveSphereSphere(colA.worldCenter, colA.worldRadius, colB.worldCenter, colB.worldRadius,
                                normal, penetration);
    }
    else if (typeA == ColliderType::Sphere && typeB == ColliderType::Box)
    {
        hit = SolveSphereAABB(colA.worldCenter, colA.worldRadius, ComputeWorldAABB(txB, colB), normal, penetration);
    }
    else if (typeA == ColliderType::Box && typeB == ColliderType::Sphere)
    {
        hit = SolveSphereAABB(colB.worldCenter, colB.worldRadius, ComputeWorldAABB(txA, colA), normal, penetration);
        normal = normal * -1.0f;
    }
    else if (typeA == ColliderType::Sphere && typeB == ColliderType::Capsule)
    {
        hit = SolveSphereCapsule(colA.worldCenter, colA.worldRadius, ComputeWorldCapsule(txB, colB), normal, penetration);
    }
    else if (typeA == ColliderType::Capsule && typeB == ColliderType::Sphere)
    {
        hit = SolveSphereCapsule(colB.worldCenter, colB.worldRadius, ComputeWorldCapsule(txA, colA), normal, penetration);
        normal = normal * -1.0f;
    }
    else if (typeA == ColliderType::Capsule && typeB == ColliderType::Capsule)
    {
        hit = SolveCapsuleCapsule(ComputeWorldCapsule(txA, colA), ComputeWorldCapsule(txB, colB), normal, penetration);
    }
    else if (typeA == ColliderType::Sphere && typeB == ColliderType::Plane)
    {
        hit = SolveSphereOBB(colA.worldCenter,
                             colA.worldRadius,
                             ComputeWorldOrientedPlaneBox(txB, colB),
                             normal,
                             penetration);
    }
    else if (typeA == ColliderType::Plane && typeB == ColliderType::Sphere)
    {
        hit = SolveSphereOBB(colB.worldCenter,
                             colB.worldRadius,
                             ComputeWorldOrientedPlaneBox(txA, colA),
                             normal,
                             penetration);
        normal = normal * -1.0f;
    }
    else if (typeA == ColliderType::Capsule && typeB == ColliderType::Box)
    {
        hit = SolveCapsuleOBB(ComputeWorldCapsule(txA, colA), ComputeWorldOrientedBox(txB, colB), normal, penetration);
    }
    else if (typeA == ColliderType::Box && typeB == ColliderType::Capsule)
    {
        hit = SolveCapsuleOBB(ComputeWorldCapsule(txB, colB), ComputeWorldOrientedBox(txA, colA), normal, penetration);
        normal = normal * -1.0f;
    }
    else if (typeA == ColliderType::Capsule && typeB == ColliderType::Plane)
    {
        hit = SolveCapsuleOBB(ComputeWorldCapsule(txA, colA),
                              ComputeWorldOrientedPlaneBox(txB, colB),
                              normal,
                              penetration);
    }
    else if (typeA == ColliderType::Plane && typeB == ColliderType::Capsule)
    {
        hit = SolveCapsuleOBB(ComputeWorldCapsule(txB, colB),
                              ComputeWorldOrientedPlaneBox(txA, colA),
                              normal,
                              penetration);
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

    // Normalize manifold convention: contact normal must point from A to B.
    // Several shape-pair helpers compute normals in local "shape-vs-box" space
    // and can return opposite orientation; inconsistent normal direction causes
    // positional correction and normal-impulse sign flips (visible jitter).
    const Vec3 toB = Vec3(colB.worldCenter - colA.worldCenter);
    if (toB.LengthSquared() > kEpsilon && normal.Dot(toB) < 0.0f)
    {
        normal = normal * -1.0f;
    }

    outContact.entityA = entityA;
    outContact.entityB = entityB;
    outContact.normal = normal;
    outContact.penetration = penetration;
    outContact.trigger = colA.isTrigger || colB.isTrigger;
    return true;
}

} // namespace Genesis::Physics
