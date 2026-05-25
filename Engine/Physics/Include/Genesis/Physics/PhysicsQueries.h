#pragma once

/// @file PhysicsQueries.h
/// @brief Physics world queries for gameplay systems.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/Ray.h>
#include <Genesis/ECS/Entity.h>

namespace Genesis::ECS
{
class Registry;
}

namespace Genesis::Physics
{

class UniformGridBroadphase;

struct PhysicsQueryFilter
{
    u32 mask = 0xFFFFFFFFu;
    bool includeTriggers = false;
    ECS::Entity excludeEntity = ECS::Entity::Invalid();
    ECS::Entity excludeEntitySecondary = ECS::Entity::Invalid();
};

struct RaycastHit
{
    ECS::Entity entity = ECS::Entity::Invalid();
    Vec3 point = Vec3::Zero();
    Vec3 normal = Vec3::Up();
    f32 distance = 0.0f;
};

struct SweepHit
{
    ECS::Entity entity = ECS::Entity::Invalid();
    Vec3 point = Vec3::Zero();
    Vec3 normal = Vec3::Up();
    f32 fraction = 1.0f;
    f32 penetration = 0.0f;
    bool startOverlap = false;
};

void BeginQueryBroadphaseContext(const UniformGridBroadphase* broadphase);
void EndQueryBroadphaseContext();
void ClearQueryCaches();

[[nodiscard]] bool Raycast(
    ECS::Registry& registry,
    const Ray& ray,
    f32 maxDistance,
    const PhysicsQueryFilter& filter,
    RaycastHit& outHit);

[[nodiscard]] inline bool Raycast(
    ECS::Registry& registry,
    const Ray& ray,
    f32 maxDistance,
    u32 mask,
    RaycastHit& outHit)
{
    PhysicsQueryFilter filter{};
    filter.mask = mask;
    return Raycast(registry, ray, maxDistance, filter, outHit);
}

[[nodiscard]] bool OverlapSphere(
    ECS::Registry& registry,
    Vec3 center,
    f32 radius,
    const PhysicsQueryFilter& filter,
    ECS::Entity& outEntity);

[[nodiscard]] bool SweepCapsule(
    ECS::Registry& registry,
    Vec3 capsuleCenter,
    f32 capsuleHalfHeight,
    f32 capsuleRadius,
    Vec3 direction,
    f32 distance,
    const PhysicsQueryFilter& filter,
    SweepHit& outHit);

} // namespace Genesis::Physics
