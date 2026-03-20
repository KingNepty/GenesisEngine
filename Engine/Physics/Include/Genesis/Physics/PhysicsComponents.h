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

    // Common.
    bool isTrigger = false;
    u32 layerMask = 0xFFFFFFFFu;

    // Box.
    Vec3 halfExtents = Vec3(0.5f);

    // Sphere / Capsule.
    f32 radius = 0.5f;

    // Capsule full height.
    f32 height = 2.0f;

    // Plane support: extents on local XZ (y is thickness).
    Vec3 planeExtents = Vec3(5.0f, 0.05f, 5.0f);

    // Optional offset from entity transform.
    Vec3 centerOffset = Vec3(0.0f);

    // Optional mesh-driven local bounds if provided by authoring tools.
    bool useMeshBounds = false;
    Vec3 meshBoundsHalfExtents = Vec3(0.5f);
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
