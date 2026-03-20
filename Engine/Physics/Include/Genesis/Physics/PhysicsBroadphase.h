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

private:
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

    f32 m_cellSize = 2.0f;
    std::unordered_map<CellKey, std::vector<ECS::Entity>, CellKeyHash> m_cells{};
    std::vector<BroadphaseCandidate> m_candidates{};
};

} // namespace Genesis::Physics
