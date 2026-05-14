#pragma once

/// @file PhysicsComponents.h
/// @brief ECS physics components for broadphase/narrowphase/resolution/query systems.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/AABB.h>
#include <Genesis/Core/Math/Quat.h>
#include <Genesis/ECS/Entity.h>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/vec3.hpp>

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

enum class BodyType : u8
{
    Static = 0,
    Dynamic = 1,
    Kinematic = 2,
};

enum class BodyInterpolation : u8
{
    None = 0,
    Interpolate = 1,
    Extrapolate = 2,
};

enum Layer : u32
{
    Layer_Default   = 1u << 0u,
    Layer_World     = 1u << 1u,
    Layer_Character = 1u << 2u,
    Layer_Dynamic   = 1u << 3u,
    Layer_Trigger   = 1u << 4u,
};

struct LayerComponent
{
    u32 layer = Layer_Default;
    u32 mask = 0xFFFFFFFFu;
};

[[nodiscard]] inline bool IsSingleLayerBit(u32 layer)
{
    return layer != 0u && (layer & (layer - 1u)) == 0u;
}

[[nodiscard]] inline u32 FirstLayerBitFromMask(u32 mask)
{
    if (mask == 0u)
    {
        return 0u;
    }

    return mask & (~mask + 1u);
}

[[nodiscard]] inline u32 NormalizeLayerBit(u32 layer)
{
    if (layer == 0u)
    {
        return Layer_Default;
    }

    if (IsSingleLayerBit(layer))
    {
        return layer;
    }

    const u32 firstSetBit = FirstLayerBitFromMask(layer);
    return firstSetBit != 0u ? firstSetBit : Layer_Default;
}

[[nodiscard]] inline bool CanCollide(const LayerComponent& a, const LayerComponent& b)
{
    const u32 layerA = NormalizeLayerBit(a.layer);
    const u32 layerB = NormalizeLayerBit(b.layer);
    return (a.mask & layerB) != 0u
        && (b.mask & layerA) != 0u;
}

struct PhysicsBodyComponent
{
    f32 mass = 1.0f;
    f32 inverseMass = 1.0f;
    f32 friction = 0.5f;
    f32 linearDamping = 0.01f;
    f32 angularDamping = 0.05f;
    glm::vec3 velocity = glm::vec3(0.0f);
    glm::vec3 angularVelocity = glm::vec3(0.0f);
    BodyType bodyType = BodyType::Dynamic;
    BodyInterpolation interpolation = BodyInterpolation::None;
    bool useGravity = true;
    bool isSleeping = false;
    f32 sleepTimer = 0.0f;

    Vec3 previousSimPosition = Vec3::Zero();
    Quat previousSimRotation = Quat::Identity();
    Vec3 currentSimPosition = Vec3::Zero();
    Quat currentSimRotation = Quat::Identity();
    bool interpolationStateInitialized = false;
    bool presentationApplied = false;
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
    LayerComponent layers{};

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
    return CanCollide(a.layers, b.layers);
}

[[nodiscard]] inline bool IsStaticBody(const PhysicsBodyComponent& body)
{
    return body.bodyType == BodyType::Static;
}

[[nodiscard]] inline bool IsDynamicBody(const PhysicsBodyComponent& body)
{
    return body.bodyType == BodyType::Dynamic;
}

[[nodiscard]] inline bool IsKinematicBody(const PhysicsBodyComponent& body)
{
    return body.bodyType == BodyType::Kinematic;
}

/// @brief Recomputes inverse mass from current body type and mass.
/// @details Call this after external mass/body-type edits to keep updates fast.
inline void UpdateInverseMass(PhysicsBodyComponent& body)
{
    if (!IsDynamicBody(body) || body.mass <= 0.0f)
    {
        body.inverseMass = 0.0f;
        return;
    }

    body.inverseMass = 1.0f / body.mass;
}

/// @brief Adds a force contribution as velocity delta for the current simulation step.
/// @details ECS systems typically scale forces by `deltaTime` before calling this helper.
inline void ApplyForce(PhysicsBodyComponent& body, const glm::vec3& force)
{
    if (!IsDynamicBody(body))
    {
        return;
    }

    body.isSleeping = false;
    body.sleepTimer = 0.0f;

    if (body.inverseMass <= 0.0f)
    {
        UpdateInverseMass(body);
    }

    body.velocity += force * body.inverseMass;
}

/// @brief Instantly changes linear velocity by impulse.
inline void ApplyImpulse(PhysicsBodyComponent& body, const glm::vec3& impulse)
{
    if (!IsDynamicBody(body))
    {
        return;
    }

    body.isSleeping = false;
    body.sleepTimer = 0.0f;

    if (body.inverseMass <= 0.0f)
    {
        UpdateInverseMass(body);
    }

    body.velocity += impulse * body.inverseMass;
}

/// @brief Adds torque contribution as angular velocity delta.
/// @details Uses inverse mass as a lightweight stand-in until inertia tensors are introduced.
inline void ApplyTorque(PhysicsBodyComponent& body, const glm::vec3& torque)
{
    if (!IsDynamicBody(body))
    {
        return;
    }

    body.isSleeping = false;
    body.sleepTimer = 0.0f;

    if (body.inverseMass <= 0.0f)
    {
        UpdateInverseMass(body);
    }

    body.angularVelocity += torque * body.inverseMass;
}

/// @brief Instantly changes angular velocity by angular impulse.
inline void ApplyAngularImpulse(PhysicsBodyComponent& body, const glm::vec3& angularImpulse)
{
    if (!IsDynamicBody(body))
    {
        return;
    }

    body.isSleeping = false;
    body.sleepTimer = 0.0f;

    if (body.inverseMass <= 0.0f)
    {
        UpdateInverseMass(body);
    }

    body.angularVelocity += angularImpulse * body.inverseMass;
}

} // namespace Genesis::Physics
