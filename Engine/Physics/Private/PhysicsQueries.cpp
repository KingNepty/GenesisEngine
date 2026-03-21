#include <Genesis/Physics/PhysicsQueries.h>

#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/Scene/TransformSystem.h>
#include <Genesis/Physics/PhysicsComponents.h>
#include <Genesis/Physics/PhysicsNarrowphase.h>
#include <Genesis/Core/Log/Log.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>

namespace Genesis::Physics
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Physics;
static constexpr i32 kSweepMinSteps = 16;
static constexpr i32 kSweepMaxSteps = 64;
static constexpr f32 kSweepStepDistanceFactor = 0.5f;
static constexpr u32 kDebugLogInterval = 60u;
static constexpr f32 kStartOverlapPenetrationEpsilon = 0.0005f;

[[nodiscard]] static u32 ColliderTypeToIndex(ColliderType type)
{
    switch (type)
    {
        case ColliderType::Box: return 0u;
        case ColliderType::Sphere: return 1u;
        case ColliderType::Capsule: return 2u;
        case ColliderType::Plane: return 3u;
        default: return 0u;
    }
}

[[nodiscard]] static bool PassesFilter(ECS::Entity entity,
                                       const PhysicsColliderComponent& collider,
                                       const PhysicsQueryFilter& filter)
{
    if (filter.excludeEntity.IsValid() && entity == filter.excludeEntity)
    {
        return false;
    }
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
    u32 testedColliders = 0;
    u32 passedFilter = 0;
    u32 excludedSelf = 0;
    u32 typeCounts[4]{};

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
        ++testedColliders;
        ++typeCounts[ColliderTypeToIndex(collider.type)];

        if (filter.excludeEntity.IsValid() && entity == filter.excludeEntity)
        {
            ++excludedSelf;
        }
        if (!PassesFilter(entity, collider, filter))
        {
            return;
        }
        ++passedFilter;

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
    if (s_raycastFrames >= kDebugLogInterval)
    {
        GEN_LOG_INFO(
            kLogCategory,
            "[PhysicsQueries::Raycast] avg=%.4fms tested=%u passed=%u excludedSelf=%u types(B/S/C/P)=(%u/%u/%u/%u) found=%d closest=%.4f origin=(%.3f,%.3f,%.3f) dir=(%.3f,%.3f,%.3f) maxDist=%.3f",
            s_raycastMs / static_cast<f64>(s_raycastFrames),
            testedColliders,
            passedFilter,
            excludedSelf,
            typeCounts[0],
            typeCounts[1],
            typeCounts[2],
            typeCounts[3],
            found ? 1 : 0,
            found ? bestDistance : -1.0f,
            ray.origin.x,
            ray.origin.y,
            ray.origin.z,
            rayDir.x,
            rayDir.y,
            rayDir.z,
            maxDistance);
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
        if (!PassesFilter(entity, collider, filter))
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
    const Vec3 rawDirection = direction;
    direction = direction.NormalizedSafe();
    if (distance <= 0.0f || direction.LengthSquared() <= kEpsilon)
    {
        GEN_LOG_WARN(
            kLogCategory,
            "[PhysicsQueries::SweepCapsule] rejected invalid input center=(%.3f,%.3f,%.3f) dir=(%.3f,%.3f,%.3f) dist=%.6f",
            capsuleCenter.x,
            capsuleCenter.y,
            capsuleCenter.z,
            rawDirection.x,
            rawDirection.y,
            rawDirection.z,
            distance);
        return false;
    }

    bool found = false;
    f32 bestFraction = 1.0f;
    u32 testedColliders = 0;
    u32 passedFilter = 0;
    u32 excludedSelf = 0;
    u32 typeCounts[4]{};
    const f32 stepDistance = std::max(capsuleRadius * kSweepStepDistanceFactor, 0.01f);
    const i32 sweepSteps = std::clamp(
        static_cast<i32>(std::ceil(distance / stepDistance)),
        kSweepMinSteps,
        kSweepMaxSteps);

    ECS::Query<ECS::Read<Scene::TransformComponent>, ECS::Write<PhysicsColliderComponent>> query(registry);
    query.ForEachWithEntity([&](ECS::Entity entity,
                                const Scene::TransformComponent& tx,
                                PhysicsColliderComponent& collider)
    {
        ++testedColliders;
        ++typeCounts[ColliderTypeToIndex(collider.type)];

        if (filter.excludeEntity.IsValid() && entity == filter.excludeEntity)
        {
            ++excludedSelf;
        }
        if (!PassesFilter(entity, collider, filter))
        {
            return;
        }
        ++passedFilter;

        SyncColliderWorldData(tx, collider);

        // Handle start-overlap explicitly so callers don't miss grounded contacts
        // when the capsule begins touching/penetrating due to integration drift.
        {
            Scene::TransformComponent startTx{};
            startTx.localPosition = capsuleCenter;

            PhysicsColliderComponent startCollider{};
            startCollider.type = ColliderType::Capsule;
            startCollider.radius = capsuleRadius;
            startCollider.height = (capsuleHalfHeight + capsuleRadius) * 2.0f;
            startCollider.layerMask = 0xFFFFFFFFu;
            SyncColliderWorldData(startTx, startCollider);

            ContactManifold startManifold{};
            if (ComputeContact(ECS::Entity::Invalid(), startTx, startCollider, entity, tx, collider, startManifold))
            {
                if (startManifold.penetration <= kStartOverlapPenetrationEpsilon)
                {
                    // Ignore tiny touching/nearly-touching start contacts so short
                    // downward probes don't report grounded too early at fraction 0.
                    return;
                }

                found = true;
                bestFraction = 0.0f;
                outHit.entity = entity;
                outHit.fraction = 0.0f;
                outHit.normal = startManifold.normal;
                outHit.point = startTx.localPosition;
                return;
            }
        }

        for (i32 step = 1; step <= sweepSteps; ++step)
        {
            const f32 fraction = static_cast<f32>(step) / static_cast<f32>(sweepSteps);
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
    if (s_sweepFrames >= kDebugLogInterval)
    {
        const f32 closestHitDistance = found ? (distance * bestFraction) : -1.0f;
      //  GEN_LOG_INFO(
      //      kLogCategory,
      //      "[PhysicsQueries::SweepCapsule] avg=%.4fms tested=%u passed=%u excludedSelf=%u types(B/S/C/P)=(%u/%u/%u/%u) found=%d closest=%.4f center=(%.3f,%.3f,%.3f) dir=(%.3f,%.3f,%.3f) dist=%.3f",
      //      s_sweepMs / static_cast<f64>(s_sweepFrames),
      //      testedColliders,
      //      passedFilter,
      //      excludedSelf,
      //      typeCounts[0],
      //      typeCounts[1],
      //      typeCounts[2],
      //      typeCounts[3],
      //      found ? 1 : 0,
      //      closestHitDistance,
      //      capsuleCenter.x,
      //      capsuleCenter.y,
      //      capsuleCenter.z,
      //      direction.x,
      //      direction.y,
      //      direction.z,
      //      distance);
        s_sweepFrames = 0;
        s_sweepMs = 0.0;
    }

    return found;
}

} // namespace Genesis::Physics
