#pragma once

/// @file PhysicsBroadphase.h
/// @brief Uniform-grid broadphase for candidate pair generation.

#include <Genesis/Core/Types.h>
#include <Genesis/ECS/Entity.h>
#include <Genesis/Core/Math/AABB.h>

#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Genesis::ECS
{
class Registry;
}

namespace Genesis::Physics
{

struct BroadphaseCandidate
{
    ECS::Entity a = ECS::Entity::Invalid();
    ECS::Entity b = ECS::Entity::Invalid();
};

class UniformGridBroadphase
{
public:
    explicit UniformGridBroadphase(f32 cellSize = 2.0f)
        : m_cellSize(cellSize)
    {
    }

    void Rebuild(ECS::Registry& registry);

    [[nodiscard]] const std::vector<BroadphaseCandidate>& Candidates() const { return m_candidates; }
    void CollectEntitiesOverlappingAABB(const AABB& bounds, std::vector<ECS::Entity>& outEntities) const;

private:
    static constexpr usize kMaxCellsPerEntityInGrid = 1024;

    struct CellKey
    {
        i32 x = 0;
        i32 y = 0;
        i32 z = 0;

        [[nodiscard]] bool operator==(const CellKey& other) const
        {
            return x == other.x && y == other.y && z == other.z;
        }
    };

    struct CellRange
    {
        CellKey min{};
        CellKey max{};
    };

    struct EntityBroadphaseState
    {
        CellRange range{};
        bool isGlobal = false;
        bool participatesInSimulation = false;
        u32 syncedTransformVersion = 0;
        AABB worldBounds{};
    };

    struct CellKeyHash
    {
        [[nodiscard]] usize operator()(const CellKey& key) const
        {
            const usize hx = static_cast<usize>(static_cast<u32>(key.x) * 73856093u);
            const usize hy = static_cast<usize>(static_cast<u32>(key.y) * 19349663u);
            const usize hz = static_cast<usize>(static_cast<u32>(key.z) * 83492791u);
            return hx ^ hy ^ hz;
        }
    };

    [[nodiscard]] CellKey ToCell(const Vec3& worldPoint) const;
    void AddEntityToRange(ECS::Entity entity, const CellRange& range);
    void RemoveEntityFromRange(ECS::Entity entity, const CellRange& range);
    [[nodiscard]] bool CellRangeEqual(const CellRange& a, const CellRange& b) const;
    [[nodiscard]] usize CellRangeVolume(const CellRange& range) const;

    f32 m_cellSize = 2.0f;
    std::unordered_map<CellKey, std::vector<ECS::Entity>, CellKeyHash> m_cells{};
    std::unordered_map<ECS::Entity, EntityBroadphaseState, ECS::EntityHash> m_entityStates{};
    std::vector<BroadphaseCandidate> m_candidates{};
    std::vector<ECS::Entity> m_globalEntities{};
    std::vector<ECS::Entity> m_staleEntities{};
    std::vector<u64> m_emittedPairKeys{};
    mutable u32 m_queryStamp = 1u;
    mutable std::unordered_map<ECS::Entity, u32, ECS::EntityHash> m_queryVisitedStamp{};
};

} // namespace Genesis::Physics
