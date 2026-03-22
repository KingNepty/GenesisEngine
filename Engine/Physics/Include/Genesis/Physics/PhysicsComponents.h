#pragma once

/// @file PhysicsComponents.h
/// @brief ECS physics components for broadphase/narrowphase/resolution/query systems.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/AABB.h>
#include <Genesis/ECS/Entity.h>

namespace Genesis::Physics
{

enum class ColliderType : u8
{
    Box,
    Sphere,
    Capsule,
    Plane,
    Mesh,
};

struct PhysicsBodyComponent
{
    f32 mass = 1.0f;
    f32 inverseMass = 1.0f;
    Vec3 linearVelocity = Vec3::Zero();
    f32 restitution = 0.0f;
    bool kinematic = false;
    bool useGravity = true;
};

struct ColliderComponent
{
    ColliderType type = ColliderType::Box;

    // LOCAL (authoring).
    Vec3 centerOffset = Vec3(0.0f);
    Vec3 halfExtents = Vec3(0.5f);
    f32 radius = 0.5f;
    f32 height = 2.0f;

    // Common.
    bool isTrigger = false;
    u32 layerMask = 0xFFFFFFFFu;

    // Plane support: half extents on local XZ (y is thickness).
    Vec3 planeExtents = Vec3(0.5f, 0.05f, 0.5f);

    // Optional mesh-driven local bounds if provided by authoring tools.
    bool useMeshBounds = false;
    Vec3 meshBoundsHalfExtents = Vec3(0.5f);
    char meshRuntimePath[512] = {};

    // WORLD (computed).
    Vec3 worldCenter = Vec3::Zero();
    Vec3 worldHalfExtents = Vec3(0.5f);
    f32 worldRadius = 0.5f;
    f32 worldHeight = 2.0f;
    AABB worldBounds = AABB::FromCenterExtents(Vec3::Zero(), Vec3(0.5f));

    bool dirty = true;
    u32 syncedTransformVersion = 0;
};

using PhysicsColliderComponent = ColliderComponent;

struct ContactPairComponent
{
    ECS::Entity other = ECS::Entity::Invalid();
    Vec3 normal = Vec3::Up();
    f32 penetration = 0.0f;
    bool trigger = false;
};

[[nodiscard]] inline bool LayersCanCollide(const ColliderComponent& a, const ColliderComponent& b)
{
    return (a.layerMask & b.layerMask) != 0u;
}

} // namespace Genesis::Physics
