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
        if (!terrain.paintLayerUsed[layerIndex])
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
        || !terrain.paintLayerUsed[layerIndex])
    {
        return 0.0f;
    }

    const TerrainPaintLayer& layer = terrain.paintLayers[layerIndex];
    if (layer.weightmapIndex >= terrain.weightmaps.size())
    {
        return 0.0f;
    }

    const TerrainWeightmap& weightmap = terrain.weightmaps[layer.weightmapIndex];
    if (weightmap.resolution == 0u || weightmap.weights.empty())
    {
        return 0.0f;
    }

    if (terrain.heightResolution < 2u)
    {
        return 0.0f;
    }

    const f32 u = static_cast<f32>(hit.terrainSampleX) / static_cast<f32>(terrain.heightResolution - 1u);
    const f32 v = static_cast<f32>(hit.terrainSampleZ) / static_cast<f32>(terrain.heightResolution - 1u);
    const u32 splatX = static_cast<u32>(std::lround(
        std::clamp(u, 0.0f, 1.0f) * static_cast<f32>(weightmap.resolution - 1u)));
    const u32 splatZ = static_cast<u32>(std::lround(
        std::clamp(v, 0.0f, 1.0f) * static_cast<f32>(weightmap.resolution - 1u)));
    const usize index = static_cast<usize>(splatZ) * static_cast<usize>(weightmap.resolution)
        + static_cast<usize>(splatX);
    if (index >= weightmap.weights.size())
    {
        return 0.0f;
    }

    return std::clamp(GetWeightChannel(weightmap.weights[index], layer.channelIndex), 0.0f, 1.0f);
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

    const u32 usedLayerCount = CountUsedLayers(terrain);
    if (usedLayerCount >= TerrainComponent::MaxPaintLayers)
    {
        ClampSelectedPaintLayer(terrain);
        return false;
    }

    const u32 slotIndex = (usedLayerCount == 0u) ? 0u : FindFirstUnusedLayer(terrain);
    if (slotIndex >= static_cast<u32>(TerrainComponent::MaxPaintLayers))
    {
        ClampSelectedPaintLayer(terrain);
        return false;
    }

    TerrainPaintLayer sanitizedLayer = layer;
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
        if (usedLayerCount == 0u)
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
    if (layerIndex == 0u && usedLayerCount > 1u)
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
        if (!terrain.paintLayerUsed[layerIndex])
        {
            SetWeightChannel(pixel, layerIndex, 0.0f);
        }
    }

    f32 usedSum = 0.0f;
    for (u32 layerIndex = 0u; layerIndex < static_cast<u32>(TerrainComponent::MaxPaintLayers); ++layerIndex)
    {
        if (!terrain.paintLayerUsed[layerIndex])
        {
            continue;
        }

        usedSum += GetWeightChannel(pixel, layerIndex);
    }

    if (usedSum <= kMinWeightSum)
    {
        pixel = glm::vec4(1.0f, 0.0f, 0.0f, 0.0f);
        return;
    }

    const f32 invSum = 1.0f / usedSum;
    for (u32 layerIndex = 0u; layerIndex < static_cast<u32>(TerrainComponent::MaxPaintLayers); ++layerIndex)
    {
        if (!terrain.paintLayerUsed[layerIndex])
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

    const u32 layerIndex = context.layerIndex;
    if (layerIndex >= static_cast<u32>(TerrainComponent::MaxPaintLayers)
        || !IsUsedLayer(terrain, layerIndex))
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
    if (weightmap == nullptr || weightmap->resolution == 0u)
    {
        return;
    }

    const u32 resolution = weightmap->resolution;
    const usize texelCount = static_cast<usize>(resolution) * static_cast<usize>(resolution);
    if (weightmap->weights.size() != texelCount)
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
            f32 selectedBefore = GetWeightChannel(pixel, selectedChannel);
            f32 selectedAfter = std::clamp(selectedBefore + amount, 0.0f, 1.0f);
            SetWeightChannel(pixel, selectedChannel, selectedAfter);

            const f32 selectedDelta = std::max(selectedAfter - selectedBefore, 0.0f);
            if (selectedDelta > 0.0f)
            {
                f32 reducibleTotal = 0.0f;
                for (u32 otherLayerIndex = 0u; otherLayerIndex < static_cast<u32>(TerrainComponent::MaxPaintLayers); ++otherLayerIndex)
                {
                    if (!terrain.paintLayerUsed[otherLayerIndex] || otherLayerIndex == layerIndex)
                    {
                        continue;
                    }

                    const TerrainPaintLayer& otherLayer = terrain.paintLayers[otherLayerIndex];
                    if (otherLayer.locked || !otherLayer.visible)
                    {
                        continue;
                    }

                    reducibleTotal += GetWeightChannel(pixel, otherLayer.channelIndex);
                }

                if (reducibleTotal > kMinWeightSum)
                {
                    const f32 reductionScale = std::min(selectedDelta / reducibleTotal, 1.0f);
                    for (u32 otherLayerIndex = 0u; otherLayerIndex < static_cast<u32>(TerrainComponent::MaxPaintLayers); ++otherLayerIndex)
                    {
                        if (!terrain.paintLayerUsed[otherLayerIndex] || otherLayerIndex == layerIndex)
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
                        const f32 reduced = std::clamp(otherValue * (1.0f - reductionScale), 0.0f, 1.0f);
                        SetWeightChannel(pixel, otherChannel, reduced);
                    }
                }
            }

            NormalizeTerrainWeightPixel(terrain, pixel);

            if (std::fabs(pixel.x - before.x) > kChangeEpsilon
                || std::fabs(pixel.y - before.y) > kChangeEpsilon
                || std::fabs(pixel.z - before.z) > kChangeEpsilon
                || std::fabs(pixel.w - before.w) > kChangeEpsilon)
            {
                weightmap->weights[texelIndex] = pixel;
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
        if (!terrain.paintLayerUsed[layerIndex])
        {
            continue;
        }

        const TerrainPaintLayer& layer = terrain.paintLayers[layerIndex];
        if (layer.visible && layer.material.IsValid())
        {
            return layer.material;
        }
    }

    return terrain.material;
}

} // namespace Genesis::Scene
