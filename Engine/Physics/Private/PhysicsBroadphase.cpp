#include <Genesis/Physics/PhysicsBroadphase.h>

#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/Scene/TransformSystem.h>
#include <Genesis/Physics/PhysicsComponents.h>
#include <Genesis/Physics/PhysicsNarrowphase.h>

#include <algorithm>
#include <cmath>

namespace Genesis::Physics
{

UniformGridBroadphase::CellKey UniformGridBroadphase::ToCell(const Vec3& worldPoint) const
{
    const f32 inv = 1.0f / std::max(m_cellSize, 0.001f);
    return CellKey{
        static_cast<i32>(std::floor(worldPoint.x * inv)),
        static_cast<i32>(std::floor(worldPoint.y * inv)),
        static_cast<i32>(std::floor(worldPoint.z * inv)),
    };
}

void UniformGridBroadphase::Rebuild(ECS::Registry& registry)
{
    m_cells.clear();
    m_candidates.clear();

    ECS::Query<ECS::Read<Scene::TransformComponent>, ECS::Read<ColliderComponent>> query(registry);
    query.ForEachWithEntity([this](ECS::Entity entity,
                                   const Scene::TransformComponent& tx,
                                   const ColliderComponent& collider)
    {
        const AABB bounds = ComputeWorldAABB(tx, collider);
        const CellKey minCell = ToCell(bounds.min);
        const CellKey maxCell = ToCell(bounds.max);

        for (i32 z = minCell.z; z <= maxCell.z; ++z)
        {
            for (i32 y = minCell.y; y <= maxCell.y; ++y)
            {
                for (i32 x = minCell.x; x <= maxCell.x; ++x)
                {
                    m_cells[CellKey{x, y, z}].push_back(entity);
                }
            }
        }
    });

    std::unordered_set<u64> emitted{};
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
                if (emitted.insert(key).second)
                {
                    m_candidates.push_back(BroadphaseCandidate{a, b});
                }
            }
        }
    }
}

} // namespace Genesis::Physics
