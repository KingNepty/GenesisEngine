#pragma once

/// @file TerrainComponent.h
/// @brief Heightmap-backed terrain authoring data stored on scene entities.

#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Types.h>
#include <Genesis/Asset/AssetHandle.h>
#include <Genesis/Asset/AssetID.h>

#include <array>
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include <glm/vec4.hpp>

namespace Genesis::Scene
{

struct TerrainComponent;

using AssetHandle = Asset::AssetID;

static constexpr u32 kTerrainPaintLayersPerSplatMap = 4u;

void InitializeTerrainChunks(TerrainComponent& terrain);
void MarkChunksDirty(TerrainComponent& terrain, u32 minX, u32 minZ, u32 maxX, u32 maxZ);
void MarkAllChunksDirty(TerrainComponent& terrain);

struct TerrainPaintLayer
{
    std::string name = "Layer";

    AssetHandle material = AssetHandle::Invalid();
    f32 tiling = 10.0f;
    bool visible = true;
    bool locked = false;

    // Runtime/editor mapping for weight-blended terrain paint.
    u32 weightmapIndex = 0u;
    u32 channelIndex = 0u; // 0=R, 1=G, 2=B, 3=A

    // Legacy fields retained for compatibility while Terrain Paint v1
    // data-model migration lands across serializer/editor/runtime.
    Asset::AssetID albedoTexture = Asset::AssetID::Invalid();
    Asset::AssetID normalTexture = Asset::AssetID::Invalid();
    Asset::AssetID ormTexture = Asset::AssetID::Invalid();

    f32 normalStrength = 1.0f;
    f32 roughness = 1.0f;
    f32 metallic = 0.0f;
};

using TerrainMaterialLayer = TerrainPaintLayer;

struct TerrainWeightmap
{
    u32 resolution = 512u;

    std::vector<glm::vec4> weights{};

    Asset::AssetHandleBase gpuTexture = Asset::AssetHandleBase::Invalid();

    bool dirty = true;
};

bool AddTerrainPaintLayer(TerrainComponent& terrain, const TerrainPaintLayer& layer);
bool RemoveTerrainPaintLayer(TerrainComponent& terrain, u32 layerIndex);
void MoveTerrainPaintLayer(TerrainComponent& terrain, u32 fromIndex, u32 toIndex);
void SelectTerrainPaintLayer(TerrainComponent& terrain, int layerIndex);
void InitializeTerrainWeightmaps(TerrainComponent& terrain);
void EnsureTerrainSplatMaps(TerrainComponent& terrain);
void InitializeTerrainSplatMap(TerrainComponent& terrain);
void NormalizeTerrainWeightPixel(TerrainComponent& terrain, glm::vec4& pixel);
void NormalizeSplatWeight(glm::vec4& weight);
void NormalizeAllSplatWeights(TerrainComponent& terrain);
[[nodiscard]] Asset::AssetID ResolveTerrainBaseMaterial(const TerrainComponent& terrain);

enum class TerrainType : u32
{
    Static = 0,
    Infinite = 1,
    Voxel = 2,
    VoxelInfinite = 3,
};

struct TerrainChunk
{
    u32                    chunkX = 0;
    u32                    chunkZ = 0;
    u32                    startX = 0;
    u32                    startZ = 0;
    u32                    resolution = 64;
    Asset::AssetHandleBase mesh = Asset::AssetHandleBase::Invalid();
    bool                   dirty = true;
};

struct TerrainComponent
{
    static constexpr uint32_t MaxPaintLayers = 4;

    TerrainType type = TerrainType::Static;
    f32         width = 1000.0f;
    f32         length = 1000.0f;
    f32         maxHeight = 100.0f;
    u32         heightResolution = 512;
    u32         detailResolution = 256;
    u32         chunkResolution = 64;
    f32         lodDistance = 500.0f;
    Asset::AssetID         material = Asset::AssetID::Invalid();
    std::vector<f32>       heightData{};
    std::vector<TerrainChunk> chunks{};
    u32                    pendingChunkRebuildCount = 0;
    u32                    nextChunkRebuildIndex = 0;
    bool                   autoRebuild = true;
    bool                   castShadows = true;
    bool                   receiveShadows = true;
    std::array<TerrainPaintLayer, MaxPaintLayers> paintLayers{};
    std::array<bool, MaxPaintLayers> paintLayerUsed = { false, false, false, false };
    int                    selectedPaintLayer = -1;
    u32                    splatMapResolution = 512;
    std::vector<TerrainWeightmap> weightmaps{};

    [[nodiscard]] u32 GetSampleCount() const
    {
        return heightResolution * heightResolution;
    }

    [[nodiscard]] bool ContainsSample(u32 x, u32 z) const
    {
        return x < heightResolution && z < heightResolution;
    }

    [[nodiscard]] u32 GetIndex(u32 x, u32 z) const
    {
        GEN_ASSERT(ContainsSample(x, z), "TerrainComponent sample coordinates out of range");
        return z * heightResolution + x;
    }

    [[nodiscard]] f32 GetHeight(u32 x, u32 z) const
    {
        GEN_ASSERT(IsValid(), "TerrainComponent height data must be initialized before sampling");
        return heightData[static_cast<usize>(GetIndex(x, z))];
    }

    void SetHeight(u32 x, u32 z, f32 value)
    {
        GEN_ASSERT(IsValid(), "TerrainComponent height data must be initialized before editing");

        const usize index = static_cast<usize>(GetIndex(x, z));
        const f32 clampedValue = std::clamp(value, -1.0f, 1.0f);
        if (heightData[index] == clampedValue)
        {
            return;
        }

        heightData[index] = clampedValue;
        MarkChunksDirty(*this, x, z, x, z);
    }

    void Initialize(u32 resolution)
    {
        heightResolution = std::max(resolution, 2u);
        heightData.assign(static_cast<usize>(GetSampleCount()), 0.0f);
        InitializeTerrainChunks(*this);
    }

    void SetHeightResolution(u32 resolution)
    {
        const u32 clampedResolution = std::max(resolution, 2u);
        if (clampedResolution == heightResolution
            && heightData.size() == static_cast<usize>(GetSampleCount()))
        {
            return;
        }

        std::vector<f32> resizedHeights(
            static_cast<usize>(clampedResolution) * static_cast<usize>(clampedResolution),
            0.0f);

        if (IsValid())
        {
            const u32 copyResolution = std::min(heightResolution, clampedResolution);
            for (u32 z = 0; z < copyResolution; ++z)
            {
                for (u32 x = 0; x < copyResolution; ++x)
                {
                    const usize srcIndex = static_cast<usize>(GetIndex(x, z));
                    const usize dstIndex = static_cast<usize>(z) * clampedResolution + x;
                    resizedHeights[dstIndex] = heightData[srcIndex];
                }
            }
        }

        heightResolution = clampedResolution;
        heightData.swap(resizedHeights);
        InitializeTerrainChunks(*this);
    }

    void SetChunkResolution(u32 resolution)
    {
        const u32 clampedResolution = std::max(resolution, 2u);
        if (chunkResolution == clampedResolution && !chunks.empty())
        {
            return;
        }

        chunkResolution = clampedResolution;
        InitializeTerrainChunks(*this);
    }

    void SetDetailResolution(u32 resolution)
    {
        const u32 clampedResolution = std::max(resolution, 1u);
        if (detailResolution == clampedResolution)
        {
            return;
        }

        detailResolution = clampedResolution;
    }

    void SetDimensions(f32 newWidth, f32 newLength, f32 newMaxHeight)
    {
        const f32 clampedWidth = std::max(newWidth, 1.0f);
        const f32 clampedLength = std::max(newLength, 1.0f);
        const f32 clampedMaxHeight = std::max(newMaxHeight, 1.0f);
        if (width == clampedWidth && length == clampedLength && maxHeight == clampedMaxHeight)
        {
            return;
        }

        width = clampedWidth;
        length = clampedLength;
        maxHeight = clampedMaxHeight;
        MarkAllChunksDirty(*this);
    }

    void SetLodDistance(f32 newLodDistance)
    {
        const f32 clampedDistance = std::max(newLodDistance, 1.0f);
        if (lodDistance == clampedDistance)
        {
            return;
        }

        lodDistance = clampedDistance;
    }

    void SetMaterial(Asset::AssetID newMaterial)
    {
        if (material == newMaterial)
        {
            return;
        }

        material = newMaterial;
    }

    [[nodiscard]] bool IsValid() const
    {
        return heightResolution > 1u
            && heightData.size() == static_cast<usize>(GetSampleCount());
    }

    [[nodiscard]] f32 GetWorldHeight(u32 x, u32 z) const
    {
        return GetHeight(x, z) * maxHeight;
    }
};

static constexpr u32 kMaxTerrainPaintLayers = static_cast<u32>(TerrainComponent::MaxPaintLayers);

} // namespace Genesis::Scene
