#include <Genesis/Physics/PhysicsQueries.h>

#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/Scene/TransformSystem.h>
#include <Genesis/Physics/PhysicsComponents.h>
#include <Genesis/Physics/PhysicsNarrowphase.h>
#include <Genesis/Core/Log/Log.h>

#include <chrono>
#include <limits>

namespace Genesis::Physics
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Physics;
static constexpr i32 kSweepSteps = 6;

[[nodiscard]] static bool PassesFilter(const PhysicsColliderComponent& collider, const PhysicsQueryFilter& filter)
{
    if ((filter.mask & collider.layerMask) == 0u)
    {
        return false;
    }
    if (!filter.includeTriggers && collider.isTrigger)
    {
        return false;
    }
    return true;
}
} // namespace

bool Raycast(
    ECS::Registry& registry,
    const Ray& ray,
    f32 maxDistance,
    const PhysicsQueryFilter& filter,
    RaycastHit& outHit)
{
    const auto startTime = std::chrono::high_resolution_clock::now();
    bool found = false;
    f32 bestDistance = maxDistance;

    const Vec3 rayDir = Vec3(ray.direction).NormalizedSafe();
    const Vec3 rayInv(
        rayDir.x != 0.0f ? (1.0f / rayDir.x) : kF32Max,
        rayDir.y != 0.0f ? (1.0f / rayDir.y) : kF32Max,
        rayDir.z != 0.0f ? (1.0f / rayDir.z) : kF32Max);

    ECS::Query<ECS::Read<Scene::TransformComponent>, ECS::Write<PhysicsColliderComponent>> query(registry);
    query.ForEachWithEntity([&](ECS::Entity entity,
                                const Scene::TransformComponent& tx,
                                PhysicsColliderComponent& collider)
    {
        if (!PassesFilter(collider, filter))
        {
            return;
        }

        SyncColliderWorldData(tx, collider);

        const AABB bounds = ComputeWorldAABB(tx, collider);
        f32 tMin = 0.0f;
        f32 tMax = 0.0f;
        if (!bounds.IntersectsRay(ray.origin, rayInv, tMin, tMax))
        {
            return;
        }

        if (tMin < 0.0f)
        {
            tMin = tMax;
        }
        if (tMin < 0.0f || tMin > bestDistance)
        {
            return;
        }

        bestDistance = tMin;
        outHit.entity = entity;
        outHit.distance = tMin;
        outHit.point = ray.PointAt(tMin);
        outHit.normal = Vec3(outHit.point - bounds.Center()).NormalizedSafe();
        found = true;
    });

    static u32 s_raycastFrames = 0;
    static f64 s_raycastMs = 0.0;
    ++s_raycastFrames;
    s_raycastMs += std::chrono::duration<f64, std::milli>(std::chrono::high_resolution_clock::now() - startTime).count();
    if (s_raycastFrames >= 240u)
    {
        GEN_LOG_INFO(kLogCategory, "[PhysicsQueries::Raycast] avg=%.4f ms", s_raycastMs / static_cast<f64>(s_raycastFrames));
        s_raycastFrames = 0;
        s_raycastMs = 0.0;
    }

    return found;
}

bool OverlapSphere(
    ECS::Registry& registry,
    Vec3 center,
    f32 radius,
    const PhysicsQueryFilter& filter,
    ECS::Entity& outEntity)
{
    const auto startTime = std::chrono::high_resolution_clock::now();
    const f32 radiusSq = radius * radius;
    ECS::Query<ECS::Read<Scene::TransformComponent>, ECS::Write<PhysicsColliderComponent>> query(registry);
    query.ForEachWithEntity([&](ECS::Entity entity,
                                const Scene::TransformComponent& tx,
                                PhysicsColliderComponent& collider)
    {
        if (outEntity.IsValid())
        {
            return;
        }
        if (!PassesFilter(collider, filter))
        {
            return;
        }

        SyncColliderWorldData(tx, collider);

        const AABB bounds = ComputeWorldAABB(tx, collider);
        if (bounds.DistanceSquared(center) <= radiusSq)
        {
            outEntity = entity;
        }
    });

    static u32 s_overlapFrames = 0;
    static f64 s_overlapMs = 0.0;
    ++s_overlapFrames;
    s_overlapMs += std::chrono::duration<f64, std::milli>(std::chrono::high_resolution_clock::now() - startTime).count();
    if (s_overlapFrames >= 240u)
    {
        GEN_LOG_INFO(kLogCategory, "[PhysicsQueries::OverlapSphere] avg=%.4f ms", s_overlapMs / static_cast<f64>(s_overlapFrames));
        s_overlapFrames = 0;
        s_overlapMs = 0.0;
    }

    return outEntity.IsValid();
}

bool SweepCapsule(
    ECS::Registry& registry,
    Vec3 capsuleCenter,
    f32 capsuleHalfHeight,
    f32 capsuleRadius,
    Vec3 direction,
    f32 distance,
    const PhysicsQueryFilter& filter,
    SweepHit& outHit)
{
    const auto startTime = std::chrono::high_resolution_clock::now();
    direction = direction.NormalizedSafe();
    if (distance <= 0.0f || direction.LengthSquared() <= kEpsilon)
    {
        return false;
    }

    bool found = false;
    f32 bestFraction = 1.0f;

    ECS::Query<ECS::Read<Scene::TransformComponent>, ECS::Write<PhysicsColliderComponent>> query(registry);
    query.ForEachWithEntity([&](ECS::Entity entity,
                                const Scene::TransformComponent& tx,
                                PhysicsColliderComponent& collider)
    {
        if (!PassesFilter(collider, filter))
        {
            return;
        }

        SyncColliderWorldData(tx, collider);

        for (i32 step = 1; step <= kSweepSteps; ++step)
        {
            const f32 fraction = static_cast<f32>(step) / static_cast<f32>(kSweepSteps);
            if (fraction >= bestFraction)
            {
                break;
            }

            Scene::TransformComponent tempTx{};
            tempTx.localPosition = capsuleCenter + direction * (distance * fraction);

            PhysicsColliderComponent tempCollider{};
            tempCollider.type = ColliderType::Capsule;
            tempCollider.radius = capsuleRadius;
            tempCollider.height = (capsuleHalfHeight + capsuleRadius) * 2.0f;
            tempCollider.layerMask = 0xFFFFFFFFu;
            SyncColliderWorldData(tempTx, tempCollider);

            ContactManifold manifold{};
            if (ComputeContact(ECS::Entity::Invalid(), tempTx, tempCollider, entity, tx, collider, manifold))
            {
                found = true;
                bestFraction = fraction;
                outHit.entity = entity;
                outHit.fraction = fraction;
                outHit.normal = manifold.normal;
                outHit.point = tempTx.localPosition;
                break;
            }
        }
    });

    static u32 s_sweepFrames = 0;
    static f64 s_sweepMs = 0.0;
    ++s_sweepFrames;
    s_sweepMs += std::chrono::duration<f64, std::milli>(std::chrono::high_resolution_clock::now() - startTime).count();
    if (s_sweepFrames >= 240u)
    {
        GEN_LOG_INFO(kLogCategory, "[PhysicsQueries::SweepCapsule] avg=%.4f ms", s_sweepMs / static_cast<f64>(s_sweepFrames));
        s_sweepFrames = 0;
        s_sweepMs = 0.0;
    }

    return found;
}

} // namespace Genesis::Physics
