#include <Genesis/Physics/PhysicsBroadphase.h>

#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/Scene/ActiveComponent.h>
#include <Genesis/Scene/TransformSystem.h>
#include <Genesis/Physics/PhysicsComponents.h>
#include <Genesis/Physics/PhysicsNarrowphase.h>
#include <Genesis/Core/Log/Log.h>

#include <algorithm>
#include <chrono>
#include <cmath>

namespace Genesis::Physics
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Physics;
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
    const auto startTime = std::chrono::high_resolution_clock::now();

    m_candidates.clear();
    m_staleEntities.clear();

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
        }
    }
    for (ECS::Entity entity : m_staleEntities)
    {
        m_entityStates.erase(entity);
    }

    ECS::Query<ECS::Read<Scene::TransformComponent>, ECS::Write<PhysicsColliderComponent>> query(registry);
    query.ForEachWithEntity([this, &registry](ECS::Entity entity,
                                              const Scene::TransformComponent& tx,
                                              PhysicsColliderComponent& collider)
    {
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
            }
            return;
        }

        SyncColliderWorldData(tx, collider);
        const AABB bounds = ComputeWorldAABB(tx, collider);
        const CellRange newRange{
            .min = ToCell(bounds.min),
            .max = ToCell(bounds.max),
        };
        const bool newIsGlobal = CellRangeVolume(newRange) > kMaxCellsPerEntityInGrid;

        const auto existing = m_entityStates.find(entity);
        if (existing == m_entityStates.end())
        {
            if (!newIsGlobal)
            {
                AddEntityToRange(entity, newRange);
            }
            m_entityStates.emplace(entity, EntityBroadphaseState{.range = newRange, .isGlobal = newIsGlobal});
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
        }
    });

    m_globalEntities.clear();
    m_globalEntities.reserve(m_entityStates.size());
    for (const auto& [entity, state] : m_entityStates)
    {
        if (state.isGlobal)
        {
            m_globalEntities.push_back(entity);
        }
    }

    m_emittedPairs.clear();
    for (auto& [cell, entities] : m_cells)
    {
        (void)cell;
        for (usize i = 0; i < entities.size(); ++i)
        {
            for (usize j = i + 1; j < entities.size(); ++j)
            {
                ECS::Entity a = entities[i];
                ECS::Entity b = entities[j];
                if (b.index < a.index)
                {
                    std::swap(a, b);
                }

                const u64 key = (static_cast<u64>(a.index) << 32ull) | static_cast<u64>(b.index);
                if (m_emittedPairs.insert(key).second)
                {
                    m_candidates.push_back(BroadphaseCandidate{a, b});
                }
            }
        }
    }

    for (ECS::Entity globalEntity : m_globalEntities)
    {
        for (const auto& [entity, state] : m_entityStates)
        {
            (void)state;
            if (entity == globalEntity)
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
            if (m_emittedPairs.insert(key).second)
            {
                m_candidates.push_back(BroadphaseCandidate{a, b});
            }
        }
    }

    static u32 s_frameCounter = 0;
    static f64 s_accumulatedMs = 0.0;
    ++s_frameCounter;
    const auto endTime = std::chrono::high_resolution_clock::now();
    const f64 elapsedMs = std::chrono::duration<f64, std::milli>(endTime - startTime).count();
    s_accumulatedMs += elapsedMs;
    if (s_frameCounter >= 120u)
    {
        const f64 averageMs = s_accumulatedMs / static_cast<f64>(s_frameCounter);
        GEN_LOG_INFO(
            kLogCategory,
            "[PhysicsBroadphase] avg=%.4fms tracked=%u cells=%u global=%u candidates=%u staleRemoved=%u",
            averageMs,
            static_cast<u32>(m_entityStates.size()),
            static_cast<u32>(m_cells.size()),
            static_cast<u32>(m_globalEntities.size()),
            static_cast<u32>(m_candidates.size()),
            static_cast<u32>(m_staleEntities.size()));
        s_frameCounter = 0;
        s_accumulatedMs = 0.0;
    }
}

} // namespace Genesis::Physics
