#pragma once

/// @file TransformSystem.h
/// @brief Flat hierarchy transform update ECS system.
/// @details Updates local/world matrices in depth order using parent entity
///          handles. Designed for batch-friendly scene transform evaluation.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/Vec3.h>
#include <Genesis/Core/Math/Quat.h>
#include <Genesis/Core/Math/Mat4x4.h>
#include <Genesis/ECS/Entity.h>
#include <Genesis/ECS/System.h>

namespace Genesis::Scene
{

void EvaluateTransformHierarchyImmediate(ECS::Registry& registry);

/// @brief ECS transform component for local + world transform state.
struct TransformComponent
{
    Vec3        localPosition = Vec3::Zero();
    Quat        localRotation = Quat::Identity();
    Vec3        localScale    = Vec3::One();
    ECS::Entity parent        = ECS::Entity::Invalid();

    Mat4x4 localMatrix = Mat4x4::Identity();
    Mat4x4 worldMatrix = Mat4x4::Identity();

    bool dirty = true;
    u32  version = 0;
    u16  hierarchyDepth = 0;
};

/// @brief ECS system that computes transform hierarchy in batch order.
class TransformSystem final : public ECS::System
{
public:
    TransformSystem();

    void Initialize() override;
    void Shutdown() override;
    void Update(f32 deltaTime, ECS::Registry& registry, ECS::CommandBuffer& commandBuffer) override;
};

} // namespace Genesis::Scene
