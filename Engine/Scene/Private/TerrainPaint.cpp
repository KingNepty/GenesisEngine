/// @file TerrainPaint.cpp
/// @brief Terrain paint layer and weightmap data management helpers.

#include <Genesis/Scene/TerrainEditing.h>

#include <Genesis/Core/Log/Log.h>
#include <Genesis/ECS/Registry.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <random>
#include <utility>

#include <glm/geometric.hpp>

#include <tracy/Tracy.hpp>

namespace Genesis::Scene
{

void MarkWeightmapRegionDirty(TerrainWeightmap& weightmap,
                              u32 minX,
                              u32 minZ,
                              u32 maxX,
                              u32 maxZ)
{
    const u32 resolution = std::max(weightmap.resolution, 1u);
    const u32 maxIndex = resolution - 1u;

    const u32 clampedMinX = std::min(minX, maxIndex);
    const u32 clampedMinZ = std::min(minZ, maxIndex);
    const u32 clampedMaxX = std::min(maxX, maxIndex);
    const u32 clampedMaxZ = std::min(maxZ, maxIndex);
    if (clampedMinX > clampedMaxX || clampedMinZ > clampedMaxZ)
    {
        return;
    }

    if (!weightmap.dirtyRegionValid)
    {
        weightmap.dirtyMinX = clampedMinX;
        weightmap.dirtyMinZ = clampedMinZ;
        weightmap.dirtyMaxX = clampedMaxX;
        weightmap.dirtyMaxZ = clampedMaxZ;
        weightmap.dirtyRegionValid = true;
    }
    else
    {
        weightmap.dirtyMinX = std::min(weightmap.dirtyMinX, clampedMinX);
        weightmap.dirtyMinZ = std::min(weightmap.dirtyMinZ, clampedMinZ);
        weightmap.dirtyMaxX = std::max(weightmap.dirtyMaxX, clampedMaxX);
        weightmap.dirtyMaxZ = std::max(weightmap.dirtyMaxZ, clampedMaxZ);
    }

    weightmap.dirty = true;
}

void ClearWeightmapDirtyRegion(TerrainWeightmap& weightmap)
{
    weightmap.dirtyRegionValid = false;
    weightmap.dirtyMinX = 0u;
    weightmap.dirtyMinZ = 0u;
    weightmap.dirtyMaxX = 0u;
    weightmap.dirtyMaxZ = 0u;
}

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Scene;

constexpr f32 kMinWeightSum = 1e-6f;
constexpr f32 kPi = 3.14159265358979323846f;

[[nodiscard]] bool IsUsedLayer(const TerrainComponent& terrain, u32 layerIndex)
{
    return layerIndex < terrain.paintLayerUsed.size() && terrain.paintLayerUsed[layerIndex];
}

[[nodiscard]] u32 CountUsedLayers(const TerrainComponent& terrain)
{
    u32 usedCount = 0u;
    for (bool used : terrain.paintLayerUsed)
    {
        usedCount += used ? 1u : 0u;
    }

    return usedCount;
}

[[nodiscard]] bool IsManualPaintLayer(const TerrainComponent& terrain, u32 layerIndex)
{
    return layerIndex < TerrainComponent::MaxPaintLayers
        && terrain.paintLayerUsed[layerIndex]
        && terrain.paintLayers[layerIndex].type == TerrainLayerType::ManualPaint;
}

[[nodiscard]] bool IsAutoPlacementLayer(const TerrainComponent& terrain, u32 layerIndex)
{
    return layerIndex < TerrainComponent::MaxPaintLayers
        && terrain.paintLayerUsed[layerIndex]
        && terrain.paintLayers[layerIndex].type == TerrainLayerType::AutoPlacement;
}

[[nodiscard]] u32 GetAutoPlacementSlotCountForLayer(const TerrainPaintLayer& layer)
{
    if (layer.type != TerrainLayerType::AutoPlacement)
    {
        return 0u;
    }

    return std::min(
        static_cast<u32>(layer.autoPlacement.slots.size()),
        static_cast<u32>(TerrainComponent::MaxPaintLayers));
}

[[nodiscard]] bool FindAutoPlacementSlotForChannel(const TerrainComponent& terrain,
                                                   u32 channelIndex,
                                                   u32* outLayerIndex,
                                                   u32* outSlotIndex)
{
    if (channelIndex >= TerrainComponent::MaxPaintLayers)
    {
        return false;
    }

    for (u32 layerIndex = 0u; layerIndex < TerrainComponent::MaxPaintLayers; ++layerIndex)
    {
        if (!IsAutoPlacementLayer(terrain, layerIndex))
        {
            continue;
        }

        const TerrainPaintLayer& layer = terrain.paintLayers[layerIndex];
        const u32 slotCount = GetAutoPlacementSlotCountForLayer(layer);
        for (u32 slotIndex = 0u; slotIndex < slotCount; ++slotIndex)
        {
            const u32 mappedChannel = layerIndex + slotIndex;
            if (mappedChannel >= TerrainComponent::MaxPaintLayers)
            {
                break;
            }

            if (mappedChannel == channelIndex)
            {
                if (outLayerIndex != nullptr)
                {
                    *outLayerIndex = layerIndex;
                }
                if (outSlotIndex != nullptr)
                {
                    *outSlotIndex = slotIndex;
                }
                return true;
            }
        }
    }

    return false;
}

[[nodiscard]] bool IsChannelReservedByAutoPlacement(const TerrainComponent& terrain, u32 channelIndex)
{
    u32 ownerLayer = 0u;
    u32 ownerSlot = 0u;
    if (!FindAutoPlacementSlotForChannel(terrain, channelIndex, &ownerLayer, &ownerSlot))
    {
        return false;
    }

    return ownerLayer != channelIndex;
}

[[nodiscard]] bool IsLayerSlotAvailableForNewLayer(const TerrainComponent& terrain, u32 layerIndex)
{
    return layerIndex < TerrainComponent::MaxPaintLayers
        && !terrain.paintLayerUsed[layerIndex]
        && !IsChannelReservedByAutoPlacement(terrain, layerIndex);
}

[[nodiscard]] u32 CountOccupiedRenderChannels(const TerrainComponent& terrain)
{
    u32 occupiedCount = 0u;
    for (u32 channelIndex = 0u; channelIndex < TerrainComponent::MaxPaintLayers; ++channelIndex)
    {
        if (terrain.paintLayerUsed[channelIndex]
            || FindAutoPlacementSlotForChannel(terrain, channelIndex, nullptr, nullptr))
        {
            ++occupiedCount;
        }
    }

    return occupiedCount;
}

[[nodiscard]] u32 CountAvailableChannelsFrom(const TerrainComponent& terrain, u32 startLayerIndex)
{
    u32 count = 0u;
    for (u32 channelIndex = startLayerIndex; channelIndex < TerrainComponent::MaxPaintLayers; ++channelIndex)
    {
        if (!IsLayerSlotAvailableForNewLayer(terrain, channelIndex))
        {
            break;
        }
        ++count;
    }

    return count;
}

[[nodiscard]] int FindFirstUsedLayer(const TerrainComponent& terrain)
{
    for (u32 layerIndex = 0u; layerIndex < static_cast<u32>(TerrainComponent::MaxPaintLayers); ++layerIndex)
    {
        if (terrain.paintLayerUsed[layerIndex])
        {
            return static_cast<int>(layerIndex);
        }
    }

    return -1;
}

[[nodiscard]] u32 FindFirstUnusedLayer(const TerrainComponent& terrain)
{
    for (u32 layerIndex = 0u; layerIndex < static_cast<u32>(TerrainComponent::MaxPaintLayers); ++layerIndex)
    {
        if (IsLayerSlotAvailableForNewLayer(terrain, layerIndex))
        {
            return layerIndex;
        }
    }

    return static_cast<u32>(TerrainComponent::MaxPaintLayers);
}

void AssignFixedLayerMappings(TerrainComponent& terrain)
{
    for (u32 layerIndex = 0u; layerIndex < static_cast<u32>(TerrainComponent::MaxPaintLayers); ++layerIndex)
    {
        terrain.paintLayers[layerIndex].weightmapIndex = 0u;
        terrain.paintLayers[layerIndex].channelIndex = layerIndex;
    }
}

[[nodiscard]] f32 GetWeightChannel(const glm::vec4& value, u32 channel)
{
    switch (channel)
    {
        case 0u: return value.x;
        case 1u: return value.y;
        case 2u: return value.z;
        case 3u: return value.w;
        default: return 0.0f;
    }
}

void SetWeightChannel(glm::vec4& value, u32 channel, f32 weight)
{
    switch (channel)
    {
        case 0u:
            value.x = weight;
            break;
        case 1u:
            value.y = weight;
            break;
        case 2u:
            value.z = weight;
            break;
        case 3u:
            value.w = weight;
            break;
        default:
            break;
    }
}

[[nodiscard]] f32 SmoothStep(f32 edge0, f32 edge1, f32 value)
{
    if (std::fabs(edge1 - edge0) <= 1e-6f)
    {
        return value >= edge1 ? 1.0f : 0.0f;
    }

    const f32 t = std::clamp((value - edge0) / (edge1 - edge0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

[[nodiscard]] u32 HashTerrainNoiseCell(i32 x, i32 z)
{
    u32 h = 2166136261u;
    h = (h ^ static_cast<u32>(x)) * 16777619u;
    h = (h ^ static_cast<u32>(z)) * 16777619u;
    h ^= h >> 16u;
    h *= 0x7feb352du;
    h ^= h >> 15u;
    h *= 0x846ca68bu;
    h ^= h >> 16u;
    return h;
}

[[nodiscard]] f32 ValueNoise2D(f32 x, f32 z)
{
    const i32 x0 = static_cast<i32>(std::floor(x));
    const i32 z0 = static_cast<i32>(std::floor(z));
    const i32 x1 = x0 + 1;
    const i32 z1 = z0 + 1;
    const f32 tx = x - static_cast<f32>(x0);
    const f32 tz = z - static_cast<f32>(z0);
    const f32 sx = tx * tx * (3.0f - 2.0f * tx);
    const f32 sz = tz * tz * (3.0f - 2.0f * tz);

    const auto cellValue = [](i32 cellX, i32 cellZ)
    {
        return static_cast<f32>(HashTerrainNoiseCell(cellX, cellZ)) * (1.0f / 4294967295.0f);
    };

    const f32 v00 = cellValue(x0, z0);
    const f32 v10 = cellValue(x1, z0);
    const f32 v01 = cellValue(x0, z1);
    const f32 v11 = cellValue(x1, z1);
    const f32 top = v00 + (v10 - v00) * sx;
    const f32 bottom = v01 + (v11 - v01) * sx;
    return bottom + (top - bottom) * (1.0f - sz);
}

[[nodiscard]] f32 SampleTerrainNormalizedHeightAtUv(const TerrainComponent& terrain, f32 u, f32 v)
{
    if (!terrain.IsValid() || terrain.heightResolution < 2u)
    {
        return 0.0f;
    }

    const f32 clampedU = std::clamp(u, 0.0f, 1.0f);
    const f32 clampedV = std::clamp(v, 0.0f, 1.0f);
    const f32 coordX = clampedU * static_cast<f32>(terrain.heightResolution - 1u);
    const f32 coordZ = clampedV * static_cast<f32>(terrain.heightResolution - 1u);
    const u32 x0 = static_cast<u32>(std::floor(coordX));
    const u32 z0 = static_cast<u32>(std::floor(coordZ));
    const u32 x1 = std::min(x0 + 1u, terrain.heightResolution - 1u);
    const u32 z1 = std::min(z0 + 1u, terrain.heightResolution - 1u);
    const f32 tx = coordX - static_cast<f32>(x0);
    const f32 tz = coordZ - static_cast<f32>(z0);

    const f32 h00 = terrain.GetHeight(x0, z0);
    const f32 h10 = terrain.GetHeight(x1, z0);
    const f32 h01 = terrain.GetHeight(x0, z1);
    const f32 h11 = terrain.GetHeight(x1, z1);
    const f32 top = h00 + (h10 - h00) * tx;
    const f32 bottom = h01 + (h11 - h01) * tx;
    return top + (bottom - top) * tz;
}

[[nodiscard]] glm::vec3 SampleTerrainNormalAtUv(const TerrainComponent& terrain, f32 u, f32 v)
{
    if (!terrain.IsValid() || terrain.heightResolution < 2u)
    {
        return glm::vec3(0.0f, 1.0f, 0.0f);
    }

    const f32 texelU = 1.0f / static_cast<f32>(terrain.heightResolution - 1u);
    const f32 texelV = 1.0f / static_cast<f32>(terrain.heightResolution - 1u);
    const f32 hL = SampleTerrainNormalizedHeightAtUv(terrain, u - texelU, v) * terrain.maxHeight;
    const f32 hR = SampleTerrainNormalizedHeightAtUv(terrain, u + texelU, v) * terrain.maxHeight;
    const f32 hD = SampleTerrainNormalizedHeightAtUv(terrain, u, v - texelV) * terrain.maxHeight;
    const f32 hU = SampleTerrainNormalizedHeightAtUv(terrain, u, v + texelV) * terrain.maxHeight;
    const f32 stepX = std::max(terrain.width / static_cast<f32>(terrain.heightResolution - 1u), 0.001f);
    const f32 stepZ = std::max(terrain.length / static_cast<f32>(terrain.heightResolution - 1u), 0.001f);

    glm::vec3 normal = glm::normalize(glm::vec3(
        -(hR - hL) / (2.0f * stepX),
        1.0f,
        -(hU - hD) / (2.0f * stepZ)));
    if (glm::dot(normal, normal) <= 1e-8f)
    {
        return glm::vec3(0.0f, 1.0f, 0.0f);
    }

    return normal;
}

[[nodiscard]] bool HasEnabledAutoLayers(const TerrainComponent& terrain)
{
    for (u32 layerIndex = 0u; layerIndex < TerrainComponent::MaxPaintLayers; ++layerIndex)
    {
        if (!terrain.paintLayerUsed[layerIndex])
        {
            continue;
        }

        const TerrainPaintLayer& layer = terrain.paintLayers[layerIndex];
        if (layer.type == TerrainLayerType::AutoPlacement
            && layer.autoPlacement.enabled
            && !layer.autoPlacement.slots.empty())
        {
            return true;
        }

    }

    return false;
}

void EnsureEffectiveWeightmapStorage(TerrainComponent& terrain)
{
    EnsureTerrainSplatMaps(terrain);

    TerrainWeightmap& manual = terrain.weightmaps[0];
    const usize texelCount = static_cast<usize>(manual.resolution) * static_cast<usize>(manual.resolution);

    auto ensureDerivedWeightmap = [&](std::vector<TerrainWeightmap>& maps, const glm::vec4& defaultPixel)
    {
        maps.resize(1u);
        TerrainWeightmap& weightmap = maps[0];
        if (weightmap.resolution != manual.resolution || weightmap.weights.size() != texelCount)
        {
            weightmap.resolution = manual.resolution;
            weightmap.weights.assign(texelCount, defaultPixel);
            weightmap.gpuTexture = Asset::AssetHandleBase::Invalid();
            ClearWeightmapDirtyRegion(weightmap);
            MarkWeightmapRegionDirty(weightmap, 0u, 0u, manual.resolution - 1u, manual.resolution - 1u);
            terrain.effectiveLayerWeightsDirty = true;
        }
    };

    ensureDerivedWeightmap(terrain.autoWeightmaps, glm::vec4(0.0f));
    ensureDerivedWeightmap(terrain.manualOverrideWeightmaps, glm::vec4(0.0f));
    ensureDerivedWeightmap(terrain.effectiveWeightmaps, glm::vec4(1.0f, 0.0f, 0.0f, 0.0f));
}

void ClampSelectedPaintLayer(TerrainComponent& terrain)
{
    if (terrain.selectedPaintLayer >= 0
        && static_cast<u32>(terrain.selectedPaintLayer) < static_cast<u32>(TerrainComponent::MaxPaintLayers)
        && IsUsedLayer(terrain, static_cast<u32>(terrain.selectedPaintLayer)))
    {
        return;
    }

    terrain.selectedPaintLayer = FindFirstUsedLayer(terrain);
}

[[nodiscard]] TerrainWeightmap* GetPrimaryWeightmap(TerrainComponent& terrain)
{
    if (terrain.weightmaps.empty())
    {
        return nullptr;
    }

    return &terrain.weightmaps[0];
}

[[nodiscard]] TerrainWeightmap* GetAutoWeightmap(TerrainComponent& terrain)
{
    if (terrain.autoWeightmaps.empty())
    {
        return nullptr;
    }

    return &terrain.autoWeightmaps[0];
}

[[nodiscard]] TerrainWeightmap* GetManualOverrideWeightmap(TerrainComponent& terrain)
{
    if (terrain.manualOverrideWeightmaps.empty())
    {
        return nullptr;
    }

    return &terrain.manualOverrideWeightmaps[0];
}

void EnsurePrimaryWeightmapStorage(TerrainComponent& terrain)
{
    terrain.splatMapResolution = std::max(terrain.splatMapResolution, 1u);
    const u32 resolution = terrain.splatMapResolution;
    const usize texelCount = static_cast<usize>(resolution) * static_cast<usize>(resolution);

    if (terrain.weightmaps.empty())
    {
        terrain.weightmaps.resize(1u);
    }
    else if (terrain.weightmaps.size() > 1u)
    {
        terrain.weightmaps.resize(1u);
    }

    TerrainWeightmap& weightmap = terrain.weightmaps[0];
    if (weightmap.resolution != resolution || weightmap.weights.size() != texelCount)
    {
        std::vector<glm::vec4> resizedWeights(texelCount, glm::vec4(1.0f, 0.0f, 0.0f, 0.0f));

        if (!weightmap.weights.empty() && weightmap.resolution > 0u)
        {
            const u32 oldResolution = weightmap.resolution;
            for (u32 z = 0u; z < resolution; ++z)
            {
                const u32 srcZ = (oldResolution > 1u && resolution > 1u)
                    ? static_cast<u32>(std::lround(
                        static_cast<f32>(z) * static_cast<f32>(oldResolution - 1u) / static_cast<f32>(resolution - 1u)))
                    : 0u;
                for (u32 x = 0u; x < resolution; ++x)
                {
                    const u32 srcX = (oldResolution > 1u && resolution > 1u)
                        ? static_cast<u32>(std::lround(
                            static_cast<f32>(x) * static_cast<f32>(oldResolution - 1u) / static_cast<f32>(resolution - 1u)))
                        : 0u;

                    const usize dstIndex = static_cast<usize>(z) * static_cast<usize>(resolution) + static_cast<usize>(x);
                    const usize srcIndex = static_cast<usize>(srcZ) * static_cast<usize>(oldResolution) + static_cast<usize>(srcX);
                    if (srcIndex < weightmap.weights.size())
                    {
                        resizedWeights[dstIndex] = weightmap.weights[srcIndex];
                    }
                }
            }
        }

        weightmap.resolution = resolution;
        weightmap.weights.swap(resizedWeights);
        weightmap.gpuTexture = Asset::AssetHandleBase::Invalid();
        ClearWeightmapDirtyRegion(weightmap);
        MarkWeightmapRegionDirty(weightmap, 0u, 0u, resolution - 1u, resolution - 1u);
        terrain.autoWeightmaps.clear();
        terrain.manualOverrideWeightmaps.clear();
        terrain.effectiveWeightmaps.clear();
        terrain.autoLayerWeightsDirty = true;
        terrain.effectiveLayerWeightsDirty = true;
    }
}

[[nodiscard]] glm::vec3 WeightmapPixelToWorld(const TerrainComponent& terrain,
                                              u32 resolution,
                                              i32 x,
                                              i32 z)
{
    const f32 safeWidth = std::max(terrain.width, 0.001f);
    const f32 safeLength = std::max(terrain.length, 0.001f);
    const f32 denom = static_cast<f32>(std::max(resolution, 1u) - 1u);
    const f32 u = (denom > 0.0f) ? static_cast<f32>(x) / denom : 0.0f;
    const f32 v = (denom > 0.0f) ? static_cast<f32>(z) / denom : 0.0f;

    return glm::vec3(u * safeWidth, 0.0f, v * safeLength);
}

[[nodiscard]] f32 ComputeBrushDistance(const TerrainPaintBrushContext& context,
                                       const glm::vec3& brushCenter,
                                       const glm::vec3& sampleWorld)
{
    const glm::vec2 brushCenter2 = glm::vec2(brushCenter.x, brushCenter.z);
    const glm::vec2 sample2 = glm::vec2(sampleWorld.x, sampleWorld.z);
    const glm::vec2 delta = sample2 - brushCenter2;

    switch (context.brushShape)
    {
        case BrushShape::Square:
            return std::max(std::fabs(delta.x), std::fabs(delta.y));
        case BrushShape::AlphaTexture:
        case BrushShape::Circle:
        default:
            return std::sqrt(delta.x * delta.x + delta.y * delta.y);
    }
}

void NormalizeWeightmap(TerrainComponent& terrain)
{
    TerrainWeightmap* weightmap = GetPrimaryWeightmap(terrain);
    if (weightmap == nullptr)
    {
        return;
    }

    for (glm::vec4& pixel : weightmap->weights)
    {
        NormalizeTerrainWeightPixel(terrain, pixel);
    }

    if (weightmap->resolution > 0u)
    {
        MarkWeightmapRegionDirty(*weightmap, 0u, 0u, weightmap->resolution - 1u, weightmap->resolution - 1u);
    }
    else
    {
        weightmap->dirty = true;
    }
}

[[nodiscard]] f32 SampleLayerWeightAtTerrainHit(const TerrainComponent& terrain,
                                                const FoliageSurfaceHit& hit,
                                                u32 layerIndex)
{
    if (layerIndex >= static_cast<u32>(TerrainComponent::MaxPaintLayers)
        || !IsTerrainRenderChannelUsed(terrain, layerIndex))
    {
        return 0.0f;
    }

    if (terrain.heightResolution < 2u)
    {
        return 0.0f;
    }

    RegenerateTerrainEffectiveWeightmaps(const_cast<TerrainComponent&>(terrain));
    const TerrainWeightmap* effectiveWeightmap = GetTerrainEffectiveWeightmap(terrain, 0u);
    if (effectiveWeightmap == nullptr
        || effectiveWeightmap->resolution == 0u
        || effectiveWeightmap->weights.empty())
    {
        return 0.0f;
    }

    const f32 u = static_cast<f32>(hit.terrainSampleX) / static_cast<f32>(terrain.heightResolution - 1u);
    const f32 v = static_cast<f32>(hit.terrainSampleZ) / static_cast<f32>(terrain.heightResolution - 1u);
    return SampleTerrainLayerWeight(terrain, layerIndex, u, v, true);
}

constexpr i32 kTreeCellCoordOffset = 1 << 27;

[[nodiscard]] i32 EncodeCellCoordByType(i32 coord, bool isGrass)
{
    return isGrass ? coord : (coord + kTreeCellCoordOffset);
}

[[nodiscard]] i32 DecodeCellCoordByType(i32 encodedCoord, bool isGrass)
{
    return isGrass ? encodedCoord : (encodedCoord - kTreeCellCoordOffset);
}

[[nodiscard]] f32 GetFoliageCellSize(const TerrainFoliageComponent& foliage, const FoliageType& type)
{
    const f32 cellSize = (type.renderType == FoliageRenderType::Grass)
        ? foliage.grassCellSize
        : foliage.treeCellSize;
    return std::max(cellSize, 1.0f);
}

[[nodiscard]] FoliageCellKey ComputeFoliageCellKey(const glm::vec3& localPosition, f32 cellSize, bool isGrass)
{
    const f32 safeCellSize = std::max(cellSize, 1.0f);
    FoliageCellKey key{};
    key.x = EncodeCellCoordByType(static_cast<i32>(std::floor(localPosition.x / safeCellSize)), isGrass);
    key.z = EncodeCellCoordByType(static_cast<i32>(std::floor(localPosition.z / safeCellSize)), isGrass);
    return key;
}

[[nodiscard]] f32 ComputeLocalFoliageRadius(const Mat4x4& foliageOwnerWorldMatrix, f32 worldRadius)
{
    const Vec3 ownerScale = foliageOwnerWorldMatrix.GetScale();
    const f32 maxScaleXZ = std::max(std::max(std::fabs(ownerScale.x), std::fabs(ownerScale.z)), 0.001f);
    return std::max(worldRadius / maxScaleXZ, 0.0f);
}

void MarkFoliageTypeDirty(TerrainFoliageComponent& foliage, u32 typeIndex)
{
    if (foliage.dirtyTypeSet.insert(typeIndex).second)
    {
        foliage.dirtyTypeIndices.push_back(typeIndex);
    }
}

void MarkFoliageCellDirty(TerrainFoliageComponent& foliage, const FoliageCellKey& cellKey)
{
    foliage.grassVisibilityCache.dirty = true;
    foliage.grassSubmissionCache.dirty = true;

    auto cellIt = foliage.cells.find(cellKey);
    if (cellIt != foliage.cells.end())
    {
        cellIt->second.dirty = true;
    }

    if (foliage.dirtyCellSet.insert(cellKey).second)
    {
        foliage.dirtyCellKeys.push_back(cellKey);
    }
}

void RemoveDirtyFoliageCellMarker(TerrainFoliageComponent& foliage, const FoliageCellKey& cellKey)
{
    foliage.dirtyCellSet.erase(cellKey);
    foliage.dirtyCellKeys.erase(
        std::remove(foliage.dirtyCellKeys.begin(), foliage.dirtyCellKeys.end(), cellKey),
        foliage.dirtyCellKeys.end());
}

void EnsureFoliageCellData(TerrainComponent& foliageOwner)
{
    TerrainFoliageComponent& foliage = foliageOwner.foliage;
    if (!foliage.deferHismRebuilds
        && (foliage.dirty
            || foliage.cellsDirty
            || foliage.instanceIdToIndex.size() != foliage.instances.size()))
    {
        RebuildFoliageBatches(foliageOwner);
    }
}

void GatherFoliageCandidatesInRadius(const TerrainFoliageComponent& foliage,
                                     const glm::vec3& localCenter,
                                     f32 localRadius,
                                     std::vector<u64>& outCandidateIds)
{
    outCandidateIds.clear();
    if (foliage.instances.empty())
    {
        return;
    }

    const auto gatherForCellSize = [&](f32 cellSize, bool isGrass)
    {
        const f32 safeCellSize = std::max(cellSize, 1.0f);
        const i32 minCellX = static_cast<i32>(std::floor((localCenter.x - localRadius) / safeCellSize));
        const i32 maxCellX = static_cast<i32>(std::floor((localCenter.x + localRadius) / safeCellSize));
        const i32 minCellZ = static_cast<i32>(std::floor((localCenter.z - localRadius) / safeCellSize));
        const i32 maxCellZ = static_cast<i32>(std::floor((localCenter.z + localRadius) / safeCellSize));
        for (i32 cellZ = minCellZ; cellZ <= maxCellZ; ++cellZ)
        {
            for (i32 cellX = minCellX; cellX <= maxCellX; ++cellX)
            {
                FoliageCellKey key{};
                key.x = EncodeCellCoordByType(cellX, isGrass);
                key.z = EncodeCellCoordByType(cellZ, isGrass);
                const auto cellIt = foliage.cells.find(key);
                if (cellIt == foliage.cells.end())
                {
                    continue;
                }

                outCandidateIds.insert(
                    outCandidateIds.end(),
                    cellIt->second.instanceIds.begin(),
                    cellIt->second.instanceIds.end());
            }
        }
    };

    gatherForCellSize(foliage.grassCellSize, true);
    gatherForCellSize(foliage.treeCellSize, false);
}

[[nodiscard]] FoliageCellKey ComputeFoliageCellKeyForInstance(const TerrainFoliageComponent& foliage,
                                                              const FoliageInstance& instance,
                                                              const FoliageType* typeOverride = nullptr)
{
    const FoliageType* type = typeOverride;
    if (type == nullptr)
    {
        const usize typeIndex = static_cast<usize>(instance.foliageTypeIndex);
        if (typeIndex >= foliage.foliageTypes.size())
        {
            return {};
        }
        type = &foliage.foliageTypes[typeIndex];
    }

    const bool isGrass = (type->renderType == FoliageRenderType::Grass);
    const f32 cellSize = GetFoliageCellSize(foliage, *type);
    return ComputeFoliageCellKey(instance.position, cellSize, isGrass);
}

void RemoveFoliageInstanceSwapBack(TerrainFoliageComponent& foliage, u64 instanceId)
{
    const auto removeIndexIt = foliage.instanceIdToIndex.find(instanceId);
    if (removeIndexIt == foliage.instanceIdToIndex.end())
    {
        return;
    }

    const u32 removeIndex = removeIndexIt->second;
    if (removeIndex >= foliage.instances.size())
    {
        foliage.instanceIdToIndex.erase(removeIndexIt);
        return;
    }

    const FoliageInstance& removedInstance = foliage.instances[removeIndex];
    const FoliageCellKey removedCellKey = ComputeFoliageCellKeyForInstance(foliage, removedInstance);
    auto removedCellIt = foliage.cells.find(removedCellKey);
    if (removedCellIt != foliage.cells.end())
    {
        std::vector<u64>& cellInstanceIds = removedCellIt->second.instanceIds;
        cellInstanceIds.erase(
            std::remove(cellInstanceIds.begin(), cellInstanceIds.end(), removedInstance.id),
            cellInstanceIds.end());
        removedCellIt->second.dirty = true;
        MarkFoliageCellDirty(foliage, removedCellKey);
        if (cellInstanceIds.empty())
        {
            foliage.cells.erase(removedCellIt);
            RemoveDirtyFoliageCellMarker(foliage, removedCellKey);
        }
    }

    const u32 lastIndex = static_cast<u32>(foliage.instances.size() - 1u);
    if (removeIndex != lastIndex)
    {
        foliage.instances[removeIndex] = foliage.instances[lastIndex];
        foliage.instanceIdToIndex[foliage.instances[removeIndex].id] = removeIndex;
        const FoliageCellKey movedCellKey = ComputeFoliageCellKeyForInstance(foliage, foliage.instances[removeIndex]);
        MarkFoliageCellDirty(foliage, movedCellKey);
    }

    foliage.instances.pop_back();
    foliage.instanceIdToIndex.erase(instanceId);
}

[[nodiscard]] bool HasFoliageSpacingConflict(const TerrainComponent& foliageOwner,
                                             const Mat4x4& foliageOwnerWorldMatrix,
                                             const FoliageType& foliageType,
                                             const FoliageSurfaceHit& hit,
                                             u32 selectedFoliageType)
{
    const TerrainFoliageComponent& foliage = foliageOwner.foliage;
    const f32 minSpacing = std::max(foliageType.minSpacing, 0.0f);
    if (minSpacing <= 0.0f)
    {
        return false;
    }

    if (foliage.instanceIdToIndex.size() != foliage.instances.size())
    {
        return false;
    }

    std::vector<u64> candidateIds{};
    const Mat4x4 foliageOwnerInverse = foliageOwnerWorldMatrix.Inverse();
    const glm::vec3 localCenter = foliageOwnerInverse.TransformPoint(Vec3(hit.position)).Glm();
    const f32 localRadius = ComputeLocalFoliageRadius(foliageOwnerWorldMatrix, minSpacing);
    GatherFoliageCandidatesInRadius(foliage, localCenter, localRadius, candidateIds);

    const f32 minSpacingSq = minSpacing * minSpacing;
    const Vec3 hitWorldPosition(hit.position);
    for (u64 candidateId : candidateIds)
    {
        const auto candidateIt = foliage.instanceIdToIndex.find(candidateId);
        if (candidateIt == foliage.instanceIdToIndex.end())
        {
            continue;
        }

        const u32 candidateIndex = candidateIt->second;
        if (candidateIndex >= foliage.instances.size())
        {
            continue;
        }

        const FoliageInstance& existing = foliage.instances[candidateIndex];
        if (existing.foliageTypeIndex != selectedFoliageType)
        {
            continue;
        }

        const Vec3 existingWorld = foliageOwnerWorldMatrix.TransformPoint(Vec3(existing.position));
        const Vec3 delta = existingWorld - hitWorldPosition;
        if (delta.LengthSquared() < minSpacingSq)
        {
            return true;
        }
    }

    return false;
}

[[nodiscard]] glm::quat BuildSurfaceAlignmentRotation(const glm::vec3& surfaceNormal)
{
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    const glm::vec3 normal = glm::normalize(surfaceNormal);
    const f32 dot = std::clamp(glm::dot(up, normal), -1.0f, 1.0f);
    if (dot >= 0.9999f)
    {
        return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    }

    if (dot <= -0.9999f)
    {
        return glm::angleAxis(3.14159265358979323846f, glm::vec3(1.0f, 0.0f, 0.0f));
    }

    const glm::vec3 axis = glm::normalize(glm::cross(up, normal));
    const f32 angle = std::acos(dot);
    return glm::angleAxis(angle, axis);
}

[[nodiscard]] f32 RandomRange(std::mt19937& rng, f32 minValue, f32 maxValue)
{
    std::uniform_real_distribution<f32> distribution(minValue, maxValue);
    return distribution(rng);
}

[[nodiscard]] u32 ComputePaintCandidateCount(const FoliageBrushContext& context)
{
    const f32 radius = std::max(context.brushRadius, 0.0f);
    const f32 brushArea = 3.14159265358979323846f * radius * radius;
    const f32 strength = std::clamp(context.brushStrength, 0.0f, 1.0f);
    const f32 density = std::max(context.density, 0.0f);
    const f32 dt = std::max(context.deltaTime, 0.0f);

    const f32 expectedCount = brushArea * density * strength * dt;
    const f32 floorCount = std::floor(expectedCount);
    u32 count = static_cast<u32>(std::max(floorCount, 0.0f));

    static thread_local std::mt19937 s_rng{std::random_device{}()};
    const f32 remainder = expectedCount - floorCount;
    if (remainder > 0.0f && RandomRange(s_rng, 0.0f, 1.0f) < remainder)
    {
        ++count;
    }

    return std::min(count, 1024u);
}

[[nodiscard]] f32 ComputeMeshPaintAttemptDensity(const FoliageBrushContext& context,
                                                 const FoliageType& foliageType)
{
    return std::max(context.density, 0.0f) * std::max(foliageType.density, 0.0f);
}

[[nodiscard]] bool IsWithinTerrainLocalFoliageBounds(const TerrainComponent& foliageOwner,
                                                     const glm::vec3& localPosition)
{
    return localPosition.x >= 0.0f
        && localPosition.x <= foliageOwner.width
        && localPosition.z >= 0.0f
        && localPosition.z <= foliageOwner.length;
}

void RecordPaintPixelBeforeEdit(const TerrainPaintBrushContext& context,
                                TerrainComponent& terrain,
                                u32 pixelIndex,
                                const glm::vec4& currentWeight)
{
    if (context.recordPixelBeforeEdit == nullptr)
    {
        return;
    }

    context.recordPixelBeforeEdit(
        context.recordPixelBeforeEditUserData,
        terrain,
        pixelIndex,
        currentWeight);
}

void EnsureFoliageIdCounterCoversInstance(TerrainFoliageComponent& foliage, const FoliageInstance& instance)
{
    if (instance.id == 0)
    {
        return;
    }

    if (foliage.nextInstanceId <= instance.id)
    {
        foliage.nextInstanceId = instance.id + 1;
        if (foliage.nextInstanceId == 0)
        {
            foliage.nextInstanceId = 1;
        }
    }
}

[[nodiscard]] uint64_t AllocateFoliageInstanceId(TerrainFoliageComponent& foliage)
{
    if (foliage.nextInstanceId == 0)
    {
        foliage.nextInstanceId = 1;
    }

    while (foliage.nextInstanceId == 0u
        || foliage.instanceIdToIndex.find(foliage.nextInstanceId) != foliage.instanceIdToIndex.end())
    {
        ++foliage.nextInstanceId;
    }

    const uint64_t allocated = foliage.nextInstanceId++;
    if (foliage.nextInstanceId == 0)
    {
        foliage.nextInstanceId = 1;
    }

    return allocated;
}

} // namespace

bool AddTerrainPaintLayer(TerrainComponent& terrain, const TerrainPaintLayer& layer)
{
    EnsureTerrainSplatMaps(terrain);

    const u32 occupiedChannelCount = CountOccupiedRenderChannels(terrain);
    if (occupiedChannelCount >= TerrainComponent::MaxPaintLayers)
    {
        ClampSelectedPaintLayer(terrain);
        return false;
    }

    const u32 slotIndex = (occupiedChannelCount == 0u) ? 0u : FindFirstUnusedLayer(terrain);
    if (slotIndex >= static_cast<u32>(TerrainComponent::MaxPaintLayers))
    {
        ClampSelectedPaintLayer(terrain);
        return false;
    }

    TerrainPaintLayer sanitizedLayer = layer;
    sanitizedLayer.type = TerrainLayerType::ManualPaint;
    if (sanitizedLayer.name.empty())
    {
        sanitizedLayer.name = "Layer";
    }
    sanitizedLayer.tiling = std::max(sanitizedLayer.tiling, 0.01f);
    sanitizedLayer.weightmapIndex = 0u;
    sanitizedLayer.channelIndex = slotIndex;

    terrain.paintLayers[slotIndex] = std::move(sanitizedLayer);
    terrain.paintLayerUsed[slotIndex] = true;

    TerrainWeightmap* weightmap = GetPrimaryWeightmap(terrain);
    if (weightmap != nullptr)
    {
        if (occupiedChannelCount == 0u)
        {
            for (glm::vec4& pixel : weightmap->weights)
            {
                pixel = glm::vec4(1.0f, 0.0f, 0.0f, 0.0f);
            }
            MarkWeightmapRegionDirty(*weightmap, 0u, 0u, weightmap->resolution - 1u, weightmap->resolution - 1u);
        }
        else
        {
            NormalizeWeightmap(terrain);
        }
    }

    SelectTerrainPaintLayer(terrain, static_cast<int>(slotIndex));
    MarkTerrainAutoLayerWeightsDirty(terrain);
    return true;
}

void InitializeDefaultTerrainAutoPlacementLayer(TerrainPaintLayer& layer)
{
    layer = TerrainPaintLayer{};
    layer.type = TerrainLayerType::AutoPlacement;
    layer.name = "MountainAuto";
    layer.material = AssetHandle::Invalid();
    layer.visible = true;
    layer.locked = false;
    layer.autoPlacement = TerrainAutoPlacementLayer{};
    layer.autoPlacement.enabled = true;
    layer.autoPlacement.name = layer.name;
    layer.autoPlacement.slots.clear();

    TerrainAutoPlacementMaterialSlot bottom{};
    bottom.name = "Bottom Material";
    bottom.minHeight = -100000.0f;
    bottom.maxHeight = 35.0f;
    bottom.heightBlendRange = 20.0f;
    bottom.minSlopeDegrees = 0.0f;
    bottom.maxSlopeDegrees = 38.0f;
    bottom.slopeBlendRange = 10.0f;

    TerrainAutoPlacementMaterialSlot middle{};
    middle.name = "Middle Material";
    middle.minHeight = 20.0f;
    middle.maxHeight = 78.0f;
    middle.heightBlendRange = 24.0f;
    middle.minSlopeDegrees = 12.0f;
    middle.maxSlopeDegrees = 72.0f;
    middle.slopeBlendRange = 12.0f;

    TerrainAutoPlacementMaterialSlot top{};
    top.name = "Top Material";
    top.minHeight = 62.0f;
    top.maxHeight = 100000.0f;
    top.heightBlendRange = 28.0f;
    top.minSlopeDegrees = 0.0f;
    top.maxSlopeDegrees = 90.0f;
    top.slopeBlendRange = 8.0f;

    layer.autoPlacement.slots.push_back(bottom);
    layer.autoPlacement.slots.push_back(middle);
    layer.autoPlacement.slots.push_back(top);
}

bool AddTerrainAutoPlacementLayer(TerrainComponent& terrain, const TerrainAutoPlacementLayer& autoLayer)
{
    EnsureTerrainSplatMaps(terrain);

    TerrainPaintLayer layer{};
    InitializeDefaultTerrainAutoPlacementLayer(layer);
    layer.autoPlacement = autoLayer;
    if (layer.autoPlacement.name.empty())
    {
        layer.autoPlacement.name = "Auto Placement";
    }
    if (layer.autoPlacement.slots.empty())
    {
        InitializeDefaultTerrainAutoPlacementLayer(layer);
    }
    layer.name = layer.autoPlacement.name;

    const u32 slotIndex = FindFirstUnusedLayer(terrain);
    if (slotIndex >= TerrainComponent::MaxPaintLayers)
    {
        ClampSelectedPaintLayer(terrain);
        return false;
    }

    const u32 requestedSlotCount = std::max(1u, GetAutoPlacementSlotCountForLayer(layer));
    const u32 availableContiguousChannels = CountAvailableChannelsFrom(terrain, slotIndex);
    if (availableContiguousChannels < requestedSlotCount)
    {
        ClampSelectedPaintLayer(terrain);
        return false;
    }

    layer.weightmapIndex = 0u;
    layer.channelIndex = slotIndex;
    terrain.paintLayers[slotIndex] = std::move(layer);
    terrain.paintLayerUsed[slotIndex] = true;

    TerrainWeightmap* weightmap = GetPrimaryWeightmap(terrain);
    if (weightmap != nullptr)
    {
        for (glm::vec4& pixel : weightmap->weights)
        {
            for (u32 slotOffset = 0u; slotOffset < requestedSlotCount; ++slotOffset)
            {
                const u32 channelIndex = slotIndex + slotOffset;
                if (channelIndex < TerrainComponent::MaxPaintLayers)
                {
                    SetWeightChannel(pixel, channelIndex, 0.0f);
                }
            }
            NormalizeTerrainWeightPixel(terrain, pixel);
        }
        MarkWeightmapRegionDirty(*weightmap, 0u, 0u, weightmap->resolution - 1u, weightmap->resolution - 1u);
    }

    SelectTerrainPaintLayer(terrain, static_cast<int>(slotIndex));
    MarkTerrainAutoLayerWeightsDirty(terrain);
    return true;
}

bool RemoveTerrainPaintLayer(TerrainComponent& terrain, u32 layerIndex)
{
    if (layerIndex >= static_cast<u32>(TerrainComponent::MaxPaintLayers)
        || !IsUsedLayer(terrain, layerIndex))
    {
        ClampSelectedPaintLayer(terrain);
        return false;
    }

    const u32 usedLayerCount = CountUsedLayers(terrain);
    if (terrain.paintLayers[layerIndex].type == TerrainLayerType::ManualPaint
        && layerIndex == 0u
        && usedLayerCount > 1u)
    {
        ClampSelectedPaintLayer(terrain);
        return false;
    }

    terrain.paintLayers[layerIndex] = TerrainPaintLayer{};
    terrain.paintLayers[layerIndex].weightmapIndex = 0u;
    terrain.paintLayers[layerIndex].channelIndex = layerIndex;
    terrain.paintLayerUsed[layerIndex] = false;

    TerrainWeightmap* weightmap = GetPrimaryWeightmap(terrain);
    if (weightmap != nullptr)
    {
        for (glm::vec4& pixel : weightmap->weights)
        {
            SetWeightChannel(pixel, layerIndex, 0.0f);
            NormalizeTerrainWeightPixel(terrain, pixel);
        }

        MarkWeightmapRegionDirty(*weightmap, 0u, 0u, weightmap->resolution - 1u, weightmap->resolution - 1u);
    }

    if (terrain.selectedPaintLayer == static_cast<int>(layerIndex))
    {
        terrain.selectedPaintLayer = -1;
    }
    ClampSelectedPaintLayer(terrain);
    MarkTerrainAutoLayerWeightsDirty(terrain);
    return true;
}

void MoveTerrainPaintLayer(TerrainComponent& terrain, u32 fromIndex, u32 toIndex)
{
    if (fromIndex >= static_cast<u32>(TerrainComponent::MaxPaintLayers)
        || toIndex >= static_cast<u32>(TerrainComponent::MaxPaintLayers)
        || fromIndex == toIndex)
    {
        return;
    }

    std::swap(terrain.paintLayers[fromIndex], terrain.paintLayers[toIndex]);
    std::swap(terrain.paintLayerUsed[fromIndex], terrain.paintLayerUsed[toIndex]);
    AssignFixedLayerMappings(terrain);

    if (terrain.selectedPaintLayer == static_cast<int>(fromIndex))
    {
        terrain.selectedPaintLayer = static_cast<int>(toIndex);
    }
    else if (terrain.selectedPaintLayer == static_cast<int>(toIndex))
    {
        terrain.selectedPaintLayer = static_cast<int>(fromIndex);
    }

    NormalizeWeightmap(terrain);
    ClampSelectedPaintLayer(terrain);
    MarkTerrainAutoLayerWeightsDirty(terrain);
}

void SelectTerrainPaintLayer(TerrainComponent& terrain, int layerIndex)
{
    if (layerIndex < 0
        || static_cast<u32>(layerIndex) >= static_cast<u32>(TerrainComponent::MaxPaintLayers)
        || !IsUsedLayer(terrain, static_cast<u32>(layerIndex)))
    {
        terrain.selectedPaintLayer = -1;
        return;
    }

    terrain.selectedPaintLayer = layerIndex;
}

void InitializeTerrainWeightmaps(TerrainComponent& terrain)
{
    terrain.splatMapResolution = std::max(terrain.splatMapResolution, 1u);
    const u32 resolution = terrain.splatMapResolution;
    const usize texelCount = static_cast<usize>(resolution) * static_cast<usize>(resolution);

    terrain.weightmaps.resize(1u);
    TerrainWeightmap& weightmap = terrain.weightmaps[0];
    weightmap.resolution = resolution;
    weightmap.weights.assign(texelCount, glm::vec4(1.0f, 0.0f, 0.0f, 0.0f));
    weightmap.gpuTexture = Asset::AssetHandleBase::Invalid();
    ClearWeightmapDirtyRegion(weightmap);
    MarkWeightmapRegionDirty(weightmap, 0u, 0u, resolution - 1u, resolution - 1u);

    terrain.autoWeightmaps.clear();
    terrain.manualOverrideWeightmaps.clear();
    terrain.effectiveWeightmaps.clear();
    terrain.autoLayerWeightsDirty = true;
    terrain.effectiveLayerWeightsDirty = true;

    AssignFixedLayerMappings(terrain);
    ClampSelectedPaintLayer(terrain);
}

void EnsureTerrainSplatMaps(TerrainComponent& terrain)
{
    EnsurePrimaryWeightmapStorage(terrain);
    AssignFixedLayerMappings(terrain);

    ClampSelectedPaintLayer(terrain);
}

void InitializeTerrainSplatMap(TerrainComponent& terrain)
{
    InitializeTerrainWeightmaps(terrain);
}

void NormalizeTerrainWeightPixel(TerrainComponent& terrain, glm::vec4& pixel)
{
    pixel.x = std::clamp(pixel.x, 0.0f, 1.0f);
    pixel.y = std::clamp(pixel.y, 0.0f, 1.0f);
    pixel.z = std::clamp(pixel.z, 0.0f, 1.0f);
    pixel.w = std::clamp(pixel.w, 0.0f, 1.0f);

    for (u32 layerIndex = 0u; layerIndex < static_cast<u32>(TerrainComponent::MaxPaintLayers); ++layerIndex)
    {
        if (!IsManualPaintLayer(terrain, layerIndex))
        {
            SetWeightChannel(pixel, layerIndex, 0.0f);
        }
    }

    f32 usedSum = 0.0f;
    for (u32 layerIndex = 0u; layerIndex < static_cast<u32>(TerrainComponent::MaxPaintLayers); ++layerIndex)
    {
        if (!IsManualPaintLayer(terrain, layerIndex))
        {
            continue;
        }

        usedSum += GetWeightChannel(pixel, layerIndex);
    }

    if (usedSum <= kMinWeightSum)
    {
        pixel = glm::vec4(0.0f);
        if (IsManualPaintLayer(terrain, 0u))
        {
            pixel.x = 1.0f;
        }
        return;
    }

    const f32 invSum = 1.0f / usedSum;
    for (u32 layerIndex = 0u; layerIndex < static_cast<u32>(TerrainComponent::MaxPaintLayers); ++layerIndex)
    {
        if (!IsManualPaintLayer(terrain, layerIndex))
        {
            SetWeightChannel(pixel, layerIndex, 0.0f);
            continue;
        }

        SetWeightChannel(pixel, layerIndex, GetWeightChannel(pixel, layerIndex) * invSum);
    }
}

void NormalizeSplatWeight(glm::vec4& weight)
{
    weight.x = std::clamp(weight.x, 0.0f, 1.0f);
    weight.y = std::clamp(weight.y, 0.0f, 1.0f);
    weight.z = std::clamp(weight.z, 0.0f, 1.0f);
    weight.w = std::clamp(weight.w, 0.0f, 1.0f);

    const f32 total = weight.x + weight.y + weight.z + weight.w;
    if (total <= kMinWeightSum)
    {
        weight = glm::vec4(1.0f, 0.0f, 0.0f, 0.0f);
        return;
    }

    const f32 inv = 1.0f / total;
    weight *= inv;
}

void NormalizeAllSplatWeights(TerrainComponent& terrain)
{
    EnsureTerrainSplatMaps(terrain);
    NormalizeWeightmap(terrain);
    MarkTerrainEffectiveWeightsDirty(terrain);
}

void MarkTerrainAutoLayerWeightsDirty(TerrainComponent& terrain)
{
    terrain.autoLayerWeightsDirty = true;
    terrain.effectiveLayerWeightsDirty = true;
    terrain.effectiveWeightDirtyRegions.clear();
    for (TerrainWeightmap& autoWeightmap : terrain.autoWeightmaps)
    {
        if (autoWeightmap.resolution > 0u)
        {
            MarkWeightmapRegionDirty(
                autoWeightmap,
                0u,
                0u,
                autoWeightmap.resolution - 1u,
                autoWeightmap.resolution - 1u);
        }
        else
        {
            autoWeightmap.dirty = true;
        }
    }
    for (TerrainWeightmap& effectiveWeightmap : terrain.effectiveWeightmaps)
    {
        if (effectiveWeightmap.resolution > 0u)
        {
            MarkWeightmapRegionDirty(
                effectiveWeightmap,
                0u,
                0u,
                effectiveWeightmap.resolution - 1u,
                effectiveWeightmap.resolution - 1u);
        }
        else
        {
            effectiveWeightmap.dirty = true;
        }
    }
    terrain.foliage.grassVisibilityCache.dirty = true;
    terrain.foliage.grassSubmissionCache.dirty = true;
}

void MarkTerrainAutoLayerWeightsDirtyRegion(TerrainComponent& terrain,
                                            u32 minX,
                                            u32 minZ,
                                            u32 maxX,
                                            u32 maxZ)
{
    terrain.autoLayerWeightsDirty = true;
    for (TerrainWeightmap& autoWeightmap : terrain.autoWeightmaps)
    {
        MarkWeightmapRegionDirty(autoWeightmap, minX, minZ, maxX, maxZ);
    }
    MarkTerrainEffectiveWeightsDirtyRegion(terrain, minX, minZ, maxX, maxZ);
}

void MarkTerrainEffectiveWeightsDirty(TerrainComponent& terrain)
{
    terrain.effectiveLayerWeightsDirty = true;
    terrain.effectiveWeightDirtyRegions.clear();
    for (TerrainWeightmap& effectiveWeightmap : terrain.effectiveWeightmaps)
    {
        if (effectiveWeightmap.resolution > 0u)
        {
            MarkWeightmapRegionDirty(
                effectiveWeightmap,
                0u,
                0u,
                effectiveWeightmap.resolution - 1u,
                effectiveWeightmap.resolution - 1u);
        }
        else
        {
            effectiveWeightmap.dirty = true;
        }
    }
    terrain.foliage.grassVisibilityCache.dirty = true;
    terrain.foliage.grassSubmissionCache.dirty = true;
}

void MarkTerrainEffectiveWeightsDirtyRegion(TerrainComponent& terrain,
                                            u32 minX,
                                            u32 minZ,
                                            u32 maxX,
                                            u32 maxZ)
{
    terrain.effectiveLayerWeightsDirty = true;
    const u32 resolution = std::max(terrain.splatMapResolution, 1u);
    const u32 maxCoord = resolution - 1u;
    TerrainWeightDirtyRegion region{};
    region.x0 = std::min(minX, maxCoord);
    region.y0 = std::min(minZ, maxCoord);
    region.x1 = std::min(maxX, maxCoord);
    region.y1 = std::min(maxZ, maxCoord);
    if (region.x0 > region.x1 || region.y0 > region.y1)
    {
        return;
    }

    terrain.effectiveWeightDirtyRegions.push_back(region);
    for (TerrainWeightmap& effectiveWeightmap : terrain.effectiveWeightmaps)
    {
        MarkWeightmapRegionDirty(effectiveWeightmap, region.x0, region.y0, region.x1, region.y1);
    }
    terrain.foliage.grassVisibilityCache.dirty = true;
    terrain.foliage.grassSubmissionCache.dirty = true;
}

TerrainAutoLayerMaskValues EvaluateTerrainAutoLayerMasksAtUv(const TerrainComponent& terrain,
                                                              u32 layerIndex,
                                                              f32 u,
                                                              f32 v)
{
    TerrainAutoLayerMaskValues values{};
    if (layerIndex >= TerrainComponent::MaxPaintLayers || !terrain.paintLayerUsed[layerIndex])
    {
        values.heightMask = 0.0f;
        values.slopeMask = 0.0f;
        values.noiseMask = 0.0f;
        values.autoWeight = 0.0f;
        return values;
    }

    const TerrainPaintLayer& terrainLayer = terrain.paintLayers[layerIndex];
    if (terrainLayer.type == TerrainLayerType::AutoPlacement)
    {
        return EvaluateTerrainAutoPlacementSlotMasksAtUv(terrain, layerIndex, 0u, u, v);
    }

    const TerrainAutoLayerRule& rule = terrainLayer.autoRule;
    if (!rule.enabled)
    {
        values.autoWeight = 0.0f;
        return values;
    }

    const f32 safeHeightBlend = std::max(rule.heightBlendRange, 0.0f);
    const f32 safeSlopeBlend = std::max(rule.slopeBlendRange, 0.0f);
    const f32 worldHeight = SampleTerrainNormalizedHeightAtUv(terrain, u, v) * terrain.maxHeight;
    const f32 lower = SmoothStep(
        rule.minWorldHeight - safeHeightBlend,
        rule.minWorldHeight + safeHeightBlend,
        worldHeight);
    const f32 upper = 1.0f - SmoothStep(
        rule.maxWorldHeight - safeHeightBlend,
        rule.maxWorldHeight + safeHeightBlend,
        worldHeight);
    values.heightMask = std::clamp(lower * upper, 0.0f, 1.0f);

    const glm::vec3 normal = SampleTerrainNormalAtUv(terrain, u, v);
    const f32 slopeDegrees = std::acos(std::clamp(normal.y, 0.0f, 1.0f)) * (180.0f / kPi);
    const f32 slopeLower = SmoothStep(
        rule.minSlopeDegrees - safeSlopeBlend,
        rule.minSlopeDegrees + safeSlopeBlend,
        slopeDegrees);
    const f32 slopeUpper = 1.0f - SmoothStep(
        rule.maxSlopeDegrees - safeSlopeBlend,
        rule.maxSlopeDegrees + safeSlopeBlend,
        slopeDegrees);
    values.slopeMask = std::clamp(slopeLower * slopeUpper, 0.0f, 1.0f);

    if (rule.noiseScale > 0.0f && rule.noiseStrength > 0.0f)
    {
        const f32 worldX = std::clamp(u, 0.0f, 1.0f) * terrain.width;
        const f32 worldZ = std::clamp(v, 0.0f, 1.0f) * terrain.length;
        const f32 n = ValueNoise2D(worldX * rule.noiseScale, worldZ * rule.noiseScale);
        values.noiseMask = std::clamp(
            (1.0f - rule.noiseStrength) + ((1.0f + rule.noiseStrength) - (1.0f - rule.noiseStrength)) * n,
            0.0f,
            1.0f);
    }
    else
    {
        values.noiseMask = 1.0f;
    }

    values.autoWeight = std::clamp(
        values.heightMask * values.slopeMask * values.noiseMask * std::clamp(rule.weight, 0.0f, 1.0f),
        0.0f,
        1.0f);
    return values;
}

TerrainAutoLayerMaskValues EvaluateTerrainAutoPlacementSlotMasksAtUv(const TerrainComponent& terrain,
                                                                      u32 layerIndex,
                                                                      u32 slotIndex,
                                                                      f32 u,
                                                                      f32 v)
{
    TerrainAutoLayerMaskValues values{};
    if (!IsAutoPlacementLayer(terrain, layerIndex))
    {
        values.heightMask = 0.0f;
        values.slopeMask = 0.0f;
        values.noiseMask = 0.0f;
        values.autoWeight = 0.0f;
        return values;
    }

    const TerrainAutoPlacementLayer& autoLayer = terrain.paintLayers[layerIndex].autoPlacement;
    if (!autoLayer.enabled || slotIndex >= autoLayer.slots.size())
    {
        values.autoWeight = 0.0f;
        return values;
    }

    const TerrainAutoPlacementMaterialSlot& slot = autoLayer.slots[slotIndex];
    const f32 safeHeightBlend = std::max(slot.heightBlendRange, 0.0f);
    const f32 safeSlopeBlend = std::max(slot.slopeBlendRange, 0.0f);
    const f32 worldHeight = SampleTerrainNormalizedHeightAtUv(terrain, u, v) * terrain.maxHeight;
    const f32 lower = SmoothStep(
        slot.minHeight - safeHeightBlend,
        slot.minHeight + safeHeightBlend,
        worldHeight);
    const f32 upper = 1.0f - SmoothStep(
        slot.maxHeight - safeHeightBlend,
        slot.maxHeight + safeHeightBlend,
        worldHeight);
    values.heightMask = std::clamp(lower * upper, 0.0f, 1.0f);

    const glm::vec3 normal = SampleTerrainNormalAtUv(terrain, u, v);
    const f32 slopeDegrees = std::acos(std::clamp(normal.y, 0.0f, 1.0f)) * (180.0f / kPi);
    const f32 slopeLower = SmoothStep(
        slot.minSlopeDegrees - safeSlopeBlend,
        slot.minSlopeDegrees + safeSlopeBlend,
        slopeDegrees);
    const f32 slopeUpper = 1.0f - SmoothStep(
        slot.maxSlopeDegrees - safeSlopeBlend,
        slot.maxSlopeDegrees + safeSlopeBlend,
        slopeDegrees);
    values.slopeMask = std::clamp(slopeLower * slopeUpper, 0.0f, 1.0f);

    if (autoLayer.noiseScale > 0.0f && autoLayer.noiseStrength > 0.0f)
    {
        const f32 worldX = std::clamp(u, 0.0f, 1.0f) * terrain.width;
        const f32 worldZ = std::clamp(v, 0.0f, 1.0f) * terrain.length;
        const f32 n = ValueNoise2D(worldX * autoLayer.noiseScale, worldZ * autoLayer.noiseScale);
        values.noiseMask = std::clamp(
            (1.0f - autoLayer.noiseStrength) + ((1.0f + autoLayer.noiseStrength) - (1.0f - autoLayer.noiseStrength)) * n,
            0.0f,
            1.0f);
    }
    else
    {
        values.noiseMask = 1.0f;
    }

    f32 rawWeight = values.heightMask * values.slopeMask * values.noiseMask * std::clamp(slot.weight, 0.0f, 1.0f);
    const f32 softness = std::max(autoLayer.globalBlendSoftness, 0.001f);
    if (std::fabs(softness - 1.0f) > 1e-4f)
    {
        rawWeight = std::pow(std::clamp(rawWeight, 0.0f, 1.0f), 1.0f / softness);
    }
    values.autoWeight = std::clamp(rawWeight, 0.0f, 1.0f);
    return values;
}

const TerrainWeightmap* GetTerrainEffectiveWeightmap(const TerrainComponent& terrain, u32 weightmapIndex)
{
    if (weightmapIndex < terrain.effectiveWeightmaps.size())
    {
        const TerrainWeightmap& effective = terrain.effectiveWeightmaps[weightmapIndex];
        if (effective.resolution > 0u && !effective.weights.empty())
        {
            return &effective;
        }
    }

    if (weightmapIndex < terrain.weightmaps.size())
    {
        return &terrain.weightmaps[weightmapIndex];
    }

    return nullptr;
}

f32 SampleTerrainLayerWeight(const TerrainComponent& terrain,
                             u32 layerIndex,
                             f32 u,
                             f32 v,
                             bool useEffectiveWeights)
{
    if (layerIndex >= TerrainComponent::MaxPaintLayers
        || (useEffectiveWeights
            ? !IsTerrainRenderChannelUsed(terrain, layerIndex)
            : !IsManualPaintLayer(terrain, layerIndex)))
    {
        return 0.0f;
    }

    const TerrainPaintLayer& layer = terrain.paintLayers[layerIndex];
    const TerrainWeightmap* weightmap = useEffectiveWeights
        ? GetTerrainEffectiveWeightmap(terrain, 0u)
        : ((layer.weightmapIndex < terrain.weightmaps.size()) ? &terrain.weightmaps[layer.weightmapIndex] : nullptr);
    if (weightmap == nullptr || weightmap->resolution == 0u || weightmap->weights.empty())
    {
        return 0.0f;
    }

    const u32 x = static_cast<u32>(std::clamp(
        static_cast<i32>(std::lround(std::clamp(u, 0.0f, 1.0f) * static_cast<f32>(weightmap->resolution - 1u))),
        0,
        static_cast<i32>(weightmap->resolution - 1u)));
    const u32 z = static_cast<u32>(std::clamp(
        static_cast<i32>(std::lround(std::clamp(v, 0.0f, 1.0f) * static_cast<f32>(weightmap->resolution - 1u))),
        0,
        static_cast<i32>(weightmap->resolution - 1u)));
    const usize index = static_cast<usize>(z) * static_cast<usize>(weightmap->resolution) + static_cast<usize>(x);
    if (index >= weightmap->weights.size())
    {
        return 0.0f;
    }

    const u32 channelIndex = useEffectiveWeights ? layerIndex : layer.channelIndex;
    return std::clamp(GetWeightChannel(weightmap->weights[index], channelIndex), 0.0f, 1.0f);
}

bool IsTerrainRenderChannelUsed(const TerrainComponent& terrain, u32 channelIndex)
{
    if (channelIndex >= TerrainComponent::MaxPaintLayers)
    {
        return false;
    }

    if (IsManualPaintLayer(terrain, channelIndex))
    {
        return true;
    }

    u32 autoLayerIndex = 0u;
    u32 slotIndex = 0u;
    return FindAutoPlacementSlotForChannel(terrain, channelIndex, &autoLayerIndex, &slotIndex)
        && IsAutoPlacementLayer(terrain, autoLayerIndex)
        && terrain.paintLayers[autoLayerIndex].autoPlacement.enabled
        && slotIndex < terrain.paintLayers[autoLayerIndex].autoPlacement.slots.size();
}

Asset::AssetID ResolveTerrainRenderLayerMaterial(const TerrainComponent& terrain, u32 channelIndex)
{
    u32 autoLayerIndex = 0u;
    u32 slotIndex = 0u;
    if (FindAutoPlacementSlotForChannel(terrain, channelIndex, &autoLayerIndex, &slotIndex))
    {
        const TerrainAutoPlacementLayer& autoLayer = terrain.paintLayers[autoLayerIndex].autoPlacement;
        if (slotIndex < autoLayer.slots.size())
        {
            return autoLayer.slots[slotIndex].material;
        }
    }

    if (IsManualPaintLayer(terrain, channelIndex))
    {
        return terrain.paintLayers[channelIndex].material;
    }

    return Asset::AssetID::Invalid();
}

f32 ResolveTerrainRenderLayerTiling(const TerrainComponent& terrain, u32 channelIndex)
{
    u32 autoLayerIndex = 0u;
    u32 slotIndex = 0u;
    if (FindAutoPlacementSlotForChannel(terrain, channelIndex, &autoLayerIndex, &slotIndex))
    {
        return std::max(terrain.paintLayers[autoLayerIndex].tiling, 0.01f);
    }

    if (channelIndex < TerrainComponent::MaxPaintLayers)
    {
        return std::max(terrain.paintLayers[channelIndex].tiling, 0.01f);
    }

    return 1.0f;
}

void NormalizeEffectiveTerrainWeightPixel(const TerrainComponent& terrain, glm::vec4& pixel)
{
    pixel.x = std::clamp(pixel.x, 0.0f, 1.0f);
    pixel.y = std::clamp(pixel.y, 0.0f, 1.0f);
    pixel.z = std::clamp(pixel.z, 0.0f, 1.0f);
    pixel.w = std::clamp(pixel.w, 0.0f, 1.0f);

    f32 usedSum = 0.0f;
    for (u32 channelIndex = 0u; channelIndex < TerrainComponent::MaxPaintLayers; ++channelIndex)
    {
        if (!IsTerrainRenderChannelUsed(terrain, channelIndex))
        {
            SetWeightChannel(pixel, channelIndex, 0.0f);
            continue;
        }

        usedSum += GetWeightChannel(pixel, channelIndex);
    }

    if (usedSum <= kMinWeightSum)
    {
        pixel = glm::vec4(0.0f);
        for (u32 channelIndex = 0u; channelIndex < TerrainComponent::MaxPaintLayers; ++channelIndex)
        {
            if (IsTerrainRenderChannelUsed(terrain, channelIndex))
            {
                SetWeightChannel(pixel, channelIndex, 1.0f);
                break;
            }
        }
        return;
    }

    const f32 invSum = 1.0f / usedSum;
    for (u32 channelIndex = 0u; channelIndex < TerrainComponent::MaxPaintLayers; ++channelIndex)
    {
        if (!IsTerrainRenderChannelUsed(terrain, channelIndex))
        {
            SetWeightChannel(pixel, channelIndex, 0.0f);
            continue;
        }

        SetWeightChannel(pixel, channelIndex, GetWeightChannel(pixel, channelIndex) * invSum);
    }
}

void RegenerateTerrainEffectiveWeightmaps(TerrainComponent& terrain)
{
    const auto rebuildStartTime = std::chrono::high_resolution_clock::now();
    EnsureEffectiveWeightmapStorage(terrain);
    if (!terrain.effectiveLayerWeightsDirty
        && !terrain.autoLayerWeightsDirty
        && !terrain.effectiveWeightmaps.empty()
        && !terrain.effectiveWeightmaps[0].weights.empty())
    {
        return;
    }

    TerrainWeightmap& manual = terrain.weightmaps[0];
    TerrainWeightmap& autoGenerated = terrain.autoWeightmaps[0];
    TerrainWeightmap& manualOverrideMask = terrain.manualOverrideWeightmaps[0];
    TerrainWeightmap& effective = terrain.effectiveWeightmaps[0];
    const usize texelCount = manual.weights.size();
    if (autoGenerated.weights.size() != texelCount)
    {
        autoGenerated.weights.assign(texelCount, glm::vec4(0.0f));
    }
    if (manualOverrideMask.weights.size() != texelCount)
    {
        manualOverrideMask.weights.assign(texelCount, glm::vec4(0.0f));
    }
    if (effective.weights.size() != texelCount)
    {
        effective.weights.assign(texelCount, glm::vec4(1.0f, 0.0f, 0.0f, 0.0f));
    }

    const u32 resolution = std::max(manual.resolution, 1u);
    std::vector<TerrainWeightDirtyRegion> rebuildRegions = terrain.effectiveWeightDirtyRegions;
    bool fullRebuild = rebuildRegions.empty();
    if (fullRebuild)
    {
        TerrainWeightDirtyRegion fullRegion{};
        fullRegion.x0 = 0u;
        fullRegion.y0 = 0u;
        fullRegion.x1 = resolution - 1u;
        fullRegion.y1 = resolution - 1u;
        rebuildRegions.push_back(fullRegion);
    }

    u32 pixelsUpdated = 0u;
    const bool hasAutoLayers = HasEnabledAutoLayers(terrain);
    const f32 denom = static_cast<f32>(std::max(resolution, 1u) - 1u);
    for (const TerrainWeightDirtyRegion& dirtyRegion : rebuildRegions)
    {
        const u32 minX = std::min(dirtyRegion.x0, resolution - 1u);
        const u32 minZ = std::min(dirtyRegion.y0, resolution - 1u);
        const u32 maxX = std::min(dirtyRegion.x1, resolution - 1u);
        const u32 maxZ = std::min(dirtyRegion.y1, resolution - 1u);
        if (minX > maxX || minZ > maxZ)
        {
            continue;
        }

        for (u32 z = minZ; z <= maxZ; ++z)
        {
            for (u32 x = minX; x <= maxX; ++x)
            {
                const usize texelIndex = static_cast<usize>(z) * static_cast<usize>(resolution) + static_cast<usize>(x);
                if (texelIndex >= texelCount)
                {
                    continue;
                }

                const glm::vec4 manualPixel = manual.weights[texelIndex];
                glm::vec4 manualOnlyPixel(0.0f);

                for (u32 layerIndex = 0u; layerIndex < TerrainComponent::MaxPaintLayers; ++layerIndex)
                {
                    if (!IsManualPaintLayer(terrain, layerIndex))
                    {
                        continue;
                    }

                    const TerrainPaintLayer& layer = terrain.paintLayers[layerIndex];
                    const f32 manualWeight = std::clamp(GetWeightChannel(manualPixel, layer.channelIndex), 0.0f, 1.0f);
                    SetWeightChannel(manualOnlyPixel, layer.channelIndex, manualWeight);
                }

                glm::vec4 autoPixel(0.0f);
                if (hasAutoLayers)
                {
                    const f32 u = denom > 0.0f ? static_cast<f32>(x) / denom : 0.0f;
                    const f32 v = denom > 0.0f ? static_cast<f32>(z) / denom : 0.0f;
                    for (u32 autoLayerIndex = 0u; autoLayerIndex < TerrainComponent::MaxPaintLayers; ++autoLayerIndex)
                    {
                        if (!IsAutoPlacementLayer(terrain, autoLayerIndex))
                        {
                            continue;
                        }

                        const TerrainPaintLayer& layer = terrain.paintLayers[autoLayerIndex];
                        const TerrainAutoPlacementLayer& autoLayer = layer.autoPlacement;
                        if (!autoLayer.enabled)
                        {
                            continue;
                        }

                        const u32 slotCount = GetAutoPlacementSlotCountForLayer(layer);
                        f32 slotWeights[TerrainComponent::MaxPaintLayers] = {};
                        f32 slotWeightSum = 0.0f;
                        for (u32 slotIndex = 0u; slotIndex < slotCount; ++slotIndex)
                        {
                            if (autoLayerIndex + slotIndex >= TerrainComponent::MaxPaintLayers)
                            {
                                break;
                            }

                            const TerrainAutoLayerMaskValues masks = EvaluateTerrainAutoPlacementSlotMasksAtUv(
                                terrain,
                                autoLayerIndex,
                                slotIndex,
                                u,
                                v);
                            slotWeights[slotIndex] = masks.autoWeight;
                            slotWeightSum += slotWeights[slotIndex];
                        }

                        if (autoLayer.normalizeSlotWeights && slotWeightSum > kMinWeightSum)
                        {
                            const f32 invSlotWeightSum = 1.0f / slotWeightSum;
                            for (u32 slotIndex = 0u; slotIndex < slotCount; ++slotIndex)
                            {
                                slotWeights[slotIndex] *= invSlotWeightSum;
                            }
                        }

                        for (u32 slotIndex = 0u; slotIndex < slotCount; ++slotIndex)
                        {
                            const u32 channelIndex = autoLayerIndex + slotIndex;
                            if (channelIndex >= TerrainComponent::MaxPaintLayers)
                            {
                                break;
                            }

                            const f32 existingWeight = GetWeightChannel(autoPixel, channelIndex);
                            SetWeightChannel(autoPixel, channelIndex, std::max(existingWeight, slotWeights[slotIndex]));
                        }
                    }
                }

                NormalizeEffectiveTerrainWeightPixel(terrain, autoPixel);
                autoGenerated.weights[texelIndex] = autoPixel;

                const f32 globalManualOverride = std::clamp(
                    GetWeightChannel(manualOverrideMask.weights[texelIndex], 0u),
                    0.0f,
                    1.0f);

                glm::vec4 finalPixel(0.0f);
                for (u32 channelIndex = 0u; channelIndex < TerrainComponent::MaxPaintLayers; ++channelIndex)
                {
                    if (!IsTerrainRenderChannelUsed(terrain, channelIndex))
                    {
                        continue;
                    }

                    f32 channelManualOverride = globalManualOverride;
                    u32 ownerLayerIndex = 0u;
                    u32 ownerSlotIndex = 0u;
                    const bool hasAutoOwner = FindAutoPlacementSlotForChannel(
                        terrain,
                        channelIndex,
                        &ownerLayerIndex,
                        &ownerSlotIndex);
                    if (hasAutoOwner && IsAutoPlacementLayer(terrain, ownerLayerIndex))
                    {
                        const TerrainAutoPlacementLayer& autoLayer = terrain.paintLayers[ownerLayerIndex].autoPlacement;
                        switch (autoLayer.manualInteractionMode)
                        {
                            case TerrainAutoPaintMode::AutomaticOnly:
                            case TerrainAutoPaintMode::AutoPlusPaint:
                                channelManualOverride = 0.0f;
                                break;
                            case TerrainAutoPaintMode::AutoWithPaintExclusion:
                            case TerrainAutoPaintMode::PaintOverridesAuto:
                            default:
                                channelManualOverride = globalManualOverride;
                                break;
                        }
                    }
                    else if (IsManualPaintLayer(terrain, channelIndex))
                    {
                        channelManualOverride = 1.0f;
                    }

                    const f32 manualWeight = GetWeightChannel(manualOnlyPixel, channelIndex);
                    const f32 autoWeight = GetWeightChannel(autoPixel, channelIndex);
                    const f32 merged = autoWeight + (manualWeight - autoWeight) * channelManualOverride;
                    SetWeightChannel(finalPixel, channelIndex, std::clamp(merged, 0.0f, 1.0f));
                }

                NormalizeEffectiveTerrainWeightPixel(terrain, finalPixel);
                effective.weights[texelIndex] = finalPixel;
                ++pixelsUpdated;
            }
        }
    }

    for (const TerrainWeightDirtyRegion& dirtyRegion : rebuildRegions)
    {
        MarkWeightmapRegionDirty(autoGenerated, dirtyRegion.x0, dirtyRegion.y0, dirtyRegion.x1, dirtyRegion.y1);
        MarkWeightmapRegionDirty(effective, dirtyRegion.x0, dirtyRegion.y0, dirtyRegion.x1, dirtyRegion.y1);
    }

    const auto rebuildEndTime = std::chrono::high_resolution_clock::now();
    terrain.effectiveWeightStats.autoPlacementRebuildTimeMs =
        std::chrono::duration<f32, std::milli>(rebuildEndTime - rebuildStartTime).count();
    terrain.effectiveWeightStats.effectiveWeightDirtyRegions = static_cast<u32>(rebuildRegions.size());
    terrain.effectiveWeightStats.effectiveWeightPixelsUpdated = pixelsUpdated;
    if (fullRebuild)
    {
        ++terrain.effectiveWeightStats.effectiveWeightFullRebuildCount;
    }
    else
    {
        ++terrain.effectiveWeightStats.effectiveWeightPartialRebuildCount;
    }
    terrain.effectiveWeightStats.autoPlacementRebuildPending = false;
    terrain.effectiveWeightStats.autoPlacementWorkerBusy = false;
    terrain.autoLayerWeightsDirty = false;
    terrain.effectiveLayerWeightsDirty = false;
}

glm::ivec2 WorldToSplatCoordinate(const TerrainComponent& terrain, const glm::vec3& worldPosition)
{
    const i32 maxIndex = static_cast<i32>(std::max(terrain.splatMapResolution, 1u) - 1u);
    if (maxIndex <= 0)
    {
        return glm::ivec2(0, 0);
    }

    const f32 safeWidth = std::max(terrain.width, 0.001f);
    const f32 safeLength = std::max(terrain.length, 0.001f);
    const f32 u = std::clamp(worldPosition.x / safeWidth, 0.0f, 1.0f);
    const f32 v = std::clamp(worldPosition.z / safeLength, 0.0f, 1.0f);
    const i32 x = static_cast<i32>(std::lround(u * static_cast<f32>(maxIndex)));
    const i32 z = static_cast<i32>(std::lround(v * static_cast<f32>(maxIndex)));

    return glm::ivec2(
        std::clamp(x, 0, maxIndex),
        std::clamp(z, 0, maxIndex));
}

void ApplyTerrainLayerPaintBrush(TerrainComponent& terrain, const TerrainPaintBrushContext& context)
{
    if (!terrain.IsValid() || context.radius <= 0.0f)
    {
        return;
    }

    EnsureTerrainSplatMaps(terrain);
    EnsureEffectiveWeightmapStorage(terrain);

    const u32 layerIndex = context.layerIndex;
    if (layerIndex >= static_cast<u32>(TerrainComponent::MaxPaintLayers)
        || !IsManualPaintLayer(terrain, layerIndex))
    {
        return;
    }

    TerrainPaintLayer& selectedLayer = terrain.paintLayers[layerIndex];
    if (selectedLayer.locked || !selectedLayer.visible)
    {
        return;
    }

    if (selectedLayer.weightmapIndex != 0u)
    {
        return;
    }

    TerrainWeightmap* weightmap = GetPrimaryWeightmap(terrain);
    TerrainWeightmap* manualOverrideWeightmap = GetManualOverrideWeightmap(terrain);
    if (weightmap == nullptr
        || manualOverrideWeightmap == nullptr
        || weightmap->resolution == 0u
        || manualOverrideWeightmap->resolution != weightmap->resolution)
    {
        return;
    }

    const u32 resolution = weightmap->resolution;
    const usize texelCount = static_cast<usize>(resolution) * static_cast<usize>(resolution);
    if (weightmap->weights.size() != texelCount
        || manualOverrideWeightmap->weights.size() != texelCount)
    {
        return;
    }

    const f32 safeRadius = std::max(context.radius, 0.001f);
    const f32 paintStrength = std::clamp(context.strength, 0.0f, 1.0f);
    const f32 dt = std::max(context.deltaTime, 0.0f);
    if (paintStrength <= 0.0f || dt <= 0.0f)
    {
        return;
    }

    const glm::ivec2 center = WorldToSplatCoordinate(terrain, context.worldPosition);
    const f32 pixelsPerUnitX = static_cast<f32>(std::max(resolution, 1u) - 1u) / std::max(terrain.width, 0.001f);
    const f32 pixelsPerUnitZ = static_cast<f32>(std::max(resolution, 1u) - 1u) / std::max(terrain.length, 0.001f);
    const i32 radiusX = static_cast<i32>(std::ceil(safeRadius * pixelsPerUnitX));
    const i32 radiusZ = static_cast<i32>(std::ceil(safeRadius * pixelsPerUnitZ));
    const i32 maxIndex = static_cast<i32>(resolution - 1u);

    const i32 minX = std::clamp(center.x - std::max(radiusX, 1), 0, maxIndex);
    const i32 maxX = std::clamp(center.x + std::max(radiusX, 1), 0, maxIndex);
    const i32 minZ = std::clamp(center.y - std::max(radiusZ, 1), 0, maxIndex);
    const i32 maxZ = std::clamp(center.y + std::max(radiusZ, 1), 0, maxIndex);

    bool changed = false;
    u32 changedMinX = resolution - 1u;
    u32 changedMaxX = 0u;
    u32 changedMinZ = resolution - 1u;
    u32 changedMaxZ = 0u;
    constexpr f32 kChangeEpsilon = 1e-6f;

    for (i32 z = minZ; z <= maxZ; ++z)
    {
        for (i32 x = minX; x <= maxX; ++x)
        {
            const glm::vec3 sampleWorld = WeightmapPixelToWorld(terrain, resolution, x, z);
            const f32 distance = ComputeBrushDistance(context, context.worldPosition, sampleWorld);
            if (distance > safeRadius)
            {
                continue;
            }

            const f32 normalizedDistance = std::clamp(distance / safeRadius, 0.0f, 1.0f);
            const f32 falloff = ComputeBrushFalloff(normalizedDistance, context.brushFalloff);
            if (falloff <= 0.0f)
            {
                continue;
            }

            const f32 amount = std::max(paintStrength * falloff * dt, 0.0f);
            if (amount <= 0.0f)
            {
                continue;
            }

            const usize texelIndex = static_cast<usize>(z) * static_cast<usize>(resolution) + static_cast<usize>(x);
            glm::vec4 pixel = weightmap->weights[texelIndex];
            const glm::vec4 before = pixel;
            RecordPaintPixelBeforeEdit(context, terrain, static_cast<u32>(texelIndex), before);

            const u32 selectedChannel = selectedLayer.channelIndex;
            const f32 oldTarget = std::clamp(GetWeightChannel(pixel, selectedChannel), 0.0f, 1.0f);
            const f32 newTarget = oldTarget + (1.0f - oldTarget) * amount;
            const f32 delta = newTarget - oldTarget;
            SetWeightChannel(pixel, selectedChannel, std::clamp(newTarget, 0.0f, 1.0f));

            if (delta > 0.0f)
            {
                f32 reducibleTotal = 0.0f;
                for (u32 otherLayerIndex = 0u; otherLayerIndex < static_cast<u32>(TerrainComponent::MaxPaintLayers); ++otherLayerIndex)
                {
                    if (!IsManualPaintLayer(terrain, otherLayerIndex) || otherLayerIndex == layerIndex)
                    {
                        continue;
                    }

                    const TerrainPaintLayer& otherLayer = terrain.paintLayers[otherLayerIndex];
                    if (otherLayer.locked || !otherLayer.visible)
                    {
                        continue;
                    }

                    reducibleTotal += std::clamp(GetWeightChannel(pixel, otherLayer.channelIndex), 0.0f, 1.0f);
                }

                if (reducibleTotal > kMinWeightSum)
                {
                    for (u32 otherLayerIndex = 0u; otherLayerIndex < static_cast<u32>(TerrainComponent::MaxPaintLayers); ++otherLayerIndex)
                    {
                        if (!IsManualPaintLayer(terrain, otherLayerIndex) || otherLayerIndex == layerIndex)
                        {
                            continue;
                        }

                        const TerrainPaintLayer& otherLayer = terrain.paintLayers[otherLayerIndex];
                        if (otherLayer.locked || !otherLayer.visible)
                        {
                            continue;
                        }

                        const u32 otherChannel = otherLayer.channelIndex;
                        const f32 otherValue = GetWeightChannel(pixel, otherChannel);
                        const f32 reduced = otherValue - delta * (otherValue / reducibleTotal);
                        SetWeightChannel(pixel, otherChannel, reduced);
                    }
                }
            }

            NormalizeTerrainWeightPixel(terrain, pixel);

            glm::vec4 overridePixel = manualOverrideWeightmap->weights[texelIndex];
            const f32 oldOverride = std::clamp(GetWeightChannel(overridePixel, 0u), 0.0f, 1.0f);
            const f32 newOverride = oldOverride + (1.0f - oldOverride) * amount;
            SetWeightChannel(overridePixel, 0u, std::clamp(newOverride, 0.0f, 1.0f));
            SetWeightChannel(overridePixel, 1u, 0.0f);
            SetWeightChannel(overridePixel, 2u, 0.0f);
            SetWeightChannel(overridePixel, 3u, 0.0f);

            const bool weightChanged =
                (std::fabs(pixel.x - before.x) > kChangeEpsilon)
                || std::fabs(pixel.y - before.y) > kChangeEpsilon
                || std::fabs(pixel.z - before.z) > kChangeEpsilon
                || std::fabs(pixel.w - before.w) > kChangeEpsilon;
            const bool overrideChanged = std::fabs(newOverride - oldOverride) > kChangeEpsilon;
            if (weightChanged || overrideChanged)
            {
                weightmap->weights[texelIndex] = pixel;
                manualOverrideWeightmap->weights[texelIndex] = overridePixel;
                changed = true;
                const u32 ux = static_cast<u32>(x);
                const u32 uz = static_cast<u32>(z);
                changedMinX = std::min(changedMinX, ux);
                changedMaxX = std::max(changedMaxX, ux);
                changedMinZ = std::min(changedMinZ, uz);
                changedMaxZ = std::max(changedMaxZ, uz);
            }
        }
    }

    if (changed)
    {
        MarkWeightmapRegionDirty(*weightmap, changedMinX, changedMinZ, changedMaxX, changedMaxZ);
        MarkWeightmapRegionDirty(*manualOverrideWeightmap, changedMinX, changedMinZ, changedMaxX, changedMaxZ);
        MarkTerrainEffectiveWeightsDirtyRegion(terrain, changedMinX, changedMinZ, changedMaxX, changedMaxZ);
    }
}

void ApplyTerrainPaintBrush(TerrainComponent& terrain, const TerrainPaintBrushContext& context)
{
    ApplyTerrainLayerPaintBrush(terrain, context);
}

bool CanPlaceFoliageInstance(const ECS::Registry& scene,
                             const TerrainComponent& foliageOwner,
                             const Mat4x4& foliageOwnerWorldMatrix,
                             const FoliageType& type,
                             const FoliageSurfaceHit& hit,
                             uint32_t selectedFoliageType)
{
    if (!hit.hit || !type.enabled)
    {
        return false;
    }

    if (hit.surfaceType == FoliageSurfaceType::Terrain)
    {
        if (!type.paintOnTerrain)
        {
            return false;
        }
    }
    else if (hit.surfaceType == FoliageSurfaceType::StaticMesh)
    {
        if (!type.paintOnStaticMeshes)
        {
            return false;
        }
    }
    else
    {
        return false;
    }

    const glm::vec3 normalizedNormal = glm::normalize(hit.normal);
    const f32 clampedNormalY = std::clamp(normalizedNormal.y, -1.0f, 1.0f);
    const f32 slopeDegrees = std::acos(clampedNormalY) * (180.0f / 3.14159265358979323846f);
    if (slopeDegrees < type.minSlope || slopeDegrees > type.maxSlope)
    {
        return false;
    }

    if (hit.position.y < type.minHeight || hit.position.y > type.maxHeight)
    {
        return false;
    }

    if (hit.surfaceType == FoliageSurfaceType::Terrain && type.useLayerMask)
    {
        if (type.terrainLayerIndex < 0
            || static_cast<u32>(type.terrainLayerIndex) >= static_cast<u32>(TerrainComponent::MaxPaintLayers))
        {
            return false;
        }

        const TerrainComponent* terrainSurface = scene.TryGetComponent<TerrainComponent>(hit.entity);
        if (terrainSurface == nullptr)
        {
            return false;
        }

        const f32 minLayerWeight = std::clamp(type.minLayerWeight, 0.0f, 1.0f);
        const f32 sampledWeight = SampleLayerWeightAtTerrainHit(
            *terrainSurface,
            hit,
            static_cast<u32>(type.terrainLayerIndex));
        if (sampledWeight < minLayerWeight)
        {
            return false;
        }
    }

    if (HasFoliageSpacingConflict(
            foliageOwner,
            foliageOwnerWorldMatrix,
            type,
            hit,
            selectedFoliageType))
    {
        return false;
    }

    return true;
}

void ApplyFoliageBrush(ECS::Registry& scene,
                       TerrainComponent& foliageOwner,
                       const Mat4x4& foliageOwnerWorldMatrix,
                       const FoliageBrushContext& context)
{
    ZoneScopedN("Grass painting");
    const auto paintStart = std::chrono::high_resolution_clock::now();
    TerrainFoliageComponent& foliage = foliageOwner.foliage;
    const Mat4x4 foliageOwnerInverseWorld = foliageOwnerWorldMatrix.Inverse();
    EnsureFoliageCellData(foliageOwner);

    if (context.mode == FoliagePlacementMode::Erase)
    {
        ZoneScopedN("Grass erase query");
        const auto eraseStart = std::chrono::high_resolution_clock::now();
        const f32 eraseRadius = std::max(context.brushRadius, 0.0f);
        const glm::vec3 localCenter = foliageOwnerInverseWorld.TransformPoint(Vec3(context.worldPosition)).Glm();
        const f32 localRadius = ComputeLocalFoliageRadius(foliageOwnerWorldMatrix, eraseRadius);
        std::vector<FoliageInstance> removedInstances{};
        const u32 selectedType = (context.selectedFoliageType < foliage.foliageTypes.size())
            ? context.selectedFoliageType
            : std::numeric_limits<u32>::max();
        RemoveFoliageInstancesInRadius(
            foliageOwner,
            localCenter,
            localRadius,
            selectedType,
            &removedInstances);
        if (context.recordInstanceRemoved != nullptr)
        {
            for (const FoliageInstance& removed : removedInstances)
            {
                context.recordInstanceRemoved(context.recordInstanceUserData, removed);
            }
        }

        const auto eraseEnd = std::chrono::high_resolution_clock::now();
        foliage.stats.eraseQueryCpuMs = static_cast<f32>(
            std::chrono::duration<double, std::milli>(eraseEnd - eraseStart).count());
        return;
    }

    if (context.selectedFoliageType >= foliage.foliageTypes.size())
    {
        return;
    }

    FoliageType& foliageType = foliage.foliageTypes[context.selectedFoliageType];
    if (!foliageType.enabled)
    {
        return;
    }

    const f32 minScale = std::max(foliageType.minScale, 0.0f);
    const f32 maxScale = std::max(foliageType.maxScale, minScale);
    const f32 paintRadius = std::max(context.brushRadius, 0.0f);

    static thread_local std::mt19937 s_rng{std::random_device{}()};
    static thread_local const TerrainComponent* s_lastLoggedPlacementOwner = nullptr;
    static thread_local u64 s_lastLoggedPlacementStrokeId = 0ull;
    bool changed = false;
    bool loggedPlacementDebugThisCall = false;

    const auto tryPlaceAtRay = [&](const Ray& projectionRay)
    {
        const FoliageSurfaceHit surfaceHit = RaycastFoliageSurface(scene, projectionRay);
        if (!CanPlaceFoliageInstance(
                scene,
                foliageOwner,
                foliageOwnerWorldMatrix,
                foliageType,
                surfaceHit,
                context.selectedFoliageType))
        {
            return;
        }

        const glm::vec3 hitNormal = glm::normalize(surfaceHit.normal);
        const f32 yaw = foliageType.randomYaw
            ? RandomRange(s_rng, 0.0f, 6.28318530717958647692f)
            : 0.0f;
        const glm::quat yawRotation = glm::angleAxis(yaw, glm::vec3(0.0f, 1.0f, 0.0f));
        const glm::quat alignRotation = foliageType.alignToSurface
            ? BuildSurfaceAlignmentRotation(hitNormal)
            : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
        const glm::vec3 localPosition = foliageOwnerInverseWorld.TransformPoint(Vec3(surfaceHit.position)).Glm();
        if (!IsWithinTerrainLocalFoliageBounds(foliageOwner, localPosition))
        {
            GEN_LOG_WARN(
                kLogCategory,
                "[FoliagePaint] Instance position outside terrain local bounds. local=(%.3f, %.3f, %.3f) boundsX=[0, %.3f] boundsZ=[0, %.3f]",
                localPosition.x,
                localPosition.y,
                localPosition.z,
                foliageOwner.width,
                foliageOwner.length);
            return;
        }

        FoliageInstance instance{};
        instance.position = localPosition;
        instance.normal = hitNormal;
        instance.rotation = glm::normalize(alignRotation * yawRotation);
        instance.scale = glm::vec3(RandomRange(s_rng, minScale, maxScale));
        instance.foliageTypeIndex = static_cast<uint32_t>(context.selectedFoliageType);
        instance.typeId = FoliageTypeId(instance.foliageTypeIndex);
        instance.sourceSurface = surfaceHit.entity;
        instance.sourceSurfaceType = surfaceHit.surfaceType;

        instance.id = AddFoliageInstance(foliageOwner, instance);

        const bool shouldLogPlacementDebug = (context.strokeId != 0ull)
            ? (s_lastLoggedPlacementOwner != &foliageOwner
                || s_lastLoggedPlacementStrokeId != context.strokeId)
            : !loggedPlacementDebugThisCall;
        if (shouldLogPlacementDebug)
        {
            const Vec3 terrainWorldTranslation = foliageOwnerWorldMatrix.GetTranslation();
            GEN_LOG_INFO(
                kLogCategory,
                "[FoliagePaint] hit world position=(%.3f, %.3f, %.3f) converted local position=(%.3f, %.3f, %.3f) terrain world translation=(%.3f, %.3f, %.3f) stored instance position=(%.3f, %.3f, %.3f)",
                surfaceHit.position.x,
                surfaceHit.position.y,
                surfaceHit.position.z,
                localPosition.x,
                localPosition.y,
                localPosition.z,
                terrainWorldTranslation.x,
                terrainWorldTranslation.y,
                terrainWorldTranslation.z,
                instance.position.x,
                instance.position.y,
                instance.position.z);

            if (context.strokeId != 0ull)
            {
                s_lastLoggedPlacementOwner = &foliageOwner;
                s_lastLoggedPlacementStrokeId = context.strokeId;
            }
            else
            {
                loggedPlacementDebugThisCall = true;
            }
        }

        if (context.recordInstanceAdded != nullptr)
        {
            context.recordInstanceAdded(context.recordInstanceUserData, instance);
        }

        changed = true;
    };

    if (context.mode == FoliagePlacementMode::Single)
    {
        const Ray singleRay = context.useSurfaceRayProjection
            ? context.surfaceRay
            : Ray(
                Vec3(context.worldPosition) + Vec3(0.0f, 2048.0f, 0.0f),
                Vec3(0.0f, -1.0f, 0.0f));
        tryPlaceAtRay(singleRay);
    }
    else if (context.mode == FoliagePlacementMode::Paint && paintRadius > 0.0f)
    {
        FoliageBrushContext densityContext = context;
        densityContext.density = ComputeMeshPaintAttemptDensity(context, foliageType);
        const u32 candidateCount = ComputePaintCandidateCount(densityContext);
        constexpr f32 kProjectionEpsilon = 1e-6f;
        Vec3 projectedDirection = context.surfaceRay.direction.NormalizedSafe();
        if (projectedDirection.LengthSquared() <= kProjectionEpsilon * kProjectionEpsilon)
        {
            projectedDirection = Vec3(0.0f, -1.0f, 0.0f);
        }

        glm::vec3 surfaceNormal = glm::normalize(context.worldNormal);
        if (glm::dot(surfaceNormal, surfaceNormal) <= kProjectionEpsilon * kProjectionEpsilon)
        {
            surfaceNormal = glm::vec3(0.0f, 1.0f, 0.0f);
        }
        glm::vec3 tangent = glm::cross(glm::vec3(0.0f, 1.0f, 0.0f), surfaceNormal);
        if (glm::dot(tangent, tangent) <= kProjectionEpsilon * kProjectionEpsilon)
        {
            tangent = glm::cross(glm::vec3(1.0f, 0.0f, 0.0f), surfaceNormal);
        }
        tangent = glm::normalize(tangent);
        const glm::vec3 bitangent = glm::normalize(glm::cross(surfaceNormal, tangent));

        for (u32 i = 0u; i < candidateCount; ++i)
        {
            const f32 radiusFactor = std::sqrt(RandomRange(s_rng, 0.0f, 1.0f));
            const f32 angle = RandomRange(s_rng, 0.0f, 6.28318530717958647692f);
            const glm::vec2 offset(
                std::cos(angle) * paintRadius * radiusFactor,
                std::sin(angle) * paintRadius * radiusFactor);

            Vec3 candidateOrigin{};
            Vec3 candidateDirection{};
            if (context.useSurfaceRayProjection)
            {
                const glm::vec3 planarOffset = tangent * offset.x + bitangent * offset.y;
                candidateDirection = projectedDirection;
                candidateOrigin = Vec3(context.worldPosition + planarOffset) - candidateDirection * 0.05f;
            }
            else
            {
                candidateOrigin = Vec3(context.worldPosition) + Vec3(offset.x, 2048.0f, offset.y);
                candidateDirection = Vec3(0.0f, -1.0f, 0.0f);
            }
            tryPlaceAtRay(Ray(candidateOrigin, candidateDirection));
        }
    }

    if (changed)
    {
        foliage.dirtyAllBatches = false;
        foliage.dirty = true;
    }

    const auto paintEnd = std::chrono::high_resolution_clock::now();
    foliage.stats.paintingCpuMs = static_cast<f32>(
        std::chrono::duration<double, std::milli>(paintEnd - paintStart).count());
}

Asset::AssetID ResolveTerrainBaseMaterial(const TerrainComponent& terrain)
{
    for (u32 layerIndex = 0u; layerIndex < static_cast<u32>(TerrainComponent::MaxPaintLayers); ++layerIndex)
    {
        if (!IsTerrainRenderChannelUsed(terrain, layerIndex))
        {
            continue;
        }

        const Asset::AssetID material = ResolveTerrainRenderLayerMaterial(terrain, layerIndex);
        if (material.IsValid())
        {
            return material;
        }
    }

    return terrain.material;
}

} // namespace Genesis::Scene
