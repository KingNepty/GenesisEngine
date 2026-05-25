#include <Genesis/Physics/PhysicsBroadphase.h>

#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/Scene/ActiveComponent.h>
#include <Genesis/Scene/TransformSystem.h>
#include <Genesis/Physics/PhysicsComponents.h>
#include <Genesis/Physics/PhysicsNarrowphase.h>

#include <algorithm>
#include <cmath>

namespace Genesis::Physics
{

namespace
{
[[nodiscard]] bool BoundsApproxEqual(const AABB& a, const AABB& b)
{
    return a.min.ApproxEqual(b.min) && a.max.ApproxEqual(b.max);
}

[[nodiscard]] bool IsSimulationBody(const PhysicsBodyComponent* body)
{
    return body != nullptr && !IsStaticBody(*body);
}
}

UniformGridBroadphase::CellKey UniformGridBroadphase::ToCell(const Vec3& worldPoint) const
{
    const f32 inv = 1.0f / std::max(m_cellSize, 0.001f);
    return CellKey{
        static_cast<i32>(std::floor(worldPoint.x * inv)),
        static_cast<i32>(std::floor(worldPoint.y * inv)),
        static_cast<i32>(std::floor(worldPoint.z * inv)),
    };
}

void UniformGridBroadphase::CollectEntitiesOverlappingAABB(const AABB& bounds,
                                                           std::vector<ECS::Entity>& outEntities) const
{
    outEntities.clear();

    if (m_entityStates.empty())
    {
        return;
    }

    ++m_queryStamp;
    if (m_queryStamp == 0u)
    {
        m_queryVisitedStamp.clear();
        m_queryStamp = 1u;
    }

    auto appendUnique = [this, &outEntities](ECS::Entity entity)
    {
        if (!entity.IsValid())
        {
            return;
        }

        const auto [it, _] = m_queryVisitedStamp.emplace(entity, 0u);
        if (it->second == m_queryStamp)
        {
            return;
        }

        it->second = m_queryStamp;
        outEntities.push_back(entity);
    };

    const CellRange range{
        .min = ToCell(bounds.min),
        .max = ToCell(bounds.max),
    };

    for (i32 z = range.min.z; z <= range.max.z; ++z)
    {
        for (i32 y = range.min.y; y <= range.max.y; ++y)
        {
            for (i32 x = range.min.x; x <= range.max.x; ++x)
            {
                const auto it = m_cells.find(CellKey{x, y, z});
                if (it == m_cells.end())
                {
                    continue;
                }

                for (ECS::Entity entity : it->second)
                {
                    appendUnique(entity);
                }
            }
        }
    }

    for (ECS::Entity entity : m_globalEntities)
    {
        appendUnique(entity);
    }
}

void UniformGridBroadphase::AddEntityToRange(ECS::Entity entity, const CellRange& range)
{
    for (i32 z = range.min.z; z <= range.max.z; ++z)
    {
        for (i32 y = range.min.y; y <= range.max.y; ++y)
        {
            for (i32 x = range.min.x; x <= range.max.x; ++x)
            {
                m_cells[CellKey{x, y, z}].push_back(entity);
            }
        }
    }
}

void UniformGridBroadphase::RemoveEntityFromRange(ECS::Entity entity, const CellRange& range)
{
    for (i32 z = range.min.z; z <= range.max.z; ++z)
    {
        for (i32 y = range.min.y; y <= range.max.y; ++y)
        {
            for (i32 x = range.min.x; x <= range.max.x; ++x)
            {
                const CellKey key{x, y, z};
                auto it = m_cells.find(key);
                if (it == m_cells.end())
                {
                    continue;
                }

                std::vector<ECS::Entity>& entities = it->second;
                const auto removeIt = std::remove(entities.begin(), entities.end(), entity);
                if (removeIt != entities.end())
                {
                    entities.erase(removeIt, entities.end());
                }

                if (entities.empty())
                {
                    m_cells.erase(it);
                }
            }
        }
    }
}

bool UniformGridBroadphase::CellRangeEqual(const CellRange& a, const CellRange& b) const
{
    return a.min == b.min && a.max == b.max;
}

usize UniformGridBroadphase::CellRangeVolume(const CellRange& range) const
{
    const i64 dx = static_cast<i64>(range.max.x) - static_cast<i64>(range.min.x) + 1ll;
    const i64 dy = static_cast<i64>(range.max.y) - static_cast<i64>(range.min.y) + 1ll;
    const i64 dz = static_cast<i64>(range.max.z) - static_cast<i64>(range.min.z) + 1ll;
    if (dx <= 0 || dy <= 0 || dz <= 0)
    {
        return 0;
    }

    return static_cast<usize>(dx * dy * dz);
}

void UniformGridBroadphase::Rebuild(ECS::Registry& registry)
{
    m_staleEntities.clear();
    bool pairsDirty = false;

    for (const auto& [entity, state] : m_entityStates)
    {
        if (!registry.IsAlive(entity)
            || !registry.HasComponent<PhysicsColliderComponent>(entity)
            || !Scene::IsEntityActiveInHierarchy(entity, registry))
        {
            if (!state.isGlobal)
            {
                RemoveEntityFromRange(entity, state.range);
            }
            m_staleEntities.push_back(entity);
            pairsDirty = true;
        }
    }
    for (ECS::Entity entity : m_staleEntities)
    {
        m_entityStates.erase(entity);
    }

    const bool hadGlobalEntities = !m_globalEntities.empty();

    ECS::Query<ECS::Read<Scene::TransformComponent>, ECS::Write<PhysicsColliderComponent>> query(registry);
    query.ForEachWithEntity([this, &registry, &pairsDirty, hadGlobalEntities](ECS::Entity entity,
                                              const Scene::TransformComponent& tx,
                                              PhysicsColliderComponent& collider)
    {
        const bool participatesInSimulation = IsSimulationBody(registry.TryGetComponent<PhysicsBodyComponent>(entity));

        if (!Scene::IsEntityActiveInHierarchy(entity, registry))
        {
            auto existing = m_entityStates.find(entity);
            if (existing != m_entityStates.end())
            {
                if (!existing->second.isGlobal)
                {
                    RemoveEntityFromRange(entity, existing->second.range);
                }
                m_entityStates.erase(existing);
                pairsDirty = true;
            }
            return;
        }

        // Skip entities whose transform version hasn't changed since last rebuild.
        // Their cell range (or global status) and world bounds are still valid.
        const auto existing = m_entityStates.find(entity);
        if (existing != m_entityStates.end())
        {
            if (existing->second.participatesInSimulation != participatesInSimulation)
            {
                existing->second.participatesInSimulation = participatesInSimulation;
                pairsDirty = true;
            }

            if (!collider.dirty && existing->second.syncedTransformVersion == tx.version)
            {
                return;
            }
        }

        SyncColliderWorldData(tx, collider);
        const AABB bounds = ComputeWorldAABB(tx, collider);
        const CellRange newRange{
            .min = ToCell(bounds.min),
            .max = ToCell(bounds.max),
        };
        const bool newIsGlobal = CellRangeVolume(newRange) > kMaxCellsPerEntityInGrid;

        if (existing == m_entityStates.end())
        {
            if (!newIsGlobal)
            {
                AddEntityToRange(entity, newRange);
            }
            m_entityStates.emplace(entity, EntityBroadphaseState{
                .range = newRange,
                .isGlobal = newIsGlobal,
                .participatesInSimulation = participatesInSimulation,
                .syncedTransformVersion = tx.version,
                .worldBounds = bounds,
            });
            pairsDirty = true;
        }
        else if (!CellRangeEqual(existing->second.range, newRange)
                 || existing->second.isGlobal != newIsGlobal)
        {
            if (!existing->second.isGlobal)
            {
                RemoveEntityFromRange(entity, existing->second.range);
            }
            if (!newIsGlobal)
            {
                AddEntityToRange(entity, newRange);
            }
            existing->second.range = newRange;
            existing->second.isGlobal = newIsGlobal;
            existing->second.participatesInSimulation = participatesInSimulation;
            existing->second.syncedTransformVersion = tx.version;
            existing->second.worldBounds = bounds;
            pairsDirty = true;
        }
        else
        {
            const bool boundsChanged = !BoundsApproxEqual(existing->second.worldBounds, bounds);
            existing->second.participatesInSimulation = participatesInSimulation;
            existing->second.syncedTransformVersion = tx.version;
            existing->second.worldBounds = bounds;
            if (boundsChanged && (hadGlobalEntities || newIsGlobal))
            {
                pairsDirty = true;
            }
        }
    });

    if (!pairsDirty)
    {
        return;
    }

    m_globalEntities.clear();
    m_globalEntities.reserve(m_entityStates.size());
    for (const auto& [entity, state] : m_entityStates)
    {
        if (state.isGlobal)
        {
            m_globalEntities.push_back(entity);
        }
    }

    m_emittedPairKeys.clear();
    for (auto& [cell, entities] : m_cells)
    {
        (void)cell;
        const usize n = entities.size();
        for (usize i = 0; i < n; ++i)
        {
            for (usize j = i + 1; j < n; ++j)
            {
                ECS::Entity a = entities[i];
                ECS::Entity b = entities[j];
                const auto stateA = m_entityStates.find(a);
                const auto stateB = m_entityStates.find(b);
                if (stateA == m_entityStates.end()
                    || stateB == m_entityStates.end()
                    || (!stateA->second.participatesInSimulation && !stateB->second.participatesInSimulation))
                {
                    continue;
                }

                if (b.index < a.index)
                {
                    std::swap(a, b);
                }

                const u64 key = (static_cast<u64>(a.index) << 32ull) | static_cast<u64>(b.index);
                m_emittedPairKeys.push_back(key);
            }
        }
    }

    for (ECS::Entity globalEntity : m_globalEntities)
    {
        const auto globalIt = m_entityStates.find(globalEntity);
        if (globalIt == m_entityStates.end())
        {
            continue;
        }

        const AABB& globalBounds = globalIt->second.worldBounds;

        for (const auto& [entity, state] : m_entityStates)
        {
            if (entity == globalEntity)
            {
                continue;
            }

            if (!globalIt->second.participatesInSimulation && !state.participatesInSimulation)
            {
                continue;
            }

            // AABB early-out: skip if entity bounds don't overlap global bounds.
            if (globalBounds.IsValid() && state.worldBounds.IsValid()
                && !globalBounds.Intersects(state.worldBounds))
            {
                continue;
            }

            ECS::Entity a = globalEntity;
            ECS::Entity b = entity;
            if (b.index < a.index)
            {
                std::swap(a, b);
            }

            const u64 key = (static_cast<u64>(a.index) << 32ull) | static_cast<u64>(b.index);
            m_emittedPairKeys.push_back(key);
        }
    }

    // Deduplicate and emit candidates in a single sort+unique pass.
    std::sort(m_emittedPairKeys.begin(), m_emittedPairKeys.end());
    const auto uniqueEnd = std::unique(m_emittedPairKeys.begin(), m_emittedPairKeys.end());
    m_candidates.clear();
    m_candidates.reserve(static_cast<usize>(std::distance(m_emittedPairKeys.begin(), uniqueEnd)));
    for (auto it = m_emittedPairKeys.begin(); it != uniqueEnd; ++it)
    {
        const u64 key = *it;
        m_candidates.push_back(BroadphaseCandidate{
            ECS::Entity{static_cast<u32>(key >> 32ull), 0u},
            ECS::Entity{static_cast<u32>(key & 0xFFFFFFFFull), 0u}});
    }
}

} // namespace Genesis::Physics
