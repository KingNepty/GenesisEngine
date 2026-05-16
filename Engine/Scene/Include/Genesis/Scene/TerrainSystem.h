#pragma once

/// @file TerrainSystem.h
/// @brief Dirty terrain rebuild orchestration for generated runtime terrain meshes.

#include <Genesis/Scene/TerrainComponent.h>

namespace Genesis::Asset
{
class AssetRegistry;
}

namespace Genesis::Core::Memory
{
class Allocator;
}

namespace Genesis::ECS
{
class Registry;
}

namespace Genesis::Scene
{

class World;

struct TerrainRebuildResult
{
    static constexpr u32 kMaxTrackedMeshes = 8u;

    Asset::AssetHandleBase rebuiltMeshes[kMaxTrackedMeshes]{};
    u32                    rebuiltMeshCount = 0;
    bool                   overflowed = false;

    void AddRebuiltMesh(Asset::AssetHandleBase handle)
    {
        if (!handle.IsValid())
        {
            return;
        }

        if (rebuiltMeshCount >= kMaxTrackedMeshes)
        {
            overflowed = true;
            return;
        }

        rebuiltMeshes[rebuiltMeshCount++] = handle;
    }
};

class TerrainSystem final
{
public:
    TerrainSystem() = default;
    TerrainSystem(Asset::AssetRegistry* assetRegistry, Core::Memory::Allocator* allocator);

    void SetDependencies(Asset::AssetRegistry* assetRegistry, Core::Memory::Allocator* allocator);

    [[nodiscard]] bool Update(ECS::Registry& registry, TerrainRebuildResult* outResult = nullptr);
    [[nodiscard]] bool Update(World& world, TerrainRebuildResult* outResult = nullptr);
    [[nodiscard]] bool RebuildTerrainChunk(TerrainComponent& terrain, TerrainChunk& chunk);
    [[nodiscard]] bool RebuildTerrainMesh(TerrainComponent& terrain);

private:
    Asset::AssetRegistry*      m_assetRegistry = nullptr;
    Core::Memory::Allocator*   m_allocator = nullptr;
};

} // namespace Genesis::Scene
