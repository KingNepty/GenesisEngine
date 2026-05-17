#pragma once

/// @file TerrainSystem.h
/// @brief Dirty terrain rebuild orchestration for generated runtime terrain meshes.

#include <Genesis/Scene/TerrainComponent.h>
#include <Genesis/Scene/TerrainSharedIndexBufferCache.h>
#include <Genesis/Core/Math/Vec3.h>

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

[[nodiscard]] u32 ComputeTerrainChunkLOD(const TerrainComponent& terrain,
                                         const TerrainChunk& chunk,
                                         const glm::vec3& cameraPosition);
void ClampTerrainNeighborLODs(TerrainComponent& terrain);

struct TerrainRebuildResult
{
    static constexpr u32 kMaxTrackedMeshes = 64u;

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

    [[nodiscard]] bool Update(ECS::Registry& registry,
                              TerrainRebuildResult* outResult = nullptr,
                              const Vec3* cameraPosition = nullptr);
    [[nodiscard]] bool Update(World& world,
                              TerrainRebuildResult* outResult = nullptr,
                              const Vec3* cameraPosition = nullptr);
    [[nodiscard]] bool RebuildTerrainChunk(TerrainComponent& terrain, TerrainChunk& chunk);
    [[nodiscard]] bool RebuildTerrainMesh(TerrainComponent& terrain);

private:
    Asset::AssetRegistry*      m_assetRegistry = nullptr;
    Core::Memory::Allocator*   m_allocator = nullptr;
    TerrainSharedIndexBufferCache m_sharedIndexBufferCache{};
};

} // namespace Genesis::Scene
