#pragma once

/// @file PhysicsNarrowphase.h
/// @brief Primitive narrowphase contact tests for minimum-viable gameplay physics.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/AABB.h>
#include <Genesis/ECS/Entity.h>
#include <Genesis/Scene/TransformSystem.h>
#include <Genesis/Physics/PhysicsComponents.h>

namespace Genesis::Physics
{

struct Capsule
{
    Vec3 pointA = Vec3::Zero();
    Vec3 pointB = Vec3::Up();
    f32 radius = 0.4f;
};

struct ContactManifold
{
    ECS::Entity entityA = ECS::Entity::Invalid();
    ECS::Entity entityB = ECS::Entity::Invalid();
    Vec3 normal = Vec3::Up();
    f32 penetration = 0.0f;
    bool trigger = false;
};

void SyncColliderWorldData(const Scene::TransformComponent& tx, ColliderComponent& collider);

[[nodiscard]] AABB ComputeWorldAABB(const Scene::TransformComponent& tx, const ColliderComponent& collider);
[[nodiscard]] Capsule ComputeWorldCapsule(const Scene::TransformComponent& tx, const ColliderComponent& collider);

[[nodiscard]] bool ComputeContact(
    ECS::Entity entityA,
    const Scene::TransformComponent& txA,
    const ColliderComponent& colA,
    ECS::Entity entityB,
    const Scene::TransformComponent& txB,
    const ColliderComponent& colB,
    ContactManifold& outContact);

} // namespace Genesis::Physics
