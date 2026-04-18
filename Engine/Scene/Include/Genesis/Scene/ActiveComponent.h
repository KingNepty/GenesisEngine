/// @file ActiveComponent.h
/// @brief Entity-level activation state and hierarchy-aware activity helpers.

#pragma once

#include <Genesis/Core/Types.h>
#include <Genesis/ECS/Entity.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/Scene/TransformSystem.h>

namespace Genesis::Scene
{

struct ActiveComponent
{
    bool active = true;
};

[[nodiscard]] inline bool IsEntitySelfActive(ECS::Entity entity, ECS::Registry& registry)
{
    if (!entity.IsValid() || !registry.IsAlive(entity))
    {
        return false;
    }

    const ActiveComponent* active = registry.TryGetComponent<ActiveComponent>(entity);
    return (active == nullptr) || active->active;
}

[[nodiscard]] inline bool IsEntityActiveInHierarchy(ECS::Entity entity, ECS::Registry& registry)
{
    if (!entity.IsValid() || !registry.IsAlive(entity))
    {
        return false;
    }

    static constexpr u32 kMaxHierarchyDepth = 1024u;

    ECS::Entity current = entity;
    for (u32 depth = 0; depth < kMaxHierarchyDepth && current.IsValid(); ++depth)
    {
        const ActiveComponent* active = registry.TryGetComponent<ActiveComponent>(current);
        if (active != nullptr && !active->active)
        {
            return false;
        }

        const TransformComponent* tx = registry.TryGetComponent<TransformComponent>(current);
        if (tx == nullptr || !tx->parent.IsValid())
        {
            return true;
        }

        if (!registry.IsAlive(tx->parent))
        {
            return false;
        }

        current = tx->parent;
    }

    return false;
}

} // namespace Genesis::Scene
