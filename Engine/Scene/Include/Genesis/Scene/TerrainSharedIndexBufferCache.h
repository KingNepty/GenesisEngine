#pragma once

/// @file TerrainSharedIndexBufferCache.h
/// @brief Shared terrain index buffer cache keyed by chunk topology + LOD.

#include <Genesis/Core/Types.h>
#include <Genesis/Asset/AssetHandle.h>

namespace Genesis::Asset
{
class AssetRegistry;
}

namespace Genesis::Core::Memory
{
class Allocator;
}

namespace Genesis::Scene
{

struct TerrainSharedIndexBufferKey
{
    u32 chunkResolution = 0u;
    u32 lodLevel = 0u;
    bool useSkirts = false;
};

class TerrainSharedIndexBufferCache
{
public:
    TerrainSharedIndexBufferCache() = default;
    TerrainSharedIndexBufferCache(Asset::AssetRegistry* assetRegistry, Core::Memory::Allocator* allocator);

    void SetDependencies(Asset::AssetRegistry* assetRegistry, Core::Memory::Allocator* allocator);

    [[nodiscard]] Asset::AssetHandleBase GetOrCreate(
        u32 chunkResolution,
        u32 lodLevel,
        bool useSkirts);

private:
    Asset::AssetRegistry* m_assetRegistry = nullptr;
    Core::Memory::Allocator* m_allocator = nullptr;
};

} // namespace Genesis::Scene
