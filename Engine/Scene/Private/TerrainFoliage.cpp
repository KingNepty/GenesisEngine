#include <Genesis/Scene/TerrainComponent.h>

#include <Genesis/Core/Math/Quat.h>
#include <Genesis/JobSystem/Counter.h>
#include <Genesis/JobSystem/JobSystem.h>
#include <Genesis/Scene/TerrainInteraction.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_set>

#include <tracy/Tracy.hpp>

namespace Genesis::Scene
{

namespace
{

struct ProceduralGrassTerrainLayerSnapshot
{
    u32 resolution = 0u;
    u32 channelIndex = 0u;
    bool valid = false;
    std::vector<glm::vec4> weights{};
};

struct ProceduralGrassTerrainSnapshot
{
    f32 width = 1.0f;
    f32 length = 1.0f;
    u32 heightResolution = 0u;
    std::vector<f32> heightData{};
    std::array<bool, TerrainComponent::MaxPaintLayers> paintLayerUsed{};
    std::array<ProceduralGrassTerrainLayerSnapshot, TerrainComponent::MaxPaintLayers> layers{};
};

struct GrassTileGenerationWorkItem
{
    GrassTileGenerationJob job{};
    const ProceduralGrassTerrainSnapshot* terrainSnapshot = nullptr;
    FoliageType foliageType{};
    std::vector<float> densityMap{};
    GrassTileGenerationResult result{};
};
constexpr f32 kGrassDefaultDensity = 0.5f;
constexpr i32 kTreeCellCoordOffset = 1 << 27;
constexpr u32 kMaxProceduralGrassCandidatesPerAxis = 64u;

[[nodiscard]] u32 ComputeProceduralGrassCandidatesPerAxis(u32 baseCandidatesPerAxis, f32 baseDensity)
{
    // Over-1 base density increases sampling resolution; acceptance stays in [0,1].
    const u32 baseCandidates = std::clamp(baseCandidatesPerAxis, 1u, kMaxProceduralGrassCandidatesPerAxis);
    const f32 densityScale = std::max(baseDensity, 1.0f);
    const f32 scaledCandidates = std::ceil(static_cast<f32>(baseCandidates) * densityScale);
    const u32 clampedCandidates = static_cast<u32>(std::max(1.0f, scaledCandidates));
    return std::clamp(clampedCandidates, 1u, kMaxProceduralGrassCandidatesPerAxis);
}

[[nodiscard]] u32 ComputeProceduralGrassCandidatesPerAxis(const FoliageType& type)
{
    return ComputeProceduralGrassCandidatesPerAxis(type.proceduralCandidatesPerAxis, type.proceduralBaseDensity);
}

[[nodiscard]] f32 DistanceSquaredPointToAabbXZ(const Vec3& point, const AABB& bounds)
{
    const f32 closestX = std::clamp(point.x, bounds.min.x, bounds.max.x);
    const f32 closestZ = std::clamp(point.z, bounds.min.z, bounds.max.z);
    const f32 dx = point.x - closestX;
    const f32 dz = point.z - closestZ;
    return dx * dx + dz * dz;
}

[[nodiscard]] u64 HashCombineLocal(u64 seed, u64 value)
{
    return seed ^ (value + 0x9e3779b97f4a7c15ull + (seed << 6ull) + (seed >> 2ull));
}

[[nodiscard]] f32 GetWeightChannelLocal(const glm::vec4& value, u32 channel)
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

[[nodiscard]] f32 SampleLayerWeightAtSample(const TerrainComponent& terrain,
                                             glm::ivec2 sampleCoord,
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

    const f32 u = static_cast<f32>(sampleCoord.x) / static_cast<f32>(terrain.heightResolution - 1u);
    const f32 v = static_cast<f32>(sampleCoord.y) / static_cast<f32>(terrain.heightResolution - 1u);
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

    return std::clamp(GetWeightChannelLocal(weightmap.weights[index], layer.channelIndex), 0.0f, 1.0f);
}

struct FoliageBuildInstanceRef
{
    u64 instanceId = 0ull;
    glm::vec3 position = glm::vec3(0.0f);
    Mat4x4 transform = Mat4x4::Identity();
    AABB bounds{};
};

void NormalizeFoliageTypeSettings(FoliageType& type)
{
    type.enableCollisions = type.enableCollision && type.enableCollisions;
    type.enableCollision = type.enableCollisions;
    type.density = std::max(type.density, 0.0f);
    type.minScale = std::max(type.minScale, 0.0f);
    type.maxScale = std::max(type.maxScale, type.minScale);
    type.minSpacing = std::max(type.minSpacing, 0.0f);
    type.minSlope = std::clamp(type.minSlope, 0.0f, 90.0f);
    type.maxSlope = std::clamp(type.maxSlope, type.minSlope, 90.0f);
    type.maxHeight = std::max(type.maxHeight, type.minHeight);
    type.cullStartDistance = std::max(type.cullStartDistance, 0.0f);
    type.cullEndDistance = std::max(type.cullEndDistance, type.cullStartDistance);
    type.minLayerWeight = std::clamp(type.minLayerWeight, 0.0f, 1.0f);

    if (!IsProceduralGrassRenderType(type.renderType))
    {
        return;
    }

    if (type.proceduralBaseDensity <= 0.0f)
    {
        type.proceduralBaseDensity = kGrassDefaultDensity;
    }

    type.proceduralCellSize = std::max(type.proceduralCellSize, 0.1f);
    type.proceduralCullDistance = std::max(type.proceduralCullDistance, 0.0f);
    type.proceduralFadeDistance = std::max(type.proceduralFadeDistance, 0.0f);
    type.proceduralPatchScale = std::max(type.proceduralPatchScale, 0.0001f);
    type.proceduralPatchThreshold = std::clamp(type.proceduralPatchThreshold, 0.0f, 1.0f);
    type.proceduralCandidatesPerAxis = std::clamp(type.proceduralCandidatesPerAxis, 1u, 64u);
    type.proceduralJitterStrength = std::clamp(type.proceduralJitterStrength, 0.0f, 1.0f);
    type.cellsPerRenderChunk = std::max(type.cellsPerRenderChunk, 1u);
    type.proceduralGenerationRadiusExtra = std::max(type.proceduralGenerationRadiusExtra, 0.0f);
    type.proceduralChunkUnloadHysteresis = std::max(type.proceduralChunkUnloadHysteresis, 0.0f);
    type.proceduralChunkBoundsPadding = std::max(type.proceduralChunkBoundsPadding, 0.0f);
    type.maxTotalGpuGrassInstances = std::max(type.maxTotalGpuGrassInstances, 1u);
    type.cellRandomOffsetStrength = std::clamp(type.cellRandomOffsetStrength, 0.0f, 2.0f);
    type.proceduralSurfaceOffset = std::clamp(type.proceduralSurfaceOffset, 0.0f, 0.05f);
    type.cellRotationRangeDegrees = 0.0f;
    type.densityVariationScale = std::max(type.densityVariationScale, 0.0f);
    type.densityVariationStrength = std::clamp(type.densityVariationStrength, 0.0f, 1.0f);

    if (type.lodLevels.empty())
    {
        type.lodLevels =
        {
            ProceduralGrassLODLevel{ .name = "LOD 0", .startDistance = 0.0f, .candidatesPerAxis = 8u, .densityMultiplier = 1.0f, .jitterMultiplier = 1.0f, .maxInstancesPerChunk = 4096u, .enabled = true },
            ProceduralGrassLODLevel{ .name = "LOD 1", .startDistance = 35.0f, .candidatesPerAxis = 6u, .densityMultiplier = 0.75f, .jitterMultiplier = 1.0f, .maxInstancesPerChunk = 3072u, .enabled = true },
            ProceduralGrassLODLevel{ .name = "LOD 2", .startDistance = 65.0f, .candidatesPerAxis = 4u, .densityMultiplier = 0.45f, .jitterMultiplier = 1.0f, .maxInstancesPerChunk = 2048u, .enabled = true },
            ProceduralGrassLODLevel{ .name = "LOD 3", .startDistance = 95.0f, .candidatesPerAxis = 2u, .densityMultiplier = 0.20f, .jitterMultiplier = 1.0f, .maxInstancesPerChunk = 1024u, .enabled = true }
        };
    }

    for (usize lodIndex = 0u; lodIndex < type.lodLevels.size(); ++lodIndex)
    {
        ProceduralGrassLODLevel& lod = type.lodLevels[lodIndex];
        lod.name = "LOD " + std::to_string(lodIndex);

        lod.startDistance = std::max(lod.startDistance, 0.0f);
        lod.candidatesPerAxis = std::clamp(lod.candidatesPerAxis, 1u, 64u);
        lod.densityMultiplier = std::max(lod.densityMultiplier, 0.0f);
        lod.jitterMultiplier = std::clamp(lod.jitterMultiplier, 0.0f, 4.0f);
        if (lod.minScale <= 0.0f && lod.maxScale <= 0.0f)
        {
            lod.minScale = type.maxScale;
            lod.maxScale = type.maxScale;
        }
        lod.minScale = std::max(lod.minScale, 0.0f);
        lod.maxScale = std::max(lod.maxScale, lod.minScale);
        lod.maxInstancesPerChunk = std::max(lod.maxInstancesPerChunk, 1u);
        if (lod.materialSlots.empty() && lod.material.IsValid())
        {
            lod.materialSlots.push_back(lod.material);
        }
        if (!lod.materialSlots.empty())
        {
            lod.material = lod.materialSlots[0];
        }
    }

    for (GrassLayerMask& layerMask : type.proceduralAllowedTerrainLayers)
    {
        layerMask.minWeight = std::clamp(layerMask.minWeight, 0.0f, 1.0f);
        layerMask.influence = std::max(layerMask.influence, 0.0f);
        const u32 rawMode = static_cast<u32>(layerMask.mode);
        layerMask.mode = rawMode <= static_cast<u32>(GrassLayerMaskMode::Exclude)
            ? static_cast<GrassLayerMaskMode>(rawMode)
            : GrassLayerMaskMode::Include;
    }

    // Keep authored order stable for editor interactions. LOD selection logic
    // resolves by highest eligible startDistance and does not require sorted storage.
}

[[nodiscard]] std::vector<AssetHandle> BuildFoliageMaterialSlots(const FoliageType& type)
{
    if (!type.materialSlots.empty())
    {
        return type.materialSlots;
    }

    if (type.material.IsValid())
    {
        return { type.material };
    }

    return {};
}

[[nodiscard]] AssetHandle ResolveProceduralGrassLodMesh(const FoliageType& type, const ProceduralGrassLODLevel& lod)
{
    if (lod.mesh.IsValid())
    {
        return lod.mesh;
    }

    return type.mesh;
}

[[nodiscard]] std::vector<AssetHandle> BuildProceduralGrassLodMaterialSlots(const FoliageType& type,
                                                                             const ProceduralGrassLODLevel& lod)
{
    if (!lod.materialSlots.empty())
    {
        return lod.materialSlots;
    }

    if (lod.material.IsValid())
    {
        return { lod.material };
    }

    return BuildFoliageMaterialSlots(type);
}

[[nodiscard]] u32 HashU32Local(u32 value)
{
    value ^= value >> 16u;
    value *= 0x7feb352du;
    value ^= value >> 15u;
    value *= 0x846ca68bu;
    value ^= value >> 16u;
    return value;
}

[[nodiscard]] bool ShouldKeepProceduralGrassInstanceForLod(const ProceduralGrassTile& tile,
                                                           u32 instanceIndex,
                                                           f32 densityMultiplier)
{
    const f32 density = std::clamp(densityMultiplier, 0.0f, 1.0f);
    if (density >= 0.9999f)
    {
        return true;
    }
    if (density <= 0.0001f)
    {
        return false;
    }

    const u32 seedX = static_cast<u32>(tile.coord.x);
    const u32 seedZ = static_cast<u32>(tile.coord.y);
    const u32 seed = HashU32Local(seedX ^ (seedZ * 1664525u) ^ (instanceIndex * 1013904223u));
    const f32 roll = static_cast<f32>(seed) / 4294967295.0f;
    return roll <= density;
}

void PopulateGrassParameters(const FoliageType& type, FoliageCellBatch& batch)
{
    batch.grassFloatCount = 0u;
    batch.grassFloatValues.fill(0.0f);
    for (const FoliageType::GrassFloatParameter& parameter : type.grassFloatParameters)
    {
        if (batch.grassFloatCount >= FoliageCellBatch::MaxGrassFloatParameters)
        {
            break;
        }

        batch.grassFloatValues[batch.grassFloatCount++] = parameter.value;
    }

    batch.grassVectorCount = 0u;
    batch.grassVectorValues.fill(glm::vec4(0.0f));
    for (const FoliageType::GrassVectorParameter& parameter : type.grassVectorParameters)
    {
        if (batch.grassVectorCount >= FoliageCellBatch::MaxGrassVectorParameters)
        {
            break;
        }

        batch.grassVectorValues[batch.grassVectorCount++] = parameter.value;
    }

    batch.grassTextureCount = 0u;
    batch.grassTextureValues.fill(AssetHandle::Invalid());
    for (const FoliageType::GrassTextureParameter& parameter : type.grassTextureParameters)
    {
        if (batch.grassTextureCount >= FoliageCellBatch::MaxGrassTextureParameters)
        {
            break;
        }

        batch.grassTextureValues[batch.grassTextureCount++] = parameter.texture;
    }
}

[[nodiscard]] f32 GetCellSizeForType(const TerrainFoliageComponent& foliage, const FoliageType& type)
{
    const f32 size = (type.renderType == FoliageRenderType::Grass)
        ? foliage.grassCellSize
        : foliage.treeCellSize;
    return std::max(size, 1.0f);
}

[[nodiscard]] i32 EncodeCellCoordByType(i32 coord, bool isGrass)
{
    return isGrass ? coord : (coord + kTreeCellCoordOffset);
}

[[nodiscard]] i32 DecodeCellCoordByType(i32 encodedCoord, bool isGrass)
{
    return isGrass ? encodedCoord : (encodedCoord - kTreeCellCoordOffset);
}

[[nodiscard]] FoliageCellKey ComputeFoliageCellKey(const glm::vec3& localPosition, f32 cellSize, bool isGrass)
{
    const f32 safeCellSize = std::max(cellSize, 1.0f);
    FoliageCellKey key{};
    key.x = EncodeCellCoordByType(static_cast<i32>(std::floor(localPosition.x / safeCellSize)), isGrass);
    key.y = 0;
    key.z = EncodeCellCoordByType(static_cast<i32>(std::floor(localPosition.z / safeCellSize)), isGrass);
    return key;
}

[[nodiscard]] AABB BuildCellBounds(const FoliageCellKey& key, f32 cellSize, f32 terrainMaxHeight, bool isGrass)
{
    const i32 decodedX = DecodeCellCoordByType(key.x, isGrass);
    const i32 decodedZ = DecodeCellCoordByType(key.z, isGrass);
    const f32 minX = static_cast<f32>(decodedX) * cellSize;
    const f32 minZ = static_cast<f32>(decodedZ) * cellSize;
    const f32 maxX = minX + cellSize;
    const f32 maxZ = minZ + cellSize;
    const f32 halfHeight = std::max(terrainMaxHeight, 1.0f);
    return AABB(
        Vec3(minX, -halfHeight, minZ),
        Vec3(maxX, halfHeight, maxZ));
}

[[nodiscard]] FoliageTypeRuntime BuildFoliageTypeRuntime(const FoliageType& type, u32 typeIndex)
{
    FoliageTypeRuntime runtime{};
    runtime.typeId = typeIndex;
    runtime.mesh = type.mesh;
    runtime.material = !type.materialSlots.empty() ? type.materialSlots[0] : type.material;
    runtime.shader = type.grassShader;
    runtime.renderType = type.renderType;
    runtime.enabled = type.enabled;
    runtime.castShadows = type.castShadows;
    runtime.enableCollision = type.enableCollisions;
    runtime.selectable = type.selectable;
    runtime.cullStartDistance = type.cullStartDistance;
    runtime.cullEndDistance = type.cullEndDistance;
    return runtime;
}

void RebuildFoliageTypeRuntimeData(TerrainFoliageComponent& foliage)
{
    foliage.runtimeTypes.clear();
    foliage.runtimeTypes.reserve(foliage.foliageTypes.size());
    for (u32 typeIndex = 0u; typeIndex < static_cast<u32>(foliage.foliageTypes.size()); ++typeIndex)
    {
        foliage.runtimeTypes.push_back(BuildFoliageTypeRuntime(foliage.foliageTypes[typeIndex], typeIndex));
    }
}

[[nodiscard]] AABB BuildInstanceBounds(const FoliageInstance& instance)
{
    const glm::vec3 safeScale = glm::max(instance.scale, glm::vec3(0.05f));
    const glm::vec3 extents = glm::max(safeScale, glm::vec3(0.25f));
    return AABB::FromCenterExtents(
        Vec3(instance.position.x, instance.position.y, instance.position.z),
        Vec3(extents.x, extents.y, extents.z));
}

[[nodiscard]] Mat4x4 BuildInstanceTransform(const FoliageInstance& instance)
{
    return Mat4x4::TRS(
        Vec3(instance.position.x, instance.position.y, instance.position.z),
        Quat(instance.rotation),
        Vec3(instance.scale.x, instance.scale.y, instance.scale.z));
}

u32 BuildFoliageHismNode(TerrainFoliageComponent& foliage,
                         FoliageHISMTree& tree,
                         std::vector<FoliageBuildInstanceRef>& refs,
                         u32 beginIndex,
                         u32 endIndex)
{
    const u32 nodeIndex = static_cast<u32>(tree.nodes.size());
    tree.nodes.push_back(FoliageClusterNode{});

    AABB bounds{};
    for (u32 refIndex = beginIndex; refIndex < endIndex; ++refIndex)
    {
        bounds.Expand(refs[refIndex].bounds);
    }

    const u32 instanceCount = endIndex - beginIndex;
    if (instanceCount <= std::max(foliage.maxHismLeafInstances, 1u))
    {
        FoliageClusterNode& node = tree.nodes[nodeIndex];
        node.bounds = bounds;
        node.leaf = true;
        node.instanceIds.reserve(instanceCount);
        node.instanceTransforms.reserve(instanceCount);
        for (u32 refIndex = beginIndex; refIndex < endIndex; ++refIndex)
        {
            node.instanceIds.push_back(refs[refIndex].instanceId);
            node.instanceTransforms.push_back(refs[refIndex].transform);
        }
        node.instanceCount = instanceCount;
        node.dirty = true;
        node.visible = false;
        node.uploadRevision = std::max<u64>(foliage.nextHismUploadRevision, 1ull);
        foliage.nextHismUploadRevision = node.uploadRevision + 1u;
        return nodeIndex;
    }

    const Vec3 size = bounds.Size();
    u32 splitAxis = 0u;
    if (size.y > size.x && size.y >= size.z)
    {
        splitAxis = 1u;
    }
    else if (size.z > size.x && size.z >= size.y)
    {
        splitAxis = 2u;
    }

    const u32 midIndex = beginIndex + (instanceCount / 2u);
    std::nth_element(
        refs.begin() + beginIndex,
        refs.begin() + midIndex,
        refs.begin() + endIndex,
        [splitAxis](const FoliageBuildInstanceRef& lhs, const FoliageBuildInstanceRef& rhs)
        {
            switch (splitAxis)
            {
                case 1u: return lhs.position.y < rhs.position.y;
                case 2u: return lhs.position.z < rhs.position.z;
                default: return lhs.position.x < rhs.position.x;
            }
        });

    const u32 leftChild = BuildFoliageHismNode(foliage, tree, refs, beginIndex, midIndex);
    const u32 rightChild = BuildFoliageHismNode(foliage, tree, refs, midIndex, endIndex);
    FoliageClusterNode& node = tree.nodes[nodeIndex];
    node.bounds = bounds;
    node.leaf = false;
    node.children.push_back(leftChild);
    node.children.push_back(rightChild);
    node.bounds = tree.nodes[leftChild].bounds;
    node.bounds.Expand(tree.nodes[rightChild].bounds);
    node.instanceCount = tree.nodes[leftChild].instanceCount + tree.nodes[rightChild].instanceCount;
    node.dirty = false;
    node.visible = false;

    return nodeIndex;
}

void RebuildFoliageHismTreeForType(TerrainFoliageComponent& foliage, u32 typeIndex)
{
    if (typeIndex >= foliage.runtimeTypes.size())
    {
        foliage.hismTrees.erase(typeIndex);
        return;
    }

    const FoliageTypeRuntime& runtimeType = foliage.runtimeTypes[typeIndex];
    FoliageHISMTree& tree = foliage.hismTrees[typeIndex];
    tree = {};
    tree.foliageTypeId = runtimeType.typeId;
    tree.dirty = false;

    if (!runtimeType.enabled || !runtimeType.mesh.IsValid())
    {
        return;
    }

    std::vector<FoliageBuildInstanceRef> refs{};
    refs.reserve(foliage.instances.size());
    for (const FoliageInstance& instance : foliage.instances)
    {
        if (instance.foliageTypeIndex != typeIndex)
        {
            continue;
        }

        refs.push_back(FoliageBuildInstanceRef{
            .instanceId = static_cast<u64>(instance.id),
            .position = instance.position,
            .transform = BuildInstanceTransform(instance),
            .bounds = BuildInstanceBounds(instance),
        });
    }

    if (refs.empty())
    {
        return;
    }

    tree.rootNode = BuildFoliageHismNode(
        foliage,
        tree,
        refs,
        0u,
        static_cast<u32>(refs.size()));
}

u32 RebuildDirtyFoliageHismTrees(TerrainFoliageComponent& foliage)
{
    ZoneScopedN("HISMTreeBuild");

    u32 rebuiltTreeCount = 0u;
    if (foliage.dirtyAllBatches)
    {
        foliage.hismTrees.clear();
        for (u32 typeIndex = 0u; typeIndex < static_cast<u32>(foliage.runtimeTypes.size()); ++typeIndex)
        {
            RebuildFoliageHismTreeForType(foliage, typeIndex);
            ++rebuiltTreeCount;
        }
        return rebuiltTreeCount;
    }

    for (u32 typeIndex : foliage.dirtyTypeIndices)
    {
        RebuildFoliageHismTreeForType(foliage, typeIndex);
        ++rebuiltTreeCount;
    }

    return rebuiltTreeCount;
}

[[nodiscard]] AABB TransformBoundsToWorld(const AABB& localBounds, const Mat4x4& worldMatrix)
{
    if (!localBounds.IsValid())
    {
        return {};
    }

    const Vec3 corners[8] = {
        Vec3(localBounds.min.x, localBounds.min.y, localBounds.min.z),
        Vec3(localBounds.max.x, localBounds.min.y, localBounds.min.z),
        Vec3(localBounds.min.x, localBounds.max.y, localBounds.min.z),
        Vec3(localBounds.max.x, localBounds.max.y, localBounds.min.z),
        Vec3(localBounds.min.x, localBounds.min.y, localBounds.max.z),
        Vec3(localBounds.max.x, localBounds.min.y, localBounds.max.z),
        Vec3(localBounds.min.x, localBounds.max.y, localBounds.max.z),
        Vec3(localBounds.max.x, localBounds.max.y, localBounds.max.z),
    };

    AABB worldBounds{};
    for (const Vec3& corner : corners)
    {
        worldBounds.Expand(worldMatrix.TransformPoint(corner));
    }

    return worldBounds;
}

[[nodiscard]] bool IsHismNodeVisible(const FoliageClusterNode& node,
                                     const FoliageTypeRuntime& typeRuntime,
                                     const Frustum& frustum,
                                     const Mat4x4& worldMatrix,
                                     bool hasFrustum,
                                     bool enableFrustumCulling,
                                     const glm::vec3& cameraPosition,
                                     bool hasCameraPosition)
{
    if (!node.bounds.IsValid())
    {
        return false;
    }

    if (hasCameraPosition && typeRuntime.cullEndDistance > 0.0f)
    {
        const AABB worldBounds = TransformBoundsToWorld(node.bounds, worldMatrix);
        const Vec3 closestPoint = worldBounds.ClosestPoint(Vec3(cameraPosition.x, cameraPosition.y, cameraPosition.z));
        const Vec3 cameraPoint(cameraPosition.x, cameraPosition.y, cameraPosition.z);
        if (closestPoint.DistanceSquared(cameraPoint) > (typeRuntime.cullEndDistance * typeRuntime.cullEndDistance))
        {
            return false;
        }
    }

    if (hasFrustum && enableFrustumCulling)
    {
        const AABB worldBounds = TransformBoundsToWorld(node.bounds, worldMatrix);
        return frustum.TestAABB(worldBounds) != FrustumResult::Outside;
    }

    return true;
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

void RemoveDirtyCellKey(TerrainFoliageComponent& foliage, const FoliageCellKey& cellKey)
{
    foliage.dirtyCellSet.erase(cellKey);
    foliage.dirtyCellKeys.erase(
        std::remove(foliage.dirtyCellKeys.begin(), foliage.dirtyCellKeys.end(), cellKey),
        foliage.dirtyCellKeys.end());
}

void EnsureStableInstanceIds(TerrainFoliageComponent& foliage)
{
    foliage.instanceIdToIndex.clear();
    foliage.instanceIdToIndex.reserve(foliage.instances.size());
    foliage.instanceStorage.clear();
    foliage.instanceStorage.reserve(foliage.instances.size());

    std::unordered_set<u64> seenIds{};
    seenIds.reserve(foliage.instances.size());

    u64 nextId = std::max<u64>(foliage.nextInstanceId, 1ull);
    for (u32 instanceIndex = 0u; instanceIndex < static_cast<u32>(foliage.instances.size()); ++instanceIndex)
    {
        FoliageInstance& instance = foliage.instances[instanceIndex];
        instance.typeId = FoliageTypeId(instance.foliageTypeIndex);
        bool idWasInvalid = (instance.id == 0u);
        if (!idWasInvalid)
        {
            const auto insertResult = seenIds.insert(instance.id);
            idWasInvalid = !insertResult.second;
        }

        if (idWasInvalid)
        {
            while (nextId == 0u || seenIds.find(nextId) != seenIds.end())
            {
                ++nextId;
            }

            instance.id = nextId;
            seenIds.insert(instance.id);
            ++nextId;
        }
        else
        {
            nextId = std::max(nextId, instance.id + 1u);
            if (nextId == 0u)
            {
                nextId = 1u;
            }
        }

        foliage.instanceIdToIndex[instance.id] = instanceIndex;
        foliage.instanceStorage.emplace(static_cast<u64>(instance.id), instance);
    }

    if (nextId == 0u)
    {
        nextId = 1u;
    }
    foliage.nextInstanceId = nextId;
}

void RebuildFoliageCells(TerrainComponent& terrain)
{
    TerrainFoliageComponent& foliage = terrain.foliage;
    foliage.cells.clear();
    foliage.dirtyCellKeys.clear();
    foliage.dirtyCellSet.clear();

    for (const FoliageInstance& instance : foliage.instances)
    {
        const usize typeIndex = static_cast<usize>(instance.foliageTypeIndex);
        if (typeIndex >= foliage.foliageTypes.size())
        {
            continue;
        }

        const FoliageType& type = foliage.foliageTypes[typeIndex];
        const f32 cellSize = GetCellSizeForType(foliage, type);
        const bool isGrass = (type.renderType == FoliageRenderType::Grass);
        const FoliageCellKey cellKey = ComputeFoliageCellKey(instance.position, cellSize, isGrass);
        FoliageCell& cell = foliage.cells[cellKey];
        if (!cell.bounds.IsValid())
        {
            cell.bounds = BuildCellBounds(cellKey, cellSize, terrain.maxHeight, isGrass);
        }

        cell.instanceIds.push_back(instance.id);
        cell.dirty = true;
        cell.visible = false;
    }

    for (auto& [cellKey, cell] : foliage.cells)
    {
        (void)cell;
        MarkFoliageCellDirty(foliage, cellKey);
    }

    foliage.cellsDirty = false;
}

void MarkDirtyCellsForDirtyTypes(TerrainFoliageComponent& foliage)
{
    if (foliage.dirtyTypeIndices.empty())
    {
        return;
    }

    std::unordered_set<u32> dirtyTypeLookup{};
    dirtyTypeLookup.reserve(foliage.dirtyTypeIndices.size());
    for (const u32 typeIndex : foliage.dirtyTypeIndices)
    {
        dirtyTypeLookup.insert(typeIndex);
    }

    for (auto& [cellKey, cell] : foliage.cells)
    {
        bool hasDirtyType = false;
        for (const u64 instanceId : cell.instanceIds)
        {
            const auto instanceIndexIt = foliage.instanceIdToIndex.find(instanceId);
            if (instanceIndexIt == foliage.instanceIdToIndex.end())
            {
                continue;
            }

            const u32 instanceIndex = instanceIndexIt->second;
            if (instanceIndex >= foliage.instances.size())
            {
                continue;
            }

            const FoliageInstance& instance = foliage.instances[instanceIndex];
            if (dirtyTypeLookup.find(instance.foliageTypeIndex) != dirtyTypeLookup.end())
            {
                hasDirtyType = true;
                break;
            }
        }

        if (hasDirtyType)
        {
            MarkFoliageCellDirty(foliage, cellKey);
        }
    }
}

} // namespace

void ApplyFoliageTypeDefaults(FoliageType& type)
{
    NormalizeFoliageTypeSettings(type);

    if (IsProceduralGrassRenderType(type.renderType))
    {
        type.castShadows = false;
        type.enableCollisions = false;
        type.enableCollision = false;
        type.selectable = false;
        type.receiveShadows = true;
        if (type.proceduralBaseDensity <= 0.0f)
        {
            type.proceduralBaseDensity = kGrassDefaultDensity;
        }
        return;
    }

    if (type.renderType == FoliageRenderType::Grass)
    {
        type.castShadows = false;
        type.enableCollisions = false;
        type.enableCollision = false;
        type.selectable = false;
        type.receiveShadows = true;
        if (type.density <= 0.0f || std::abs(type.density - 1.0f) <= 1e-4f)
        {
            type.density = kGrassDefaultDensity;
        }
    }
}

int SelectProceduralGrassChunkLOD(const FoliageType& grassType, float chunkDistance)
{
    if (!IsProceduralGrassRenderType(grassType.renderType))
    {
        return -1;
    }

    int selectedIndex = -1;
    float selectedStartDistance = -std::numeric_limits<float>::infinity();
    int nearestIndex = -1;
    float nearestStartDistance = std::numeric_limits<float>::infinity();
    for (usize lodIndex = 0u; lodIndex < grassType.lodLevels.size(); ++lodIndex)
    {
        const ProceduralGrassLODLevel& lod = grassType.lodLevels[lodIndex];
        if (!lod.enabled)
        {
            continue;
        }

        if (lod.startDistance < nearestStartDistance)
        {
            nearestStartDistance = lod.startDistance;
            nearestIndex = static_cast<int>(lodIndex);
        }

        if (lod.startDistance > chunkDistance)
        {
            continue;
        }
        if (lod.startDistance >= selectedStartDistance)
        {
            selectedStartDistance = lod.startDistance;
            selectedIndex = static_cast<int>(lodIndex);
        }
    }

    if (selectedIndex >= 0)
    {
        return selectedIndex;
    }

    return nearestIndex;
}

void RebuildFoliageBatches(TerrainComponent& terrain)
{
    ZoneScopedN("FoliageSystem::Update");
    TerrainFoliageComponent& foliage = terrain.foliage;
    if (!foliage.dirty)
    {
        return;
    }

    const auto updateStart = std::chrono::high_resolution_clock::now();

    for (FoliageType& type : foliage.foliageTypes)
    {
        // Rebuild paths must not overwrite authored foliage settings.
        NormalizeFoliageTypeSettings(type);
    }

    EnsureStableInstanceIds(foliage);
    RebuildFoliageTypeRuntimeData(foliage);

    if (foliage.deferHismRebuilds)
    {
        return;
    }

    foliage.grassVisibilityCache.dirty = true;
    foliage.grassSubmissionCache.dirty = true;

    if (foliage.cellsDirty || foliage.dirtyAllBatches)
    {
        RebuildFoliageCells(terrain);
    }

    MarkDirtyCellsForDirtyTypes(foliage);
    const u32 rebuiltHismTreeCount = RebuildDirtyFoliageHismTrees(foliage);
    if (rebuiltHismTreeCount > 0u)
    {
        ++foliage.foliageRevision;
    }

    foliage.stats.totalInstances = static_cast<u32>(foliage.instances.size());
    foliage.stats.visibleGrassInstances = 0u;
    foliage.stats.totalCells = static_cast<u32>(foliage.cells.size());
    foliage.stats.grassCellsTotal = 0u;
    foliage.stats.visibleCells = 0u;
    foliage.stats.visibleGrassCells = 0u;
    foliage.stats.grassCellsChecked = 0u;
    foliage.stats.dirtyCells = static_cast<u32>(foliage.dirtyCellSet.size());
    foliage.stats.totalBatches = 0u;
    foliage.stats.rebuiltCellBatches = 0u;
    foliage.stats.rebuiltGrassBatches = 0u;
    foliage.stats.dirtyBatchCount = static_cast<u32>(foliage.dirtyCellSet.size());
    foliage.stats.submittedInstances = 0u;
    foliage.stats.skippedByCellCulling = 0u;
    foliage.stats.visibleInstances = 0u;
    foliage.stats.culledInstances = 0u;
    foliage.stats.grassInstanceCount = 0u;
    foliage.stats.treeInstanceCount = 0u;
    for (const FoliageInstance& instance : foliage.instances)
    {
        const usize typeIndex = static_cast<usize>(instance.foliageTypeIndex);
        if (typeIndex >= foliage.foliageTypes.size())
        {
            continue;
        }

        if (foliage.foliageTypes[typeIndex].renderType == FoliageRenderType::Grass)
        {
            ++foliage.stats.grassInstanceCount;
        }
        else
        {
            ++foliage.stats.treeInstanceCount;
        }
    }
    for (const auto& [cellKey, cell] : foliage.cells)
    {
        (void)cellKey;
        foliage.stats.totalBatches += static_cast<u32>(cell.batches.size());
        for (const auto& [batchKey, batch] : cell.batches)
        {
            (void)batch;
            if (batchKey.renderType == FoliageRenderType::Grass)
            {
                foliage.stats.grassCellsTotal += 1u;
                break;
            }
        }
    }

    foliage.stats.instanceBufferUploads = 0u;
    foliage.stats.grassInstanceBufferUploads = 0u;
    foliage.stats.uploadBytes = 0u;
    foliage.stats.grassUploadBytes = 0u;
    foliage.stats.vectorReallocations = 0u;
    foliage.stats.descriptorUpdates = 0u;
    foliage.stats.materialBinds = 0u;
    foliage.stats.shaderBinds = 0u;
    foliage.stats.grassSortingCount = 0u;
    foliage.stats.grassCollisionRegistrations = 0u;
    foliage.stats.grassRaycastRegistrations = 0u;
    foliage.stats.grassDebugRowsDrawn = 0u;
    foliage.stats.foliageDrawCalls = 0u;
    foliage.stats.foliageBatches = foliage.stats.totalBatches;
    foliage.stats.grassDrawCalls = 0u;
    foliage.stats.grassIndirectDrawCalls = 0u;
    foliage.stats.grassBatchesSubmitted = 0u;
    foliage.stats.grassPipelineBinds = 0u;
    foliage.stats.grassDescriptorBinds = 0u;
    foliage.stats.grassVertexBufferBinds = 0u;
    foliage.stats.grassIndexBufferBinds = 0u;
    foliage.stats.grassInstanceBufferBinds = 0u;
    foliage.stats.grassSubmissionInstances = 0u;
    foliage.stats.grassSubmissionCpuMs = 0.0f;
    foliage.stats.shadowCastingInstances = 0u;
    foliage.stats.foliageShadowDrawCalls = 0u;
    foliage.stats.grassShadowDrawCalls = 0u;
    foliage.stats.foliageTypeCount = static_cast<u32>(foliage.runtimeTypes.size());
    foliage.stats.hismTreeCount = static_cast<u32>(foliage.hismTrees.size());
    foliage.stats.totalClusterNodes = 0u;
    foliage.stats.visibleLeafNodes = 0u;
    foliage.stats.uploadedClusterBuffers = 0u;
    foliage.stats.hismDrawCalls = 0u;
    foliage.stats.hismSubmittedInstances = 0u;
    foliage.stats.foliageVisibleClusters = 0u;
    foliage.stats.foliageDirtyClusters = 0u;
    foliage.stats.rebuiltClustersThisFrame = rebuiltHismTreeCount;
    foliage.stats.uploadedInstanceBuffersThisFrame = 0u;
    foliage.stats.submittedBatches = 0u;
    foliage.stats.grassSubmittedInstances = 0u;
    foliage.stats.treeSubmittedInstances = 0u;
    foliage.stats.foliageCpuTimeMs = 0.0f;
    foliage.stats.cellCullCpuMs = 0.0f;
    foliage.stats.batchRebuildCpuMs = 0.0f;
    foliage.stats.instanceUploadCpuMs = 0.0f;
    foliage.stats.submissionCpuMs = 0.0f;
    foliage.stats.hismCullCpuMs = 0.0f;
    foliage.stats.hismSubmitCpuMs = 0.0f;

    for (const auto& [typeId, tree] : foliage.hismTrees)
    {
        (void)typeId;
        foliage.stats.totalClusterNodes += static_cast<u32>(tree.nodes.size());
        for (const FoliageClusterNode& node : tree.nodes)
        {
            if (node.leaf && node.dirty)
            {
                ++foliage.stats.foliageDirtyClusters;
            }
        }
    }

    foliage.dirtyTypeIndices.clear();
    foliage.dirtyTypeSet.clear();
    foliage.dirtyAllBatches = false;
    foliage.dirty = false;

    const auto updateEnd = std::chrono::high_resolution_clock::now();
    foliage.stats.foliageUpdateCpuMs = static_cast<f32>(
        std::chrono::duration<double, std::milli>(updateEnd - updateStart).count());
    foliage.stats.foliageCpuTimeMs = foliage.stats.foliageUpdateCpuMs;
}

u32 RebuildFoliageCellBatches(TerrainComponent& terrain, const FoliageCellKey& cellKey)
{
    ZoneScopedN("Grass batch rebuild");
    TerrainFoliageComponent& foliage = terrain.foliage;
    auto cellIt = foliage.cells.find(cellKey);
    if (cellIt == foliage.cells.end())
    {
        RemoveDirtyCellKey(foliage, cellKey);
        return 0u;
    }

    FoliageCell& cell = cellIt->second;
    if (!cell.dirty)
    {
        RemoveDirtyCellKey(foliage, cellKey);
        return 0u;
    }

    const auto rebuildStart = std::chrono::high_resolution_clock::now();

    cell.batches.clear();
    for (const u64 instanceId : cell.instanceIds)
    {
        const auto instanceIndexIt = foliage.instanceIdToIndex.find(instanceId);
        if (instanceIndexIt == foliage.instanceIdToIndex.end())
        {
            continue;
        }

        const u32 instanceIndex = instanceIndexIt->second;
        if (instanceIndex >= foliage.instances.size())
        {
            continue;
        }

        const FoliageInstance& instance = foliage.instances[instanceIndex];
        if (instance.foliageTypeIndex >= foliage.foliageTypes.size())
        {
            continue;
        }

        const FoliageType& type = foliage.foliageTypes[instance.foliageTypeIndex];
        if (!type.enabled || !type.mesh.IsValid())
        {
            continue;
        }

        FoliageCellBatchKey batchKey{};
        batchKey.foliageTypeIndex = instance.foliageTypeIndex;
        batchKey.mesh = type.mesh;
        batchKey.materialSlots = BuildFoliageMaterialSlots(type);
        batchKey.material = !batchKey.materialSlots.empty()
            ? batchKey.materialSlots[0]
            : type.material;
        batchKey.shader = type.grassShader;
        batchKey.renderType = type.renderType;
        batchKey.castShadows = type.castShadows;
        batchKey.receiveShadows = type.receiveShadows;

        auto [batchIt, inserted] = cell.batches.emplace(batchKey, FoliageCellBatch{});
        FoliageCellBatch& batch = batchIt->second;
        if (inserted)
        {
            batch.key = batchKey;
            batch.dirty = true;
            PopulateGrassParameters(type, batch);
            batch.instanceIndices.clear();
        }
        batch.instanceIds.push_back(instanceId);
        batch.instanceIndices.push_back(instanceIndex);
        batch.dirty = true;
    }

    const u32 rebuiltCount = static_cast<u32>(cell.batches.size());
    u32 rebuiltGrassCount = 0u;
    for (const auto& [batchKey, batch] : cell.batches)
    {
        (void)batch;
        if (batchKey.renderType == FoliageRenderType::Grass)
        {
            ++rebuiltGrassCount;
        }
    }
    cell.dirty = false;
    RemoveDirtyCellKey(foliage, cellKey);

    const auto rebuildEnd = std::chrono::high_resolution_clock::now();
    foliage.stats.batchRebuildCpuMs += static_cast<f32>(
        std::chrono::duration<double, std::milli>(rebuildEnd - rebuildStart).count());
    foliage.stats.rebuiltCellBatches += rebuiltCount;
    foliage.stats.rebuiltGrassBatches += rebuiltGrassCount;
    foliage.stats.rebuiltClustersThisFrame += 1u;

    return rebuiltCount;
}

void CullFoliageTree(const FoliageHISMTree& tree,
                     const FoliageTypeRuntime& typeRuntime,
                     const Frustum& frustum,
                     const Mat4x4& worldMatrix,
                     bool hasFrustum,
                     bool enableFrustumCulling,
                     const glm::vec3& cameraPosition,
                     bool hasCameraPosition,
                     std::vector<u32>& visibleLeafNodes)
{
    ZoneScopedN("HISMCull");
    visibleLeafNodes.clear();

    if (tree.nodes.empty() || tree.rootNode >= tree.nodes.size())
    {
        return;
    }

    std::vector<u32> traversalStack{};
    traversalStack.push_back(tree.rootNode);

    while (!traversalStack.empty())
    {
        const u32 nodeIndex = traversalStack.back();
        traversalStack.pop_back();
        if (nodeIndex >= tree.nodes.size())
        {
            continue;
        }

        const FoliageClusterNode& node = tree.nodes[nodeIndex];
        if (!IsHismNodeVisible(
                node,
                typeRuntime,
                frustum,
                worldMatrix,
                hasFrustum,
                enableFrustumCulling,
                cameraPosition,
                hasCameraPosition))
        {
            continue;
        }

        if (node.leaf)
        {
            visibleLeafNodes.push_back(nodeIndex);
            continue;
        }

        for (u32 childOffset = 0u; childOffset < node.children.size(); ++childOffset)
        {
            traversalStack.push_back(node.children[node.children.size() - 1u - childOffset]);
        }
    }
}

namespace
{
[[nodiscard]] FoliageCellKey ComputeFoliageCellKeyForInstance(const TerrainFoliageComponent& foliage,
                                                              const FoliageInstance& instance)
{
    const usize typeIndex = static_cast<usize>(instance.foliageTypeIndex);
    if (typeIndex >= foliage.foliageTypes.size())
    {
        return {};
    }

    const FoliageType& type = foliage.foliageTypes[typeIndex];
    const f32 cellSize = GetCellSizeForType(foliage, type);
    const bool isGrass = (type.renderType == FoliageRenderType::Grass);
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
        foliage.instanceStorage.erase(instanceId);
        return;
    }

    const FoliageInstance removedInstance = foliage.instances[removeIndex];
    const FoliageCellKey removedCellKey = ComputeFoliageCellKeyForInstance(foliage, removedInstance);
    auto removedCellIt = foliage.cells.find(removedCellKey);
    if (removedCellIt != foliage.cells.end())
    {
        std::vector<u64>& cellInstanceIds = removedCellIt->second.instanceIds;
        cellInstanceIds.erase(
            std::remove(cellInstanceIds.begin(), cellInstanceIds.end(), static_cast<u64>(removedInstance.id)),
            cellInstanceIds.end());
        removedCellIt->second.dirty = true;
        MarkFoliageCellDirty(foliage, removedCellKey);
        if (cellInstanceIds.empty())
        {
            foliage.cells.erase(removedCellIt);
            RemoveDirtyCellKey(foliage, removedCellKey);
        }
    }

    const u32 lastIndex = static_cast<u32>(foliage.instances.size() - 1u);
    if (removeIndex != lastIndex)
    {
        foliage.instances[removeIndex] = foliage.instances[lastIndex];
        foliage.instanceIdToIndex[foliage.instances[removeIndex].id] = removeIndex;
        foliage.instanceStorage[foliage.instances[removeIndex].id] = foliage.instances[removeIndex];
        const FoliageCellKey movedCellKey = ComputeFoliageCellKeyForInstance(foliage, foliage.instances[removeIndex]);
        MarkFoliageCellDirty(foliage, movedCellKey);
    }

    foliage.instances.pop_back();
    foliage.instanceIdToIndex.erase(removeIndexIt);
    foliage.instanceStorage.erase(instanceId);
}
} // namespace

FoliageInstanceId AddFoliageInstance(TerrainComponent& terrain, const FoliageInstance& instance)
{
    TerrainFoliageComponent& foliage = terrain.foliage;
    FoliageInstance stored = instance;

    u64 assignedId = static_cast<u64>(stored.id);
    if (assignedId == 0u || foliage.instanceIdToIndex.find(assignedId) != foliage.instanceIdToIndex.end())
    {
        assignedId = std::max<u64>(foliage.nextInstanceId, 1ull);
        while (assignedId == 0u || foliage.instanceIdToIndex.find(assignedId) != foliage.instanceIdToIndex.end())
        {
            ++assignedId;
        }
    }

    stored.id = FoliageInstanceId(assignedId);
    stored.typeId = FoliageTypeId(stored.foliageTypeIndex);
    foliage.nextInstanceId = std::max(foliage.nextInstanceId, assignedId + 1u);

    foliage.instances.push_back(stored);
    const u32 instanceIndex = static_cast<u32>(foliage.instances.size() - 1u);
    foliage.instanceIdToIndex[assignedId] = instanceIndex;
    foliage.instanceStorage[assignedId] = stored;

    const usize typeIndex = static_cast<usize>(stored.foliageTypeIndex);
    if (typeIndex < foliage.foliageTypes.size())
    {
        const FoliageType& type = foliage.foliageTypes[typeIndex];
        const f32 cellSize = GetCellSizeForType(foliage, type);
        const bool isGrass = (type.renderType == FoliageRenderType::Grass);
        const FoliageCellKey cellKey = ComputeFoliageCellKey(stored.position, cellSize, isGrass);
        FoliageCell& cell = foliage.cells[cellKey];
        if (!cell.bounds.IsValid())
        {
            cell.bounds = BuildCellBounds(cellKey, cellSize, terrain.maxHeight, isGrass);
        }
        cell.instanceIds.push_back(assignedId);
        cell.dirty = true;
        MarkFoliageCellDirty(foliage, cellKey);
        if (foliage.dirtyTypeSet.insert(stored.foliageTypeIndex).second)
        {
            foliage.dirtyTypeIndices.push_back(stored.foliageTypeIndex);
        }
    }
    else
    {
        foliage.cellsDirty = true;
    }

    foliage.dirty = true;
    foliage.dirtyAllBatches = false;
    return stored.id;
}

u32 RemoveFoliageInstancesInRadius(TerrainComponent& terrain,
                                   const glm::vec3& localCenter,
                                   f32 localRadius,
                                   u32 selectedFoliageType,
                                   std::vector<FoliageInstance>* outRemovedInstances)
{
    ZoneScopedN("Grass erase query");
    TerrainFoliageComponent& foliage = terrain.foliage;
    if (localRadius <= 0.0f || foliage.instances.empty())
    {
        return 0u;
    }

    if (!foliage.deferHismRebuilds
        && (foliage.dirty || foliage.cellsDirty || foliage.instanceIdToIndex.size() != foliage.instances.size()))
    {
        RebuildFoliageBatches(terrain);
    }

    std::vector<u64> candidateIds{};
    candidateIds.reserve(256u);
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
                key.y = 0;
                key.z = EncodeCellCoordByType(cellZ, isGrass);
                const auto cellIt = foliage.cells.find(key);
                if (cellIt == foliage.cells.end())
                {
                    continue;
                }

                candidateIds.insert(
                    candidateIds.end(),
                    cellIt->second.instanceIds.begin(),
                    cellIt->second.instanceIds.end());
            }
        }
    };

    gatherForCellSize(foliage.grassCellSize, true);
    gatherForCellSize(foliage.treeCellSize, false);
    if (candidateIds.empty())
    {
        return 0u;
    }

    std::sort(candidateIds.begin(), candidateIds.end());
    candidateIds.erase(std::unique(candidateIds.begin(), candidateIds.end()), candidateIds.end());

    const f32 radiusSquared = localRadius * localRadius;
    std::vector<u64> removeIds{};
    removeIds.reserve(candidateIds.size());
    for (u64 candidateId : candidateIds)
    {
        const auto instanceIndexIt = foliage.instanceIdToIndex.find(candidateId);
        if (instanceIndexIt == foliage.instanceIdToIndex.end())
        {
            continue;
        }

        const u32 instanceIndex = instanceIndexIt->second;
        if (instanceIndex >= foliage.instances.size())
        {
            continue;
        }

        const FoliageInstance& instance = foliage.instances[instanceIndex];
        if (selectedFoliageType != std::numeric_limits<u32>::max()
            && instance.foliageTypeIndex != selectedFoliageType)
        {
            continue;
        }

        const glm::vec3 delta = instance.position - localCenter;
        if (glm::dot(delta, delta) <= radiusSquared)
        {
            removeIds.push_back(candidateId);
        }
    }

    if (removeIds.empty())
    {
        return 0u;
    }

    u32 removedCount = 0u;
    std::vector<u32> removedTypeIndices{};
    removedTypeIndices.reserve(removeIds.size());
    for (auto it = removeIds.rbegin(); it != removeIds.rend(); ++it)
    {
        const auto removeIndexIt = foliage.instanceIdToIndex.find(*it);
        if (removeIndexIt == foliage.instanceIdToIndex.end())
        {
            continue;
        }

        const u32 removeIndex = removeIndexIt->second;
        if (removeIndex >= foliage.instances.size())
        {
            continue;
        }

        const FoliageInstance removedInstance = foliage.instances[removeIndex];
        removedTypeIndices.push_back(removedInstance.foliageTypeIndex);
        if (outRemovedInstances != nullptr)
        {
            outRemovedInstances->push_back(removedInstance);
        }

        RemoveFoliageInstanceSwapBack(foliage, static_cast<u64>(removedInstance.id));
        ++removedCount;
    }

    for (u32 typeIndex : removedTypeIndices)
    {
        if (foliage.dirtyTypeSet.insert(typeIndex).second)
        {
            foliage.dirtyTypeIndices.push_back(typeIndex);
        }
    }

    foliage.dirty = removedCount > 0u;
    foliage.dirtyAllBatches = false;
    return removedCount;
}

// ---------------------------------------------------------------------------
// Procedural Grass v1
// ---------------------------------------------------------------------------

namespace
{

[[nodiscard]] u32 HashUint32Local(u32 value)
{
    value ^= value >> 16u;
    value *= 0x7FEB352Du;
    value ^= value >> 15u;
    value *= 0x846CA68Bu;
    value ^= value >> 16u;
    return value;
}

[[nodiscard]] u32 BuildProceduralGrassStableSeed(i32 cellX,
                                                 i32 cellZ,
                                                 u32 grassSeed,
                                                 u32 candidateIndex,
                                                 u32 stream)
{
    u32 seed = HashUint32Local(grassSeed);
    seed ^= HashUint32Local(static_cast<u32>(cellX));
    seed ^= HashUint32Local(static_cast<u32>(cellZ) * 1664525u);
    seed ^= HashUint32Local(candidateIndex * 1013904223u);
    seed ^= HashUint32Local(stream * 2246822519u);
    return HashUint32Local(seed);
}

[[nodiscard]] f32 StableProceduralGrassRandom01(i32 cellX,
                                                i32 cellZ,
                                                u32 grassSeed,
                                                u32 candidateIndex,
                                                u32 stream)
{
    return static_cast<f32>(BuildProceduralGrassStableSeed(cellX, cellZ, grassSeed, candidateIndex, stream))
        / static_cast<f32>(0xFFFFFFFFu);
}

[[nodiscard]] f32 Simplex2D(f32 x, f32 z, u32 seed)
{
    const f32 sx = x + static_cast<f32>(seed) * 0.001f;
    const f32 sz = z + static_cast<f32>(seed) * 0.001f;
    return glm::simplex(glm::vec2(sx, sz)) * 0.5f + 0.5f;
}

inline void HashAppendBytesLocal(u64& ioHash, const void* data, usize size)
{
    const auto* bytes = static_cast<const u8*>(data);
    for (usize i = 0; i < size; ++i)
    {
        ioHash ^= static_cast<u64>(bytes[i]);
        ioHash *= 1099511628211ull;
    }
}

[[nodiscard]] u64 BuildProceduralGrassTileUploadRevision(Span<const Mat4x4> transforms)
{
    u64 hash = 1469598103934665603ull;
    const u32 instanceCount = static_cast<u32>(transforms.Size());
    HashAppendBytesLocal(hash, &instanceCount, sizeof(instanceCount));
    if (!transforms.IsEmpty())
    {
        HashAppendBytesLocal(
            hash,
            transforms.Data(),
            sizeof(Mat4x4) * static_cast<usize>(transforms.Size()));
    }
    return hash;
}

[[nodiscard]] u64 HashFloatBuffer(const std::vector<f32>& values)
{
    u64 hash = 0xcbf29ce484222325ull;
    if (!values.empty())
    {
        HashAppendBytesLocal(hash, values.data(), sizeof(f32) * values.size());
    }
    return hash;
}

[[nodiscard]] u64 HashTerrainPaintData(const TerrainComponent& terrain)
{
    u64 hash = 0xcbf29ce484222325ull;
    for (u32 layerIndex = 0u; layerIndex < TerrainComponent::MaxPaintLayers; ++layerIndex)
    {
        const bool used = terrain.paintLayerUsed[layerIndex];
        HashAppendBytesLocal(hash, &used, sizeof(used));
        const TerrainPaintLayer& layer = terrain.paintLayers[layerIndex];
        HashAppendBytesLocal(hash, &layer.weightmapIndex, sizeof(layer.weightmapIndex));
        HashAppendBytesLocal(hash, &layer.channelIndex, sizeof(layer.channelIndex));
    }

    for (const TerrainWeightmap& weightmap : terrain.weightmaps)
    {
        HashAppendBytesLocal(hash, &weightmap.resolution, sizeof(weightmap.resolution));
        if (!weightmap.weights.empty())
        {
            HashAppendBytesLocal(hash,
                                 weightmap.weights.data(),
                                 sizeof(glm::vec4) * weightmap.weights.size());
        }
    }

    for (const TerrainWeightmap& weightmap : terrain.autoWeightmaps)
    {
        HashAppendBytesLocal(hash, &weightmap.resolution, sizeof(weightmap.resolution));
        if (!weightmap.weights.empty())
        {
            HashAppendBytesLocal(hash,
                                 weightmap.weights.data(),
                                 sizeof(glm::vec4) * weightmap.weights.size());
        }
    }

    for (const TerrainWeightmap& weightmap : terrain.manualOverrideWeightmaps)
    {
        HashAppendBytesLocal(hash, &weightmap.resolution, sizeof(weightmap.resolution));
        if (!weightmap.weights.empty())
        {
            HashAppendBytesLocal(hash,
                                 weightmap.weights.data(),
                                 sizeof(glm::vec4) * weightmap.weights.size());
        }
    }

    return hash;
}

[[nodiscard]] u64 BuildTerrainHeightDirtySignalHash(const TerrainComponent& terrain)
{
    u64 hash = 0xcbf29ce484222325ull;
    HashAppendBytesLocal(hash, &terrain.pendingChunkRebuildCount, sizeof(terrain.pendingChunkRebuildCount));
    HashAppendBytesLocal(hash, &terrain.nextChunkRebuildIndex, sizeof(terrain.nextChunkRebuildIndex));
    const u32 chunkCount = static_cast<u32>(terrain.chunks.size());
    HashAppendBytesLocal(hash, &chunkCount, sizeof(chunkCount));

    u32 dirtyChunkCount = 0u;
    for (const TerrainChunk& chunk : terrain.chunks)
    {
        if (!chunk.dirty)
        {
            continue;
        }

        ++dirtyChunkCount;
        HashAppendBytesLocal(hash, &chunk.chunkX, sizeof(chunk.chunkX));
        HashAppendBytesLocal(hash, &chunk.chunkZ, sizeof(chunk.chunkZ));
    }
    HashAppendBytesLocal(hash, &dirtyChunkCount, sizeof(dirtyChunkCount));
    return hash;
}

[[nodiscard]] u64 BuildTerrainPaintDirtySignalHash(const TerrainComponent& terrain)
{
    u64 hash = 0xcbf29ce484222325ull;
    for (u32 layerIndex = 0u; layerIndex < TerrainComponent::MaxPaintLayers; ++layerIndex)
    {
        const bool used = terrain.paintLayerUsed[layerIndex];
        HashAppendBytesLocal(hash, &used, sizeof(used));
        const TerrainPaintLayer& layer = terrain.paintLayers[layerIndex];
        HashAppendBytesLocal(hash, &layer.type, sizeof(layer.type));
        HashAppendBytesLocal(hash, &layer.weightmapIndex, sizeof(layer.weightmapIndex));
        HashAppendBytesLocal(hash, &layer.channelIndex, sizeof(layer.channelIndex));
        HashAppendBytesLocal(hash, &layer.autoRule.enabled, sizeof(layer.autoRule.enabled));
        HashAppendBytesLocal(hash, &layer.autoRule.minWorldHeight, sizeof(layer.autoRule.minWorldHeight));
        HashAppendBytesLocal(hash, &layer.autoRule.maxWorldHeight, sizeof(layer.autoRule.maxWorldHeight));
        HashAppendBytesLocal(hash, &layer.autoRule.heightBlendRange, sizeof(layer.autoRule.heightBlendRange));
        HashAppendBytesLocal(hash, &layer.autoRule.minSlopeDegrees, sizeof(layer.autoRule.minSlopeDegrees));
        HashAppendBytesLocal(hash, &layer.autoRule.maxSlopeDegrees, sizeof(layer.autoRule.maxSlopeDegrees));
        HashAppendBytesLocal(hash, &layer.autoRule.slopeBlendRange, sizeof(layer.autoRule.slopeBlendRange));
        HashAppendBytesLocal(hash, &layer.autoRule.noiseScale, sizeof(layer.autoRule.noiseScale));
        HashAppendBytesLocal(hash, &layer.autoRule.noiseStrength, sizeof(layer.autoRule.noiseStrength));
        HashAppendBytesLocal(hash, &layer.autoRule.weight, sizeof(layer.autoRule.weight));
        HashAppendBytesLocal(hash, &layer.autoPaintMode, sizeof(layer.autoPaintMode));

        const TerrainAutoPlacementLayer& autoLayer = layer.autoPlacement;
        HashAppendBytesLocal(hash, &autoLayer.enabled, sizeof(autoLayer.enabled));
        HashAppendBytesLocal(hash, &autoLayer.noiseScale, sizeof(autoLayer.noiseScale));
        HashAppendBytesLocal(hash, &autoLayer.noiseStrength, sizeof(autoLayer.noiseStrength));
        HashAppendBytesLocal(hash, &autoLayer.globalBlendSoftness, sizeof(autoLayer.globalBlendSoftness));
        HashAppendBytesLocal(hash, &autoLayer.normalizeSlotWeights, sizeof(autoLayer.normalizeSlotWeights));
        HashAppendBytesLocal(hash, &autoLayer.manualInteractionMode, sizeof(autoLayer.manualInteractionMode));
        const u32 slotCount = static_cast<u32>(autoLayer.slots.size());
        HashAppendBytesLocal(hash, &slotCount, sizeof(slotCount));
        for (const TerrainAutoPlacementMaterialSlot& slot : autoLayer.slots)
        {
            HashAppendBytesLocal(hash, &slot.material, sizeof(slot.material));
            HashAppendBytesLocal(hash, &slot.minHeight, sizeof(slot.minHeight));
            HashAppendBytesLocal(hash, &slot.maxHeight, sizeof(slot.maxHeight));
            HashAppendBytesLocal(hash, &slot.heightBlendRange, sizeof(slot.heightBlendRange));
            HashAppendBytesLocal(hash, &slot.minSlopeDegrees, sizeof(slot.minSlopeDegrees));
            HashAppendBytesLocal(hash, &slot.maxSlopeDegrees, sizeof(slot.maxSlopeDegrees));
            HashAppendBytesLocal(hash, &slot.slopeBlendRange, sizeof(slot.slopeBlendRange));
            HashAppendBytesLocal(hash, &slot.weight, sizeof(slot.weight));
        }
    }

    return hash;
}

void BuildLocalFrustumPlanes(const Mat4x4& terrainWorldMatrix,
                             float worldFrustumPlanes[6][4],
                             float localFrustumPlanes[6][4])
{
    // Convert world-space frustum planes into terrain-local space.
    // For x_world = M * x_local, planes transform as p_local = M^T * p_world.
    const Mat4x4 worldTranspose = terrainWorldMatrix.Transposed();
    for (u32 planeIndex = 0u; planeIndex < 6u; ++planeIndex)
    {
        const glm::vec4 worldPlane(
            worldFrustumPlanes[planeIndex][0],
            worldFrustumPlanes[planeIndex][1],
            worldFrustumPlanes[planeIndex][2],
            worldFrustumPlanes[planeIndex][3]);
        glm::vec4 localPlane = worldTranspose * worldPlane;
        const f32 normalLength = std::sqrt(
            localPlane.x * localPlane.x
            + localPlane.y * localPlane.y
            + localPlane.z * localPlane.z);
        if (normalLength > 1e-6f)
        {
            localPlane /= normalLength;
        }

        localFrustumPlanes[planeIndex][0] = localPlane.x;
        localFrustumPlanes[planeIndex][1] = localPlane.y;
        localFrustumPlanes[planeIndex][2] = localPlane.z;
        localFrustumPlanes[planeIndex][3] = localPlane.w;
    }
}

[[nodiscard]] u64 BuildProceduralGrassGenerationSettingsHash(const FoliageType& foliageType)
{
    u64 hash = 0xcbf29ce484222325ull;
    HashAppendBytesLocal(hash, &foliageType.enabled, sizeof(foliageType.enabled));
    HashAppendBytesLocal(hash, &foliageType.density, sizeof(foliageType.density));
    HashAppendBytesLocal(hash, &foliageType.minScale, sizeof(foliageType.minScale));
    HashAppendBytesLocal(hash, &foliageType.maxScale, sizeof(foliageType.maxScale));
    HashAppendBytesLocal(hash, &foliageType.minSlope, sizeof(foliageType.minSlope));
    HashAppendBytesLocal(hash, &foliageType.maxSlope, sizeof(foliageType.maxSlope));
    HashAppendBytesLocal(hash, &foliageType.minHeight, sizeof(foliageType.minHeight));
    HashAppendBytesLocal(hash, &foliageType.maxHeight, sizeof(foliageType.maxHeight));
    HashAppendBytesLocal(hash, &foliageType.alignToSurface, sizeof(foliageType.alignToSurface));
    HashAppendBytesLocal(hash, &foliageType.proceduralSeed, sizeof(foliageType.proceduralSeed));
    HashAppendBytesLocal(hash, &foliageType.proceduralCellSize, sizeof(foliageType.proceduralCellSize));
    HashAppendBytesLocal(hash, &foliageType.proceduralCullDistance, sizeof(foliageType.proceduralCullDistance));
    HashAppendBytesLocal(hash, &foliageType.proceduralFadeDistance, sizeof(foliageType.proceduralFadeDistance));
    HashAppendBytesLocal(hash, &foliageType.proceduralPatchScale, sizeof(foliageType.proceduralPatchScale));
    HashAppendBytesLocal(hash, &foliageType.proceduralPatchThreshold, sizeof(foliageType.proceduralPatchThreshold));
    HashAppendBytesLocal(hash, &foliageType.proceduralCandidatesPerAxis, sizeof(foliageType.proceduralCandidatesPerAxis));
    HashAppendBytesLocal(hash, &foliageType.proceduralJitterStrength, sizeof(foliageType.proceduralJitterStrength));
    HashAppendBytesLocal(hash, &foliageType.cellsPerRenderChunk, sizeof(foliageType.cellsPerRenderChunk));
    HashAppendBytesLocal(hash, &foliageType.enableChunkFrustumCulling, sizeof(foliageType.enableChunkFrustumCulling));
    HashAppendBytesLocal(hash, &foliageType.enableChunkLOD, sizeof(foliageType.enableChunkLOD));
    HashAppendBytesLocal(hash, &foliageType.proceduralGenerationRadiusExtra, sizeof(foliageType.proceduralGenerationRadiusExtra));
    HashAppendBytesLocal(hash, &foliageType.proceduralChunkUnloadHysteresis, sizeof(foliageType.proceduralChunkUnloadHysteresis));
    HashAppendBytesLocal(hash, &foliageType.proceduralChunkBoundsPadding, sizeof(foliageType.proceduralChunkBoundsPadding));
    HashAppendBytesLocal(hash, &foliageType.maxTotalGpuGrassInstances, sizeof(foliageType.maxTotalGpuGrassInstances));
    HashAppendBytesLocal(hash, &foliageType.cellRandomOffsetStrength, sizeof(foliageType.cellRandomOffsetStrength));
    HashAppendBytesLocal(hash, &foliageType.proceduralSurfaceOffset, sizeof(foliageType.proceduralSurfaceOffset));
    HashAppendBytesLocal(hash, &foliageType.cellRotationRangeDegrees, sizeof(foliageType.cellRotationRangeDegrees));
    HashAppendBytesLocal(hash, &foliageType.randomYaw, sizeof(foliageType.randomYaw));
    HashAppendBytesLocal(hash, &foliageType.densityVariationScale, sizeof(foliageType.densityVariationScale));
    HashAppendBytesLocal(hash, &foliageType.densityVariationStrength, sizeof(foliageType.densityVariationStrength));
    HashAppendBytesLocal(hash, &foliageType.proceduralDensityMapResolution, sizeof(foliageType.proceduralDensityMapResolution));
    HashAppendBytesLocal(hash, &foliageType.proceduralLayerBlendMode, sizeof(foliageType.proceduralLayerBlendMode));
    HashAppendBytesLocal(hash, &foliageType.proceduralSpawnMode, sizeof(foliageType.proceduralSpawnMode));
    HashAppendBytesLocal(hash, &foliageType.proceduralBaseDensity, sizeof(foliageType.proceduralBaseDensity));
    const u32 lodCount = static_cast<u32>(foliageType.lodLevels.size());
    HashAppendBytesLocal(hash, &lodCount, sizeof(lodCount));
    for (const ProceduralGrassLODLevel& lod : foliageType.lodLevels)
    {
        HashAppendBytesLocal(hash, &lod.startDistance, sizeof(lod.startDistance));
        HashAppendBytesLocal(hash, &lod.candidatesPerAxis, sizeof(lod.candidatesPerAxis));
        HashAppendBytesLocal(hash, &lod.densityMultiplier, sizeof(lod.densityMultiplier));
        HashAppendBytesLocal(hash, &lod.jitterMultiplier, sizeof(lod.jitterMultiplier));
        HashAppendBytesLocal(hash, &lod.minScale, sizeof(lod.minScale));
        HashAppendBytesLocal(hash, &lod.maxScale, sizeof(lod.maxScale));
        HashAppendBytesLocal(hash, &lod.maxInstancesPerChunk, sizeof(lod.maxInstancesPerChunk));
        HashAppendBytesLocal(hash, &lod.enabled, sizeof(lod.enabled));
        if (!lod.name.empty())
        {
            HashAppendBytesLocal(hash, lod.name.data(), lod.name.size());
        }
    }
    for (const GrassLayerMask& layerMask : foliageType.proceduralAllowedTerrainLayers)
    {
        HashAppendBytesLocal(hash, &layerMask.layerIndex, sizeof(layerMask.layerIndex));
        HashAppendBytesLocal(hash, &layerMask.minWeight, sizeof(layerMask.minWeight));
        HashAppendBytesLocal(hash, &layerMask.influence, sizeof(layerMask.influence));
        HashAppendBytesLocal(hash, &layerMask.mode, sizeof(layerMask.mode));
    }
    return hash;
}

void MarkProceduralGrassTileDirty(ProceduralGrassTile& tile)
{
    tile.dirty = true;
    tile.tileRevision = std::max<u64>(tile.tileRevision + 1ull, 1ull);
}

void MarkAllProceduralGrassTilesDirty(std::unordered_map<ProceduralGrassTileKey,
                                                          ProceduralGrassTile,
                                                          ProceduralGrassTileKeyHasher>& tiles)
{
    for (auto& [tileKey, tile] : tiles)
    {
        (void)tileKey;
        MarkProceduralGrassTileDirty(tile);
    }
}

[[nodiscard]] u32 MarkProceduralGrassTilesDirtyForWeightRegions(TerrainComponent& terrain)
{
    if (terrain.effectiveWeightDirtyRegions.empty() || terrain.splatMapResolution == 0u)
    {
        return 0u;
    }

    u32 dirtiedTiles = 0u;
    const f32 invMaxCoord = 1.0f / static_cast<f32>(std::max(terrain.splatMapResolution, 1u) - 1u);
    for (auto& [typeIndex, tiles] : terrain.foliage.proceduralTiles)
    {
        if (typeIndex >= terrain.foliage.foliageTypes.size())
        {
            continue;
        }

        const FoliageType& foliageType = terrain.foliage.foliageTypes[typeIndex];
        if (!IsProceduralGrassRenderType(foliageType.renderType))
        {
            continue;
        }

        const f32 tileSize = std::max(foliageType.proceduralCellSize, 1.0f);
        for (const TerrainWeightDirtyRegion& region : terrain.effectiveWeightDirtyRegions)
        {
            const f32 minLocalX = static_cast<f32>(region.x0) * invMaxCoord * terrain.width;
            const f32 maxLocalX = static_cast<f32>(region.x1) * invMaxCoord * terrain.width;
            const f32 minLocalZ = static_cast<f32>(region.y0) * invMaxCoord * terrain.length;
            const f32 maxLocalZ = static_cast<f32>(region.y1) * invMaxCoord * terrain.length;
            const i32 tileMinX = static_cast<i32>(std::floor(minLocalX / tileSize));
            const i32 tileMaxX = static_cast<i32>(std::ceil(maxLocalX / tileSize));
            const i32 tileMinZ = static_cast<i32>(std::floor(minLocalZ / tileSize));
            const i32 tileMaxZ = static_cast<i32>(std::ceil(maxLocalZ / tileSize));
            for (i32 tileZ = tileMinZ; tileZ <= tileMaxZ; ++tileZ)
            {
                for (i32 tileX = tileMinX; tileX <= tileMaxX; ++tileX)
                {
                    ProceduralGrassTileKey key{ glm::ivec2(tileX, tileZ) };
                    auto tileIt = tiles.find(key);
                    if (tileIt == tiles.end())
                    {
                        continue;
                    }

                    MarkProceduralGrassTileDirty(tileIt->second);
                    ++dirtiedTiles;
                }
            }
        }
    }

    return dirtiedTiles;
}

[[nodiscard]] ProceduralGrassTerrainSnapshot BuildProceduralGrassTerrainSnapshot(const TerrainComponent& terrain)
{
    ProceduralGrassTerrainSnapshot snapshot{};
    snapshot.width = terrain.width;
    snapshot.length = terrain.length;
    snapshot.heightResolution = terrain.heightResolution;
    snapshot.heightData = terrain.heightData;
    for (u32 layerIndex = 0u; layerIndex < TerrainComponent::MaxPaintLayers; ++layerIndex)
    {
        snapshot.paintLayerUsed[layerIndex] = IsTerrainRenderChannelUsed(terrain, layerIndex);
    }

    for (u32 layerIndex = 0u; layerIndex < TerrainComponent::MaxPaintLayers; ++layerIndex)
    {
        ProceduralGrassTerrainLayerSnapshot& layerSnapshot = snapshot.layers[layerIndex];
        if (!IsTerrainRenderChannelUsed(terrain, layerIndex))
        {
            continue;
        }

        const TerrainWeightmap* weightmap = GetTerrainEffectiveWeightmap(terrain, 0u);
        if (weightmap == nullptr || weightmap->resolution == 0u || weightmap->weights.empty())
        {
            continue;
        }

        layerSnapshot.valid = true;
        layerSnapshot.resolution = weightmap->resolution;
        layerSnapshot.channelIndex = layerIndex;
        layerSnapshot.weights = weightmap->weights;
    }

    return snapshot;
}

[[nodiscard]] u64 BuildProceduralGrassRenderStateHash(const FoliageType& foliageType, u32 typeIndex)
{
    u64 hash = 0xcbf29ce484222325ull;
    hash = HashCombineLocal(hash, static_cast<u64>(typeIndex + 1u));
    hash = HashCombineLocal(hash, static_cast<u64>(foliageType.mesh.high));
    hash = HashCombineLocal(hash, static_cast<u64>(foliageType.mesh.low));
    hash = HashCombineLocal(hash, static_cast<u64>(foliageType.material.high));
    hash = HashCombineLocal(hash, static_cast<u64>(foliageType.material.low));
    hash = HashCombineLocal(hash, static_cast<u64>(foliageType.grassShader.high));
    hash = HashCombineLocal(hash, static_cast<u64>(foliageType.grassShader.low));
    hash = HashCombineLocal(hash, foliageType.castShadows ? 1ull : 0ull);
    hash = HashCombineLocal(hash, foliageType.receiveShadows ? 1ull : 0ull);
    for (const AssetHandle materialSlot : foliageType.materialSlots)
    {
        hash = HashCombineLocal(hash, static_cast<u64>(materialSlot.high));
        hash = HashCombineLocal(hash, static_cast<u64>(materialSlot.low));
    }
    const u32 lodCount = static_cast<u32>(foliageType.lodLevels.size());
    hash = HashCombineLocal(hash, static_cast<u64>(lodCount));
    for (const ProceduralGrassLODLevel& lod : foliageType.lodLevels)
    {
        hash = HashCombineLocal(hash, static_cast<u64>(lod.enabled ? 1u : 0u));
        HashAppendBytesLocal(hash, &lod.startDistance, sizeof(lod.startDistance));
        HashAppendBytesLocal(hash, &lod.densityMultiplier, sizeof(lod.densityMultiplier));
        HashAppendBytesLocal(hash, &lod.minScale, sizeof(lod.minScale));
        HashAppendBytesLocal(hash, &lod.maxScale, sizeof(lod.maxScale));
        hash = HashCombineLocal(hash, static_cast<u64>(lod.mesh.high));
        hash = HashCombineLocal(hash, static_cast<u64>(lod.mesh.low));
        hash = HashCombineLocal(hash, static_cast<u64>(lod.material.high));
        hash = HashCombineLocal(hash, static_cast<u64>(lod.material.low));
        for (const AssetHandle materialSlot : lod.materialSlots)
        {
            hash = HashCombineLocal(hash, static_cast<u64>(materialSlot.high));
            hash = HashCombineLocal(hash, static_cast<u64>(materialSlot.low));
        }
    }
    return hash;
}

[[nodiscard]] ProceduralGrassRenderGroupKey BuildProceduralGrassRenderGroupKey(const FoliageType& foliageType,
                                                                               u32 typeIndex,
                                                                               u32 lodIndex,
                                                                               const ProceduralGrassLODLevel& lod)
{
    ProceduralGrassRenderGroupKey key{};
    key.mesh = ResolveProceduralGrassLodMesh(foliageType, lod);
    key.materialSlots = BuildProceduralGrassLodMaterialSlots(foliageType, lod);
    key.material = !key.materialSlots.empty() ? key.materialSlots[0] : lod.material;
    if (!key.material.IsValid())
    {
        key.material = foliageType.material;
    }
    key.shader = foliageType.grassShader;
    key.typeIndex = typeIndex;
    key.lod = lodIndex;
    key.castShadows = foliageType.castShadows;
    key.receiveShadows = foliageType.receiveShadows;
    return key;
}

void RebuildProceduralGrassRenderGroups(TerrainFoliageComponent& foliage,
                                        u32 typeIndex,
                                        const Vec3& localCameraPosition)
{
    auto cacheIt = foliage.proceduralRenderGroupCaches.find(typeIndex);
    if (cacheIt == foliage.proceduralRenderGroupCaches.end())
    {
        return;
    }

    auto tileMapIt = foliage.proceduralTiles.find(typeIndex);
    if (tileMapIt == foliage.proceduralTiles.end())
    {
        cacheIt->second.groups.clear();
        cacheIt->second.orderedKeys.clear();
        cacheIt->second.dirty = false;
        return;
    }

    if (typeIndex >= foliage.foliageTypes.size())
    {
        return;
    }

    FoliageType foliageType = foliage.foliageTypes[typeIndex];
    NormalizeFoliageTypeSettings(foliageType);
    ProceduralGrassRenderGroupCache& cache = cacheIt->second;
    cache.groups.clear();
    cache.orderedKeys.clear();

    const auto& tiles = tileMapIt->second;
    for (const auto& [tileKey, tile] : tiles)
    {
        if (!tile.visible || tile.instanceCount == 0u)
        {
            continue;
        }

        const f32 tileSize = std::max(foliageType.proceduralCellSize, 0.1f);
        const f32 tileCenterX = (static_cast<f32>(tileKey.coord.x) + 0.5f) * tileSize;
        const f32 tileCenterZ = (static_cast<f32>(tileKey.coord.y) + 0.5f) * tileSize;
        const Vec3 tileCenter(tileCenterX, localCameraPosition.y, tileCenterZ);
        const f32 lodDistance = foliageType.enableChunkLOD
            ? tileCenter.Distance(localCameraPosition)
            : 0.0f;
        const int selectedLod = SelectProceduralGrassChunkLOD(foliageType, lodDistance);
        if (selectedLod < 0)
        {
            continue;
        }

        const u32 lodIndex = static_cast<u32>(selectedLod);
        if (lodIndex >= foliageType.lodLevels.size())
        {
            continue;
        }
        const ProceduralGrassLODLevel& lod = foliageType.lodLevels[lodIndex];

        const ProceduralGrassRenderGroupKey groupKey = BuildProceduralGrassRenderGroupKey(
            foliageType,
            typeIndex,
            lodIndex,
            lod);
        if (!groupKey.mesh.IsValid())
        {
            continue;
        }
        auto [groupIt, inserted] = cache.groups.try_emplace(groupKey);
        ProceduralGrassRenderGroup& group = groupIt->second;
        if (inserted)
        {
            group.mesh = groupKey.mesh;
            group.materialSlots = groupKey.materialSlots;
            group.material = groupKey.material;
            group.shader = groupKey.shader;
            group.typeIndex = groupKey.typeIndex;
            group.lod = groupKey.lod;
            group.castShadows = groupKey.castShadows;
            group.receiveShadows = groupKey.receiveShadows;
            group.groupKey = HashCombineLocal(
                cache.renderStateHash,
                static_cast<u64>(ProceduralGrassRenderGroupKeyHasher{}(groupKey)));
            group.instances.clear();
            group.instanceTransforms.clear();
        }

        const f32 lodDensity = std::clamp(lod.densityMultiplier, 0.0f, 1.0f);
        for (u32 instanceIndex = 0u;
             instanceIndex < static_cast<u32>(tile.instances.size())
                && instanceIndex < static_cast<u32>(tile.instanceTransforms.size());
             ++instanceIndex)
        {
            if (!ShouldKeepProceduralGrassInstanceForLod(tile, instanceIndex, lodDensity))
            {
                continue;
            }

            group.instances.push_back(tile.instances[instanceIndex]);
            group.instanceTransforms.push_back(tile.instanceTransforms[instanceIndex]);
        }
    }

    std::vector<ProceduralGrassRenderGroupKey> nonEmptyKeys{};
    nonEmptyKeys.reserve(cache.groups.size());
    for (auto it = cache.groups.begin(); it != cache.groups.end(); )
    {
        ProceduralGrassRenderGroup& group = it->second;
        group.instanceCount = static_cast<u32>(group.instanceTransforms.size());
        if (group.instanceCount == 0u)
        {
            it = cache.groups.erase(it);
            continue;
        }

        group.uploadRevision = BuildProceduralGrassTileUploadRevision(
            Span<const Mat4x4>(group.instanceTransforms.data(), group.instanceTransforms.size()));
        group.dirty = false;
        nonEmptyKeys.push_back(it->first);
        ++it;
    }

    std::sort(
        nonEmptyKeys.begin(),
        nonEmptyKeys.end(),
        [](const ProceduralGrassRenderGroupKey& lhs, const ProceduralGrassRenderGroupKey& rhs)
        {
            if (lhs.lod != rhs.lod)
            {
                return lhs.lod < rhs.lod;
            }
            if (lhs.mesh != rhs.mesh)
            {
                if (lhs.mesh.high != rhs.mesh.high)
                {
                    return lhs.mesh.high < rhs.mesh.high;
                }
                return lhs.mesh.low < rhs.mesh.low;
            }
            return ProceduralGrassRenderGroupKeyHasher{}(lhs)
                < ProceduralGrassRenderGroupKeyHasher{}(rhs);
        });
    cache.orderedKeys = std::move(nonEmptyKeys);

    cache.dirty = false;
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

[[nodiscard]] f32 SampleProceduralDensityMap(const std::vector<float>& densityMap,
                                              u32 resolution,
                                              f32 worldX,
                                              f32 worldZ,
                                              f32 terrainOriginX,
                                              f32 terrainOriginZ,
                                              f32 terrainWidth,
                                              f32 terrainLength)
{
    if (densityMap.empty())
    {
        return 1.0f;
    }

    const f32 u = (worldX - terrainOriginX) / terrainWidth;
    const f32 v = (worldZ - terrainOriginZ) / terrainLength;

    if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f)
    {
        return 0.0f;
    }

    const f32 fx = u * static_cast<f32>(resolution - 1);
    const f32 fz = v * static_cast<f32>(resolution - 1);

    const u32 x0 = static_cast<u32>(std::floor(fx));
    const u32 z0 = static_cast<u32>(std::floor(fz));
    const u32 x1 = std::min(x0 + 1u, resolution - 1u);
    const u32 z1 = std::min(z0 + 1u, resolution - 1u);

    const f32 tx = fx - static_cast<f32>(x0);
    const f32 tz = fz - static_cast<f32>(z0);

    const usize idx00 = static_cast<usize>(z0) * resolution + x0;
    const usize idx10 = static_cast<usize>(z0) * resolution + x1;
    const usize idx01 = static_cast<usize>(z1) * resolution + x0;
    const usize idx11 = static_cast<usize>(z1) * resolution + x1;

    const f32 v00 = densityMap[idx00];
    const f32 v10 = densityMap[idx10];
    const f32 v01 = densityMap[idx01];
    const f32 v11 = densityMap[idx11];

    const f32 top = v00 + (v10 - v00) * tx;
    const f32 bot = v01 + (v11 - v01) * tx;
    return top + (bot - top) * tz;
}

[[nodiscard]] f32 EvaluateProceduralLayerMask(const FoliageType& foliageType,
                                               const ProceduralGrassTerrainSnapshot& terrain,
                                               f32 worldX,
                                               f32 worldZ)
{
    if (foliageType.proceduralAllowedTerrainLayers.empty())
    {
        return 1.0f;
    }

    if (terrain.heightResolution < 2u || terrain.width <= 0.0f || terrain.length <= 0.0f)
    {
        return 0.0f;
    }

    const f32 u = std::clamp(worldX / terrain.width, 0.0f, 1.0f);
    const f32 v = std::clamp(worldZ / terrain.length, 0.0f, 1.0f);

    u32 usableMaskCount = 0u;
    u32 usableIncludeMaskCount = 0u;
    for (const auto& layerMask : foliageType.proceduralAllowedTerrainLayers)
    {
        if (layerMask.layerIndex < 0 || layerMask.layerIndex >= TerrainComponent::MaxPaintLayers)
        {
            continue;
        }
        const u32 layerIndex = static_cast<u32>(layerMask.layerIndex);
        if (!terrain.paintLayerUsed[layerIndex])
        {
            continue;
        }
        const ProceduralGrassTerrainLayerSnapshot& layer = terrain.layers[layerIndex];
        if (!layer.valid || layer.resolution == 0u || layer.weights.empty())
        {
            continue;
        }
        ++usableMaskCount;
        if (layerMask.mode == GrassLayerMaskMode::Include)
        {
            ++usableIncludeMaskCount;
        }
    }

    // If authored mask entries are present but currently unusable (invalid indices, missing layers),
    // do not blank all procedural grass. Treat as no mask restriction.
    if (usableMaskCount == 0u)
    {
        return 1.0f;
    }

    auto sampleLayerMaskWeight = [&](const GrassLayerMask& layerMask, f32& outWeight) -> bool
    {
        outWeight = 0.0f;
        if (layerMask.layerIndex < 0 || layerMask.layerIndex >= TerrainComponent::MaxPaintLayers)
        {
            return false;
        }
        const u32 layerIndex = static_cast<u32>(layerMask.layerIndex);
        if (!terrain.paintLayerUsed[layerIndex])
        {
            return false;
        }
        const ProceduralGrassTerrainLayerSnapshot& layer = terrain.layers[layerIndex];
        if (!layer.valid || layer.resolution == 0u || layer.weights.empty())
        {
            return false;
        }

        const u32 splatX = static_cast<u32>(std::clamp(
            static_cast<i32>(std::lround(u * static_cast<f32>(layer.resolution - 1u))),
            0,
            static_cast<i32>(layer.resolution - 1u)));
        const u32 splatZ = static_cast<u32>(std::clamp(
            static_cast<i32>(std::lround(v * static_cast<f32>(layer.resolution - 1u))),
            0,
            static_cast<i32>(layer.resolution - 1u)));
        const usize idx = static_cast<usize>(splatZ) * static_cast<usize>(layer.resolution)
            + static_cast<usize>(splatX);
        if (idx >= layer.weights.size())
        {
            return false;
        }

        outWeight = GetWeightChannelLocal(layer.weights[idx], layer.channelIndex);
        return true;
    };

    for (const auto& layerMask : foliageType.proceduralAllowedTerrainLayers)
    {
        if (layerMask.mode != GrassLayerMaskMode::Exclude)
        {
            continue;
        }

        f32 weight = 0.0f;
        if (sampleLayerMaskWeight(layerMask, weight) && weight >= layerMask.minWeight)
        {
            return 0.0f;
        }
    }

    if (usableIncludeMaskCount == 0u)
    {
        return 1.0f;
    }

    switch (foliageType.proceduralLayerBlendMode)
    {
    case GrassLayerBlendMode::Any:
        {
            for (const auto& layerMask : foliageType.proceduralAllowedTerrainLayers)
            {
                if (layerMask.mode != GrassLayerMaskMode::Include)
                {
                    continue;
                }

                f32 weight = 0.0f;
                if (sampleLayerMaskWeight(layerMask, weight) && weight >= layerMask.minWeight)
                {
                    return 1.0f;
                }
            }
            return 0.0f;
        }

    case GrassLayerBlendMode::All:
        {
            for (const auto& layerMask : foliageType.proceduralAllowedTerrainLayers)
            {
                if (layerMask.mode != GrassLayerMaskMode::Include)
                {
                    continue;
                }

                f32 weight = 0.0f;
                if (!sampleLayerMaskWeight(layerMask, weight) || weight < layerMask.minWeight)
                {
                    return 0.0f;
                }
            }
            return 1.0f;
        }

    case GrassLayerBlendMode::WeightedSum:
        {
            f32 sum = 0.0f;
            for (const auto& layerMask : foliageType.proceduralAllowedTerrainLayers)
            {
                if (layerMask.mode != GrassLayerMaskMode::Include)
                {
                    continue;
                }

                f32 weight = 0.0f;
                if (!sampleLayerMaskWeight(layerMask, weight))
                {
                    continue;
                }

                sum += weight * layerMask.influence;
            }
            return std::clamp(sum, 0.0f, 1.0f);
        }

    default:
        return 1.0f;
    }
}

[[nodiscard]] f32 SampleTerrainHeightAtWorld(const TerrainComponent& terrain, f32 worldX, f32 worldZ)
{
    if (!terrain.IsValid() || terrain.heightResolution < 2u || terrain.width <= 0.0f || terrain.length <= 0.0f)
    {
        return 0.0f;
    }

    const f32 u = worldX / terrain.width;
    const f32 v = worldZ / terrain.length;
    if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f)
    {
        return 0.0f;
    }

    const f32 gridMax = static_cast<f32>(terrain.heightResolution - 1u);
    const f32 fx = u * gridMax;
    const f32 fz = v * gridMax;
    const u32 x0 = static_cast<u32>(std::floor(fx));
    const u32 z0 = static_cast<u32>(std::floor(fz));
    const u32 x1 = std::min(x0 + 1u, terrain.heightResolution - 1u);
    const u32 z1 = std::min(z0 + 1u, terrain.heightResolution - 1u);

    const f32 tx = fx - static_cast<f32>(x0);
    const f32 tz = fz - static_cast<f32>(z0);

    const f32 h00 = terrain.GetWorldHeight(x0, z0);
    const f32 h10 = terrain.GetWorldHeight(x1, z0);
    const f32 h01 = terrain.GetWorldHeight(x0, z1);
    const f32 h11 = terrain.GetWorldHeight(x1, z1);

    if ((tx + tz) <= 1.0f)
    {
        return h00 + (h10 - h00) * tx + (h01 - h00) * tz;
    }

    const f32 sx = 1.0f - tx;
    const f32 sz = 1.0f - tz;
    return h11 + (h01 - h11) * sx + (h10 - h11) * sz;
}

[[nodiscard]] f32 SampleTerrainHeightAtWorld(const ProceduralGrassTerrainSnapshot& terrain,
                                             f32 worldX,
                                             f32 worldZ)
{
    if (terrain.heightResolution < 2u || terrain.heightData.empty()
        || terrain.width <= 0.0f || terrain.length <= 0.0f)
    {
        return 0.0f;
    }

    const f32 u = worldX / terrain.width;
    const f32 v = worldZ / terrain.length;

    if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f)
    {
        return 0.0f;
    }

    const f32 fx = u * static_cast<f32>(terrain.heightResolution - 1u);
    const f32 fz = v * static_cast<f32>(terrain.heightResolution - 1u);

    const u32 x0 = static_cast<u32>(std::floor(fx));
    const u32 z0 = static_cast<u32>(std::floor(fz));
    const u32 x1 = std::min(x0 + 1u, terrain.heightResolution - 1u);
    const u32 z1 = std::min(z0 + 1u, terrain.heightResolution - 1u);

    const f32 tx = fx - static_cast<f32>(x0);
    const f32 tz = fz - static_cast<f32>(z0);

    const usize stride = static_cast<usize>(terrain.heightResolution);
    const f32 h00 = terrain.heightData[static_cast<usize>(z0) * stride + static_cast<usize>(x0)];
    const f32 h10 = terrain.heightData[static_cast<usize>(z0) * stride + static_cast<usize>(x1)];
    const f32 h01 = terrain.heightData[static_cast<usize>(z1) * stride + static_cast<usize>(x0)];
    const f32 h11 = terrain.heightData[static_cast<usize>(z1) * stride + static_cast<usize>(x1)];

    if ((tx + tz) <= 1.0f)
    {
        return h00 + (h10 - h00) * tx + (h01 - h00) * tz;
    }

    const f32 sx = 1.0f - tx;
    const f32 sz = 1.0f - tz;
    return h11 + (h01 - h11) * sx + (h10 - h11) * sz;
}

[[nodiscard]] Vec3 SampleTerrainNormalAtWorld(const TerrainComponent& terrain, f32 worldX, f32 worldZ)
{
    if (!terrain.IsValid() || terrain.heightResolution < 2u || terrain.width <= 0.0f || terrain.length <= 0.0f)
    {
        return Vec3::Up();
    }

    const f32 u = worldX / terrain.width;
    const f32 v = worldZ / terrain.length;
    if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f)
    {
        return Vec3::Up();
    }

    const f32 gridMax = static_cast<f32>(terrain.heightResolution - 1u);
    const f32 fx = u * gridMax;
    const f32 fz = v * gridMax;
    const u32 x0 = static_cast<u32>(std::floor(fx));
    const u32 z0 = static_cast<u32>(std::floor(fz));
    const u32 x1 = std::min(x0 + 1u, terrain.heightResolution - 1u);
    const u32 z1 = std::min(z0 + 1u, terrain.heightResolution - 1u);

    const f32 tx = fx - static_cast<f32>(x0);
    const f32 tz = fz - static_cast<f32>(z0);

    const f32 h00 = terrain.GetWorldHeight(x0, z0);
    const f32 h10 = terrain.GetWorldHeight(x1, z0);
    const f32 h01 = terrain.GetWorldHeight(x0, z1);
    const f32 h11 = terrain.GetWorldHeight(x1, z1);

    const f32 cellSizeX = terrain.width / gridMax;
    const f32 cellSizeZ = terrain.length / gridMax;

    glm::vec3 edgeA{};
    glm::vec3 edgeB{};
    if ((tx + tz) <= 1.0f)
    {
        edgeA = glm::vec3(0.0f, h01 - h00, cellSizeZ);
        edgeB = glm::vec3(cellSizeX, h10 - h00, 0.0f);
    }
    else
    {
        edgeA = glm::vec3(-cellSizeX, h01 - h10, cellSizeZ);
        edgeB = glm::vec3(0.0f, h11 - h10, cellSizeZ);
    }

    glm::vec3 normal = glm::cross(edgeA, edgeB);
    const f32 len = glm::length(normal);
    if (len > 0.0001f)
    {
        normal /= len;
    }
    else
    {
        normal = glm::vec3(0.0f, 1.0f, 0.0f);
    }

    return Vec3(normal.x, normal.y, normal.z);
}

[[nodiscard]] Vec3 SampleTerrainNormalAtWorld(const ProceduralGrassTerrainSnapshot& terrain,
                                              f32 worldX,
                                              f32 worldZ)
{
    if (terrain.heightResolution < 2u || terrain.heightData.empty()
        || terrain.width <= 0.0f || terrain.length <= 0.0f)
    {
        return Vec3::Up();
    }

    const f32 u = worldX / terrain.width;
    const f32 v = worldZ / terrain.length;

    if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f)
    {
        return Vec3::Up();
    }

    const f32 gridMax = static_cast<f32>(terrain.heightResolution - 1u);
    const f32 fx = u * gridMax;
    const f32 fz = v * gridMax;
    const u32 x0 = static_cast<u32>(std::floor(fx));
    const u32 z0 = static_cast<u32>(std::floor(fz));
    const u32 x1 = std::min(x0 + 1u, terrain.heightResolution - 1u);
    const u32 z1 = std::min(z0 + 1u, terrain.heightResolution - 1u);

    const f32 tx = fx - static_cast<f32>(x0);
    const f32 tz = fz - static_cast<f32>(z0);

    const usize stride = static_cast<usize>(terrain.heightResolution);
    const f32 h00 = terrain.heightData[static_cast<usize>(z0) * stride + static_cast<usize>(x0)];
    const f32 h10 = terrain.heightData[static_cast<usize>(z0) * stride + static_cast<usize>(x1)];
    const f32 h01 = terrain.heightData[static_cast<usize>(z1) * stride + static_cast<usize>(x0)];
    const f32 h11 = terrain.heightData[static_cast<usize>(z1) * stride + static_cast<usize>(x1)];

    const f32 cellSizeX = terrain.width / gridMax;
    const f32 cellSizeZ = terrain.length / gridMax;

    glm::vec3 edgeA{};
    glm::vec3 edgeB{};
    if ((tx + tz) <= 1.0f)
    {
        edgeA = glm::vec3(0.0f, h01 - h00, cellSizeZ);
        edgeB = glm::vec3(cellSizeX, h10 - h00, 0.0f);
    }
    else
    {
        edgeA = glm::vec3(-cellSizeX, h01 - h10, cellSizeZ);
        edgeB = glm::vec3(0.0f, h11 - h10, cellSizeZ);
    }

    glm::vec3 normal = glm::cross(edgeA, edgeB);
    const f32 len = glm::length(normal);
    if (len > 0.0001f)
    {
        normal /= len;
    }
    else
    {
        normal = glm::vec3(0.0f, 1.0f, 0.0f);
    }

    return Vec3(normal.x, normal.y, normal.z);
}

void GenerateProceduralGrassTileInstances(GrassTileGenerationWorkItem& work)
{
    if (work.terrainSnapshot == nullptr)
    {
        return;
    }

    const ProceduralGrassTerrainSnapshot& terrain = *work.terrainSnapshot;
    const FoliageType& foliageType = work.foliageType;
    GrassTileGenerationResult& outResult = work.result;

    outResult.grassType = work.job.grassType;
    outResult.tileCoord = work.job.tileCoord;
    outResult.tileRevision = work.job.tileRevision;
    outResult.instances.clear();

    const f32 cellSize = foliageType.proceduralCellSize;
    const glm::ivec2 tc = work.job.tileCoord;
    const u32 seed = foliageType.proceduralSeed;

    const f32 cellMinX = static_cast<f32>(tc.x) * cellSize;
    const f32 cellMinZ = static_cast<f32>(tc.y) * cellSize;

    const u32 candidatesPerAxis = ComputeProceduralGrassCandidatesPerAxis(foliageType);
    const u32 candidatesPerCell = candidatesPerAxis * candidatesPerAxis;
    const f32 baseDensityAcceptance = std::clamp(foliageType.proceduralBaseDensity, 0.0f, 1.0f);

    for (u32 i = 0; i < candidatesPerCell; ++i)
    {
        const u32 candidateX = i % candidatesPerAxis;
        const u32 candidateZ = i / candidatesPerAxis;
        const glm::vec2 baseUv = (glm::vec2(static_cast<f32>(candidateX), static_cast<f32>(candidateZ)) + glm::vec2(0.5f))
            / static_cast<f32>(candidatesPerAxis);
        glm::vec2 candidateOffset(
            StableProceduralGrassRandom01(tc.x, tc.y, seed, i, 0u),
            StableProceduralGrassRandom01(tc.x, tc.y, seed, i, 1u));
        candidateOffset = (candidateOffset * 2.0f - glm::vec2(1.0f))
            * (std::clamp(foliageType.cellRandomOffsetStrength, 0.0f, 2.0f) / static_cast<f32>(candidatesPerAxis));
        // Debug lattice mode: keep lattice structure but randomize each candidate independently.
        const glm::vec2 localCellUv = glm::clamp(baseUv + candidateOffset, glm::vec2(0.0f), glm::vec2(1.0f));

        const f32 worldX = cellMinX + localCellUv.x * cellSize;
        const f32 worldZ = cellMinZ + localCellUv.y * cellSize;

        if (worldX < 0.0f || worldX > terrain.width || worldZ < 0.0f || worldZ > terrain.length)
        {
            continue;
        }

        const f32 height = SampleTerrainHeightAtWorld(terrain, worldX, worldZ);
        if (height < foliageType.minHeight || height > foliageType.maxHeight)
        {
            continue;
        }

        const Vec3 normal = SampleTerrainNormalAtWorld(terrain, worldX, worldZ);
        const f32 slopeDegrees = glm::degrees(std::acos(glm::clamp(glm::dot(glm::vec3(normal.Glm()), glm::vec3(0.0f, 1.0f, 0.0f)), -1.0f, 1.0f)));
        if (slopeDegrees < foliageType.minSlope || slopeDegrees > foliageType.maxSlope)
        {
            continue;
        }

        const f32 layerFactor = EvaluateProceduralLayerMask(foliageType, terrain, worldX, worldZ);
        if (layerFactor <= 0.0001f)
        {
            continue;
        }

        const f32 densityRoll = StableProceduralGrassRandom01(tc.x, tc.y, seed, i, 3u);
        if (densityRoll > (baseDensityAcceptance * layerFactor))
        {
            continue;
        }

        const f32 scaleRoll = StableProceduralGrassRandom01(tc.x, tc.y, seed, i, 8u);
        const f32 scale = std::lerp(foliageType.minScale, foliageType.maxScale, scaleRoll);
        const f32 yaw = foliageType.randomYaw
            ? (StableProceduralGrassRandom01(tc.x, tc.y, seed, i, 2u) * 360.0f)
            : 0.0f;

        const f32 surfaceOffset = std::clamp(foliageType.proceduralSurfaceOffset, 0.0f, 0.05f);
        const glm::vec3 position = glm::vec3(worldX, height, worldZ)
            + glm::vec3(normal.x, normal.y, normal.z) * surfaceOffset;
        const glm::quat yawQuat = glm::angleAxis(glm::radians(yaw), glm::vec3(0.0f, 1.0f, 0.0f));
        const glm::quat alignQuat = foliageType.alignToSurface
            ? BuildSurfaceAlignmentRotation(glm::vec3(normal.x, normal.y, normal.z))
            : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
        const glm::quat rotation = glm::normalize(alignQuat * yawQuat);

        Mat4x4 transform = Mat4x4::TRS(
            Vec3(position.x, position.y, position.z),
            Quat(rotation.x, rotation.y, rotation.z, rotation.w),
            Vec3(scale, scale, scale));

        GrassInstanceGPU instance;
        instance.transform = transform;
        instance.scaleVariation = scale;
        outResult.instances.push_back(instance);
    }
}

void ProceduralGrassTileGenerationJobFunction(void* data)
{
    auto* work = static_cast<GrassTileGenerationWorkItem*>(data);
    if (work == nullptr)
    {
        return;
    }

    GenerateProceduralGrassTileInstances(*work);
}

[[nodiscard]] ProceduralGrassQueuedResultKey BuildQueuedResultKey(u32 typeIndex, const glm::ivec2& tileCoord)
{
    return ProceduralGrassQueuedResultKey{ .grassType = typeIndex, .tileCoord = tileCoord };
}

void QueueProceduralGrassResult(TerrainFoliageComponent& foliage, GrassTileGenerationResult&& result)
{
    const ProceduralGrassQueuedResultKey key = BuildQueuedResultKey(result.grassType, result.tileCoord);
    if (foliage.proceduralQueuedResultSet.find(key) != foliage.proceduralQueuedResultSet.end())
    {
        for (GrassTileGenerationResult& existing : foliage.proceduralQueuedTileResults)
        {
            if (existing.grassType == result.grassType
                && existing.tileCoord.x == result.tileCoord.x
                && existing.tileCoord.y == result.tileCoord.y)
            {
                existing = std::move(result);
                return;
            }
        }
    }

    foliage.proceduralQueuedResultSet.insert(key);
    foliage.proceduralQueuedTileResults.push_back(std::move(result));
}

u32 ApplyQueuedProceduralGrassResults(TerrainFoliageComponent& foliage, u32 maxUploadsPerFrame)
{
    u32 uploads = 0u;
    if (foliage.proceduralQueuedTileResults.empty())
    {
        return uploads;
    }

    const usize queuedCount = foliage.proceduralQueuedTileResults.size();
    for (usize i = 0u; i < queuedCount; ++i)
    {
        GrassTileGenerationResult result = std::move(foliage.proceduralQueuedTileResults.front());
        foliage.proceduralQueuedTileResults.pop_front();

        const ProceduralGrassQueuedResultKey key = BuildQueuedResultKey(result.grassType, result.tileCoord);

        auto tileMapIt = foliage.proceduralTiles.find(result.grassType);
        if (tileMapIt == foliage.proceduralTiles.end())
        {
            foliage.proceduralQueuedResultSet.erase(key);
            continue;
        }

        auto tileIt = tileMapIt->second.find(ProceduralGrassTileKey{ result.tileCoord });
        if (tileIt == tileMapIt->second.end())
        {
            foliage.proceduralQueuedResultSet.erase(key);
            continue;
        }

        ProceduralGrassTile& tile = tileIt->second;
        if (tile.tileRevision != result.tileRevision)
        {
            foliage.proceduralQueuedResultSet.erase(key);
            continue;
        }

        if (uploads >= maxUploadsPerFrame)
        {
            foliage.proceduralQueuedTileResults.push_back(std::move(result));
            continue;
        }

        tile.instances = std::move(result.instances);
        tile.instanceTransforms.clear();
        tile.instanceTransforms.reserve(tile.instances.size());
        for (const GrassInstanceGPU& instance : tile.instances)
        {
            tile.instanceTransforms.push_back(instance.transform);
        }

        tile.instanceCount = static_cast<u32>(tile.instances.size());
        tile.uploadRevision = BuildProceduralGrassTileUploadRevision(
            Span<const Mat4x4>(tile.instanceTransforms.data(), tile.instanceTransforms.size()));
        tile.dirty = false;

        auto cacheIt = foliage.proceduralRenderGroupCaches.find(result.grassType);
        if (cacheIt != foliage.proceduralRenderGroupCaches.end())
        {
            cacheIt->second.dirty = true;
        }

        foliage.proceduralQueuedResultSet.erase(key);
        ++uploads;
    }

    return uploads;
}

} // anonymous namespace

void PaintProceduralGrassDensity(TerrainComponent& terrain,
                                  const Mat4x4& terrainWorldMatrix,
                                  u32 grassTypeIndex,
                                  const glm::vec2& worldXZ,
                                  float radius,
                                  float strength,
                                  bool erase,
                                  GrassMaskPaintMode paintMode)
{
    ZoneScoped;

    if (grassTypeIndex >= terrain.foliage.foliageTypes.size())
    {
        return;
    }

    auto& foliageType = terrain.foliage.foliageTypes[grassTypeIndex];
    if (!IsProceduralGrassRenderType(foliageType.renderType))
    {
        return;
    }

    std::vector<float>& densityMap = (paintMode == GrassMaskPaintMode::Inclusion)
        ? foliageType.proceduralInclusionMask
        : foliageType.proceduralExclusionMask;
    if (densityMap.empty())
    {
        const u32 res = foliageType.proceduralDensityMapResolution;
        densityMap.assign(static_cast<usize>(res) * res, 0.0f);
    }

    const Mat4x4 inverseWorld = terrainWorldMatrix.Inverse();
    const Vec3 localBrushCenter = inverseWorld.TransformPoint(Vec3(worldXZ.x, 0.0f, worldXZ.y));

    const u32 res = foliageType.proceduralDensityMapResolution;
    const f32 brushMinX = localBrushCenter.x - radius;
    const f32 brushMaxX = localBrushCenter.x + radius;
    const f32 brushMinZ = localBrushCenter.z - radius;
    const f32 brushMaxZ = localBrushCenter.z + radius;

    const f32 uMin = std::max(brushMinX / terrain.width, 0.0f);
    const f32 uMax = std::min(brushMaxX / terrain.width, 1.0f);
    const f32 vMin = std::max(brushMinZ / terrain.length, 0.0f);
    const f32 vMax = std::min(brushMaxZ / terrain.length, 1.0f);

    const i32 xMin = static_cast<i32>(std::floor(uMin * static_cast<f32>(res - 1)));
    const i32 xMax = static_cast<i32>(std::ceil(uMax * static_cast<f32>(res - 1)));
    const i32 zMin = static_cast<i32>(std::floor(vMin * static_cast<f32>(res - 1)));
    const i32 zMax = static_cast<i32>(std::ceil(vMax * static_cast<f32>(res - 1)));

    const f32 radiusSquared = radius * radius;
    bool anyModified = false;

    for (i32 z = zMin; z <= zMax; ++z)
    {
        for (i32 x = xMin; x <= xMax; ++x)
        {
            if (x < 0 || x >= static_cast<i32>(res) || z < 0 || z >= static_cast<i32>(res))
            {
                continue;
            }

            const f32 u = static_cast<f32>(x) / static_cast<f32>(res - 1);
            const f32 v = static_cast<f32>(z) / static_cast<f32>(res - 1);

            const f32 texelWorldX = u * terrain.width;
            const f32 texelWorldZ = v * terrain.length;

            const f32 dx = texelWorldX - localBrushCenter.x;
            const f32 dz = texelWorldZ - localBrushCenter.z;
            const f32 distSq = dx * dx + dz * dz;

            if (distSq > radiusSquared)
            {
                continue;
            }

            const f32 falloff = 1.0f - std::sqrt(distSq) / radius;
            const f32 delta = strength * falloff;

            const usize idx = static_cast<usize>(z) * res + x;
            auto& value = densityMap[idx];

            if (erase)
            {
                value = std::max(value - delta, 0.0f);
            }
            else
            {
                value = std::min(value + delta, 1.0f);
            }

            anyModified = true;
        }
    }

    if (anyModified)
    {
        if (paintMode == GrassMaskPaintMode::Inclusion)
        {
            foliageType.proceduralInclusionMaskDirty = true;
            terrain.foliage.grassInclusionMaskRevision = std::max<u64>(terrain.foliage.grassInclusionMaskRevision + 1ull, 1ull);
        }
        else
        {
            foliageType.proceduralExclusionMaskDirty = true;
            terrain.foliage.grassExclusionMaskRevision = std::max<u64>(terrain.foliage.grassExclusionMaskRevision + 1ull, 1ull);
        }
        const f32 tileSize = foliageType.proceduralCellSize;
        const i32 tileMinX = static_cast<i32>(std::floor(brushMinX / tileSize));
        const i32 tileMaxX = static_cast<i32>(std::ceil(brushMaxX / tileSize));
        const i32 tileMinZ = static_cast<i32>(std::floor(brushMinZ / tileSize));
        const i32 tileMaxZ = static_cast<i32>(std::ceil(brushMaxZ / tileSize));

        auto& tiles = terrain.foliage.proceduralTiles[grassTypeIndex];
        for (i32 tz = tileMinZ; tz <= tileMaxZ; ++tz)
        {
            for (i32 tx = tileMinX; tx <= tileMaxX; ++tx)
            {
                ProceduralGrassTileKey key{ glm::ivec2(tx, tz) };
                auto it = tiles.find(key);
                if (it != tiles.end())
                {
                    MarkProceduralGrassTileDirty(it->second);
                }
            }
        }

        terrain.foliage.dirty = true;
    }
}

void UpdateProceduralGrassTiles(TerrainComponent& terrain,
                                 TerrainHandle terrainHandle,
                                 Genesis::Jobs::JobSystem* jobSystem,
                                 const Mat4x4& terrainWorldMatrix,
                                 const glm::vec3& cameraPosition,
                                 float frustumPlanes[6][4],
                                 bool hasFrustum)
{
    ZoneScoped;

    const auto startTime = std::chrono::high_resolution_clock::now();

    auto& foliage = terrain.foliage;
    const bool hadRegionalWeightDirty = !terrain.effectiveWeightDirtyRegions.empty();
    const u32 grassTilesDirtiedByWeightRegion = MarkProceduralGrassTilesDirtyForWeightRegions(terrain);
    terrain.effectiveWeightDirtyRegions.clear();
    if (grassTilesDirtiedByWeightRegion > 0u)
    {
        foliage.terrainPaintRevision = std::max<u64>(foliage.terrainPaintRevision + 1ull, 1ull);
    }
    terrain.effectiveWeightStats.grassChunksDirtiedByWeightChange = grassTilesDirtiedByWeightRegion;
    RegenerateTerrainEffectiveWeightmaps(terrain);
    foliage.proceduralGrassStats = {};
    const bool useGpuGeneration = foliage.grassGenerationMode == GrassGenerationMode::GPUCompute;
    const u32 updateFrame = std::max(foliage.proceduralTileUpdateFrame + 1u, 1u);
    foliage.proceduralTileUpdateFrame = updateFrame;

    const u64 terrainHeightDirtySignalHash = BuildTerrainHeightDirtySignalHash(terrain);
    if (foliage.lastObservedTerrainHeightDirtySignalHash != terrainHeightDirtySignalHash)
    {
        foliage.lastObservedTerrainHeightDirtySignalHash = terrainHeightDirtySignalHash;
        foliage.terrainHeightRevision = std::max<u64>(foliage.terrainHeightRevision + 1ull, 1ull);
        for (auto& [typeIndex, tiles] : foliage.proceduralTiles)
        {
            (void)typeIndex;
            MarkAllProceduralGrassTilesDirty(tiles);
        }
    }

    const u64 terrainPaintDirtySignalHash = BuildTerrainPaintDirtySignalHash(terrain);
    if (foliage.lastObservedTerrainPaintDirtySignalHash != terrainPaintDirtySignalHash)
    {
        foliage.lastObservedTerrainPaintDirtySignalHash = terrainPaintDirtySignalHash;
        foliage.terrainPaintRevision = std::max<u64>(foliage.terrainPaintRevision + 1ull, 1ull);
        if (!hadRegionalWeightDirty)
        {
            for (auto& [typeIndex, tiles] : foliage.proceduralTiles)
            {
                (void)typeIndex;
                MarkAllProceduralGrassTilesDirty(tiles);
            }
        }
    }

    const u32 appliedTileUploads = useGpuGeneration
        ? 0u
        : ApplyQueuedProceduralGrassResults(
            foliage,
            std::max(foliage.maxGrassTileUploadsPerFrame, 1u));

    const Mat4x4 inverseWorld = terrainWorldMatrix.Inverse();
    const Vec3 localCameraPosition = inverseWorld.TransformPoint(
        Vec3(cameraPosition.x, cameraPosition.y, cameraPosition.z));
    const f32 terrainOriginX = 0.0f;
    const f32 terrainOriginZ = 0.0f;
    float localFrustumPlanes[6][4] = {};
    if (hasFrustum)
    {
        BuildLocalFrustumPlanes(terrainWorldMatrix, frustumPlanes, localFrustumPlanes);
    }
    const ProceduralGrassTerrainSnapshot terrainSnapshot = useGpuGeneration
        ? ProceduralGrassTerrainSnapshot{}
        : BuildProceduralGrassTerrainSnapshot(terrain);
    u32 generationBudget = std::max(foliage.maxGrassGenerationJobsPerFrame, 1u);

    std::vector<std::unique_ptr<GrassTileGenerationWorkItem>> frameJobs{};
    frameJobs.reserve(static_cast<usize>(generationBudget));

    bool candidateBudgetExceeded = false;
    for (u32 typeIdx = 0; typeIdx < foliage.foliageTypes.size(); ++typeIdx)
    {
        auto& foliageType = foliage.foliageTypes[typeIdx];
        if (!IsProceduralGrassRenderType(foliageType.renderType))
        {
            continue;
        }

        FoliageType normalizedType = foliageType;
        NormalizeFoliageTypeSettings(normalizedType);
        if (normalizedType.proceduralBaseDensity <= 0.0f)
        {
            normalizedType.proceduralBaseDensity = kGrassDefaultDensity;
        }
        normalizedType.proceduralCandidatesPerAxis = std::max(normalizedType.proceduralCandidatesPerAxis, 1u);
        normalizedType.proceduralCellSize = std::max(normalizedType.proceduralCellSize, 0.1f);
        normalizedType.proceduralCullDistance = std::max(normalizedType.proceduralCullDistance, 0.0f);
        normalizedType.proceduralFadeDistance = std::max(normalizedType.proceduralFadeDistance, 0.0f);
        normalizedType.proceduralPatchScale = std::max(normalizedType.proceduralPatchScale, 0.0001f);
        normalizedType.proceduralPatchThreshold = std::clamp(normalizedType.proceduralPatchThreshold, 0.0f, 1.0f);

        if (!normalizedType.enabled)
        {
            continue;
        }

        auto legacyDensityMapIt = foliage.proceduralDensityMaps.find(typeIdx);
        if (foliageType.proceduralInclusionMask.empty()
            && legacyDensityMapIt != foliage.proceduralDensityMaps.end()
            && !legacyDensityMapIt->second.empty())
        {
            foliageType.proceduralInclusionMask = legacyDensityMapIt->second;
            foliageType.proceduralInclusionMaskDirty = true;
            foliage.grassInclusionMaskRevision = std::max<u64>(foliage.grassInclusionMaskRevision + 1ull, 1ull);
        }

        std::vector<float>* inclusionMask = &foliageType.proceduralInclusionMask;
        const bool requiresDensityMap = normalizedType.proceduralSpawnMode == GrassSpawnMode::PaintedInclusion
            || normalizedType.proceduralSpawnMode == GrassSpawnMode::AutomaticWithInclusionAndExclusion;
        if (requiresDensityMap && inclusionMask->empty())
        {
            const u32 densityRes = std::max(foliageType.proceduralDensityMapResolution, 1u);
            inclusionMask->assign(static_cast<usize>(densityRes) * densityRes, 1.0f);
            foliageType.proceduralInclusionMaskDirty = true;
            foliage.grassInclusionMaskRevision = std::max<u64>(foliage.grassInclusionMaskRevision + 1ull, 1ull);
        }
        const bool hasDensityMap = !inclusionMask->empty();
        static const std::vector<float> kEmptyDensityMap{};
        const auto& densityMap = hasDensityMap ? *inclusionMask : kEmptyDensityMap;

        const f32 tileSize = normalizedType.proceduralCellSize;
        const f32 cullDist = normalizedType.proceduralCullDistance;
        const f32 unloadDist = cullDist + normalizedType.proceduralChunkUnloadHysteresis;
        const f32 cullDistSquared = cullDist * cullDist;
        const f32 unloadDistSquared = unloadDist * unloadDist;
        const f32 generationDist = cullDist
            + std::max(normalizedType.proceduralGenerationRadiusExtra, normalizedType.proceduralChunkUnloadHysteresis);

        const i32 camTileX = static_cast<i32>(std::floor(localCameraPosition.x / tileSize));
        const i32 camTileZ = static_cast<i32>(std::floor(localCameraPosition.z / tileSize));

        const i32 tileRadius = static_cast<i32>(std::ceil(generationDist / tileSize));
        const f32 generationDistSquared = generationDist * generationDist;
        bool touchedTileThisFrame = false;
        bool anyTileVisibleThisFrame = false;

        auto& tiles = foliage.proceduralTiles[typeIdx];
        ProceduralGrassGpuTypeState& gpuTypeState = foliage.proceduralGpuTypes[typeIdx];
        ProceduralGrassRenderGroupCache& renderGroupCache = foliage.proceduralRenderGroupCaches[typeIdx];

        const u64 settingsHash = BuildProceduralGrassGenerationSettingsHash(normalizedType);
        const auto settingsHashIt = foliage.proceduralGrassTypeSettingsHash.find(typeIdx);
        if (settingsHashIt == foliage.proceduralGrassTypeSettingsHash.end()
            || settingsHashIt->second != settingsHash)
        {
            foliage.proceduralGrassTypeSettingsHash[typeIdx] = settingsHash;
            MarkAllProceduralGrassTilesDirty(tiles);
        }

        const i32 maxTileX = static_cast<i32>(std::ceil(terrain.width / tileSize));
        const i32 maxTileZ = static_cast<i32>(std::ceil(terrain.length / tileSize));

        for (i32 dz = -tileRadius; dz <= tileRadius; ++dz)
        {
            for (i32 dx = -tileRadius; dx <= tileRadius; ++dx)
            {
                const i32 tx = camTileX + dx;
                const i32 tz = camTileZ + dz;

                if (tx < 0 || tx >= maxTileX || tz < 0 || tz >= maxTileZ)
                {
                    continue;
                }

                const f32 tileCenterX = (static_cast<f32>(tx) + 0.5f) * tileSize;
                const f32 tileCenterZ = (static_cast<f32>(tz) + 0.5f) * tileSize;

                const f32 dxCam = tileCenterX - localCameraPosition.x;
                const f32 dzCam = tileCenterZ - localCameraPosition.z;
                const f32 distSq = dxCam * dxCam + dzCam * dzCam;

                if (distSq > generationDistSquared)
                {
                    continue;
                }

                ProceduralGrassTileKey key{ glm::ivec2(tx, tz) };

                auto it = tiles.find(key);
                if (it == tiles.end())
                {
                    ProceduralGrassTile newTile;
                    newTile.coord = key.coord;
                    newTile.dirty = true;
                    newTile.visible = true;
                    newTile.tileRevision = 1ull;
                    newTile.lastTouchedFrame = updateFrame;
                    tiles[key] = std::move(newTile);
                    it = tiles.find(key);
                }

                auto& tile = it->second;
                tile.lastTouchedFrame = updateFrame;
                touchedTileThisFrame = true;

                if (useGpuGeneration)
                {
                    tile.visible = true;
                    anyTileVisibleThisFrame = true;
                }
                else if (hasFrustum)
                {
                    AABB tileBounds;
                    tileBounds.min = Vec3(terrainOriginX + static_cast<f32>(tx) * tileSize, normalizedType.minHeight, terrainOriginZ + static_cast<f32>(tz) * tileSize);
                    tileBounds.max = Vec3(terrainOriginX + static_cast<f32>(tx + 1) * tileSize, normalizedType.maxHeight, terrainOriginZ + static_cast<f32>(tz + 1) * tileSize);

                    bool inside = true;
                    for (int p = 0; p < 6; ++p)
                    {
                        const f32 px = localFrustumPlanes[p][0] > 0.0f ? tileBounds.max.x : tileBounds.min.x;
                        const f32 py = localFrustumPlanes[p][1] > 0.0f ? tileBounds.max.y : tileBounds.min.y;
                        const f32 pz = localFrustumPlanes[p][2] > 0.0f ? tileBounds.max.z : tileBounds.min.z;
                        const f32 d = localFrustumPlanes[p][0] * px
                            + localFrustumPlanes[p][1] * py
                            + localFrustumPlanes[p][2] * pz
                            + localFrustumPlanes[p][3];
                        if (d < 0.0f)
                        {
                            inside = false;
                            break;
                        }
                    }
                    tile.visible = inside;
                    if (inside)
                    {
                        anyTileVisibleThisFrame = true;
                    }
                }
                else
                {
                    tile.visible = true;
                    anyTileVisibleThisFrame = true;
                }
            }
        }

        // Defensive fallback: if frustum classification rejected every touched tile,
        // keep touched tiles visible instead of blanking the entire procedural type.
        if (hasFrustum && touchedTileThisFrame && !anyTileVisibleThisFrame)
        {
            for (auto& [tileKey, tile] : tiles)
            {
                (void)tileKey;
                if (tile.lastTouchedFrame == updateFrame)
                {
                    tile.visible = true;
                }
            }
        }

        for (auto it = tiles.begin(); it != tiles.end(); )
        {
            if (it->second.lastTouchedFrame != updateFrame)
            {
                it = tiles.erase(it);
            }
            else
            {
                ++it;
            }
        }

        if (useGpuGeneration)
        {
            gpuTypeState.dispatchChunks.clear();
            gpuTypeState.renderChunks.clear();
            gpuTypeState.lodChunkCounts.assign(normalizedType.lodLevels.size(), 0u);
            gpuTypeState.visibleChunkCount = 0u;
            gpuTypeState.frustumCulledChunkCount = 0u;
            gpuTypeState.distanceCulledChunkCount = 0u;
            gpuTypeState.activeChunkCount = 0u;
            gpuTypeState.activatedChunkCount = 0u;
            gpuTypeState.deactivatedChunkCount = 0u;
            gpuTypeState.totalReservedInstanceBudget = 0u;
            gpuTypeState.activeIndirectDrawCount = 0u;

            u32 dirtyTileCount = 0u;
            for (const auto& [tileKey, tile] : tiles)
            {
                (void)tileKey;
                if (tile.dirty)
                {
                    ++dirtyTileCount;
                }
            }

            const u32 cellsPerChunk = std::max(normalizedType.cellsPerRenderChunk, 1u);
            const f32 chunkSize = tileSize * static_cast<f32>(cellsPerChunk);
            const u32 globalCandidatesPerAxis = ComputeProceduralGrassCandidatesPerAxis(normalizedType);
            std::unordered_map<ProceduralGrassChunkKey, usize, ProceduralGrassChunkKeyHasher> chunkLookup{};
            chunkLookup.reserve(tiles.size());
            gpuTypeState.renderChunks.reserve(tiles.size());
            std::unordered_set<ProceduralGrassChunkKey, ProceduralGrassChunkKeyHasher> touchedChunkKeys{};
            touchedChunkKeys.reserve(tiles.size());

            for (const auto& [tileKey, tile] : tiles)
            {
                (void)tileKey;

                if (!tile.visible)
                {
                    continue;
                }

                ProceduralGrassChunkKey chunkKey{};
                chunkKey.x = tile.coord.x / static_cast<i32>(cellsPerChunk);
                chunkKey.z = tile.coord.y / static_cast<i32>(cellsPerChunk);

                const auto chunkIt = chunkLookup.find(chunkKey);
                if (chunkIt == chunkLookup.end())
                {
                    ProceduralGrassRenderChunk newChunk{};
                    newChunk.key = chunkKey;
                    newChunk.visibleCellCount = 1u;
                    gpuTypeState.renderChunks.push_back(newChunk);
                    chunkLookup.emplace(chunkKey, gpuTypeState.renderChunks.size() - 1u);
                    touchedChunkKeys.insert(chunkKey);
                }
                else
                {
                    ++gpuTypeState.renderChunks[chunkIt->second].visibleCellCount;
                    touchedChunkKeys.insert(chunkKey);
                }
            }

            for (auto stateIt = gpuTypeState.chunkActiveStates.begin();
                 stateIt != gpuTypeState.chunkActiveStates.end(); )
            {
                if (touchedChunkKeys.find(stateIt->first) == touchedChunkKeys.end())
                {
                    if (stateIt->second)
                    {
                        ++gpuTypeState.deactivatedChunkCount;
                    }
                    stateIt = gpuTypeState.chunkActiveStates.erase(stateIt);
                    continue;
                }
                ++stateIt;
            }

            std::vector<usize> visibleChunkIndices{};
            visibleChunkIndices.reserve(gpuTypeState.renderChunks.size());
            for (usize chunkIndex = 0u; chunkIndex < gpuTypeState.renderChunks.size(); ++chunkIndex)
            {
                ProceduralGrassRenderChunk& chunk = gpuTypeState.renderChunks[chunkIndex];

                const f32 localMinX = static_cast<f32>(chunk.key.x) * chunkSize;
                const f32 localMinZ = static_cast<f32>(chunk.key.z) * chunkSize;
                const f32 localMaxX = std::min(localMinX + chunkSize, terrain.width);
                const f32 localMaxZ = std::min(localMinZ + chunkSize, terrain.length);

                AABB localBounds{};
                localBounds.min = Vec3(localMinX, normalizedType.minHeight, localMinZ);
                localBounds.max = Vec3(localMaxX, normalizedType.maxHeight, localMaxZ);
                chunk.worldBounds = TransformBoundsToWorld(localBounds, terrainWorldMatrix);
                AABB expandedLocalBounds = localBounds;
                const f32 boundsPadding = normalizedType.proceduralChunkBoundsPadding;
                expandedLocalBounds.min.x -= boundsPadding;
                expandedLocalBounds.min.z -= boundsPadding;
                expandedLocalBounds.max.x += boundsPadding;
                expandedLocalBounds.max.z += boundsPadding;
                expandedLocalBounds.min.y -= boundsPadding;
                expandedLocalBounds.max.y += boundsPadding;
                chunk.expandedWorldBounds = TransformBoundsToWorld(expandedLocalBounds, terrainWorldMatrix);

                const f32 distanceSquaredToChunk = DistanceSquaredPointToAabbXZ(localCameraPosition, expandedLocalBounds);
                chunk.distanceToCamera = std::sqrt(distanceSquaredToChunk);

                const auto activeIt = gpuTypeState.chunkActiveStates.find(chunk.key);
                const bool wasActive = activeIt != gpuTypeState.chunkActiveStates.end() && activeIt->second;
                const bool withinLoadDistance = distanceSquaredToChunk <= cullDistSquared;
                const bool withinUnloadDistance = distanceSquaredToChunk <= unloadDistSquared;
                chunk.active = wasActive ? withinUnloadDistance : withinLoadDistance;
                chunk.toggledActiveThisFrame = !wasActive && chunk.active;
                chunk.toggledInactiveThisFrame = wasActive && !chunk.active;
                if (chunk.toggledActiveThisFrame)
                {
                    ++gpuTypeState.activatedChunkCount;
                }
                if (chunk.toggledInactiveThisFrame)
                {
                    ++gpuTypeState.deactivatedChunkCount;
                }
                gpuTypeState.chunkActiveStates[chunk.key] = chunk.active;

                if (!chunk.active)
                {
                    ++gpuTypeState.distanceCulledChunkCount;
                    continue;
                }
                ++gpuTypeState.activeChunkCount;

                chunk.insideFrustum = true;
                if (hasFrustum && normalizedType.enableChunkFrustumCulling)
                {
                    for (int planeIndex = 0; planeIndex < 6; ++planeIndex)
                    {
                        const f32 px = frustumPlanes[planeIndex][0] > 0.0f ? chunk.expandedWorldBounds.max.x : chunk.expandedWorldBounds.min.x;
                        const f32 py = frustumPlanes[planeIndex][1] > 0.0f ? chunk.expandedWorldBounds.max.y : chunk.expandedWorldBounds.min.y;
                        const f32 pz = frustumPlanes[planeIndex][2] > 0.0f ? chunk.expandedWorldBounds.max.z : chunk.expandedWorldBounds.min.z;
                        const f32 planeDistance =
                            frustumPlanes[planeIndex][0] * px
                            + frustumPlanes[planeIndex][1] * py
                            + frustumPlanes[planeIndex][2] * pz
                            + frustumPlanes[planeIndex][3];
                        if (planeDistance < 0.0f)
                        {
                            chunk.insideFrustum = false;
                            break;
                        }
                    }
                }
                if (!chunk.insideFrustum)
                {
                    ++gpuTypeState.frustumCulledChunkCount;
                    continue;
                }

                const f32 lodDistance = normalizedType.enableChunkLOD
                    ? chunk.distanceToCamera
                    : 0.0f;
                chunk.selectedLOD = SelectProceduralGrassChunkLOD(normalizedType, lodDistance);
                if (chunk.selectedLOD < 0)
                {
                    continue;
                }

                const usize selectedLodIndex = static_cast<usize>(chunk.selectedLOD);
                if (selectedLodIndex >= normalizedType.lodLevels.size())
                {
                    continue;
                }

                const u32 candidatesPerAxis = globalCandidatesPerAxis;
                const u32 candidatesPerCell = candidatesPerAxis * candidatesPerAxis;
                chunk.candidateCount = chunk.visibleCellCount * candidatesPerCell;
                chunk.generatedInstanceBudget = std::max(chunk.candidateCount, 1u);
                chunk.visible = true;
                visibleChunkIndices.push_back(chunkIndex);
            }

            std::sort(
                visibleChunkIndices.begin(),
                visibleChunkIndices.end(),
                [&gpuTypeState](usize lhs, usize rhs)
                {
                    return gpuTypeState.renderChunks[lhs].distanceToCamera < gpuTypeState.renderChunks[rhs].distanceToCamera;
                });

            gpuTypeState.dispatchChunks.reserve(visibleChunkIndices.size());
            u64 dispatchHash = 0xcbf29ce484222325ull;
            for (usize chunkIndex : visibleChunkIndices)
            {
                ProceduralGrassRenderChunk& chunk = gpuTypeState.renderChunks[chunkIndex];
                if (chunk.selectedLOD < 0)
                {
                    continue;
                }

                const usize selectedLodIndex = static_cast<usize>(chunk.selectedLOD);
                if (selectedLodIndex >= normalizedType.lodLevels.size())
                {
                    continue;
                }

                u32 remainingInstanceBudget = 0u;
                if (gpuTypeState.totalReservedInstanceBudget < normalizedType.maxTotalGpuGrassInstances)
                {
                    remainingInstanceBudget = normalizedType.maxTotalGpuGrassInstances - gpuTypeState.totalReservedInstanceBudget;
                }

                const u32 reservedBudget = std::min(chunk.generatedInstanceBudget, remainingInstanceBudget);
                if (reservedBudget == 0u)
                {
                    candidateBudgetExceeded = true;
                    chunk.visible = false;
                    continue;
                }
                if (reservedBudget < chunk.generatedInstanceBudget)
                {
                    candidateBudgetExceeded = true;
                }

                chunk.generatedInstanceBudget = reservedBudget;

                ProceduralGrassChunkDispatchGPU dispatchChunk{};
                dispatchChunk.chunkX = chunk.key.x;
                dispatchChunk.chunkZ = chunk.key.z;
                dispatchChunk.grassTypeIndex = typeIdx;
                dispatchChunk.lodIndex = static_cast<u32>(chunk.selectedLOD);
                dispatchChunk.cellsPerChunk = cellsPerChunk;
                dispatchChunk.candidatesPerAxis = globalCandidatesPerAxis;
                dispatchChunk.densityMultiplier = std::clamp(
                    normalizedType.lodLevels[selectedLodIndex].densityMultiplier,
                    0.0f,
                    1.0f);
                dispatchChunk.jitterMultiplier = 1.0f;
                dispatchChunk.minScale = std::max(normalizedType.lodLevels[selectedLodIndex].minScale, 0.0f);
                dispatchChunk.maxScale = std::max(
                    normalizedType.lodLevels[selectedLodIndex].maxScale,
                    dispatchChunk.minScale);
                dispatchChunk.maxInstancesForChunk = reservedBudget;
                dispatchChunk.chunkInstanceBaseOffset = gpuTypeState.totalReservedInstanceBudget;
                gpuTypeState.dispatchChunks.push_back(dispatchChunk);

                gpuTypeState.totalReservedInstanceBudget += reservedBudget;
                ++gpuTypeState.visibleChunkCount;
                ++gpuTypeState.activeIndirectDrawCount;
                if (static_cast<usize>(chunk.selectedLOD) < gpuTypeState.lodChunkCounts.size())
                {
                    ++gpuTypeState.lodChunkCounts[static_cast<usize>(chunk.selectedLOD)];
                }

                HashAppendBytesLocal(dispatchHash, &dispatchChunk, sizeof(dispatchChunk));
            }

            if (gpuTypeState.dispatchHash != dispatchHash)
            {
                gpuTypeState.dispatchHash = dispatchHash;
                gpuTypeState.dispatchRevision = std::max<u64>(gpuTypeState.dispatchRevision + 1ull, 1ull);
            }
            gpuTypeState.inclusionMaskTextureRevision = foliage.grassInclusionMaskRevision;
            gpuTypeState.exclusionMaskTextureRevision = foliage.grassExclusionMaskRevision;

            foliage.proceduralGrassStats.activeTiles += static_cast<u32>(tiles.size());
            foliage.proceduralGrassStats.visibleTiles += gpuTypeState.visibleChunkCount;
            foliage.proceduralGrassStats.dirtyTiles += dirtyTileCount;

            continue;
        }

        if (generationBudget > 0u)
        {
            for (auto& [tileKey, tile] : tiles)
            {
                (void)tileKey;
                if (!tile.visible || !tile.dirty || generationBudget == 0u)
                {
                    continue;
                }

                const ProceduralGrassQueuedResultKey queuedKey = BuildQueuedResultKey(typeIdx, tile.coord);
                if (foliage.proceduralQueuedResultSet.find(queuedKey) != foliage.proceduralQueuedResultSet.end())
                {
                    continue;
                }
                if (foliage.proceduralInFlightSet.find(queuedKey) != foliage.proceduralInFlightSet.end())
                {
                    continue;
                }

                auto work = std::make_unique<GrassTileGenerationWorkItem>();
                work->job.terrain = terrainHandle;
                work->job.grassType = typeIdx;
                work->job.tileCoord = tile.coord;
                work->job.tileRevision = tile.tileRevision;
                work->terrainSnapshot = &terrainSnapshot;
                work->foliageType = normalizedType;
                work->densityMap = densityMap;

                foliage.proceduralInFlightSet.insert(queuedKey);
                frameJobs.push_back(std::move(work));
                --generationBudget;
            }
        }

        u64 visibleTileHash = 0xcbf29ce484222325ull;
        u64 lodSelectionHash = 0xcbf29ce484222325ull;
        u32 visibleTileCount = 0u;
        const f32 lodTileSize = std::max(normalizedType.proceduralCellSize, 0.1f);
        for (const auto& [visibleKey, tile] : tiles)
        {
            if (!tile.visible)
            {
                continue;
            }

            u64 tileHash = 0xcbf29ce484222325ull;
            tileHash = HashCombineLocal(tileHash, static_cast<u64>(static_cast<u32>(visibleKey.coord.x)));
            tileHash = HashCombineLocal(tileHash, static_cast<u64>(static_cast<u32>(visibleKey.coord.y)));
            tileHash = HashCombineLocal(tileHash, tile.uploadRevision);
            visibleTileHash ^= tileHash;

            const f32 tileCenterX = (static_cast<f32>(visibleKey.coord.x) + 0.5f) * lodTileSize;
            const f32 tileCenterZ = (static_cast<f32>(visibleKey.coord.y) + 0.5f) * lodTileSize;
            const Vec3 tileCenter(tileCenterX, localCameraPosition.y, tileCenterZ);
            const f32 lodDistance = normalizedType.enableChunkLOD
                ? tileCenter.Distance(localCameraPosition)
                : 0.0f;
            const int selectedLod = SelectProceduralGrassChunkLOD(normalizedType, lodDistance);
            lodSelectionHash ^= HashCombineLocal(
                tileHash,
                static_cast<u64>(selectedLod >= 0 ? (selectedLod + 1) : 0));
            ++visibleTileCount;
        }
        visibleTileHash = HashCombineLocal(visibleTileHash, static_cast<u64>(visibleTileCount));
        lodSelectionHash = HashCombineLocal(lodSelectionHash, static_cast<u64>(visibleTileCount));

        const u64 renderStateHash = BuildProceduralGrassRenderStateHash(normalizedType, typeIdx);
        if (renderGroupCache.dirty
            || renderGroupCache.visibleTileHash != visibleTileHash
            || renderGroupCache.lodSelectionHash != lodSelectionHash
            || renderGroupCache.renderStateHash != renderStateHash)
        {
            renderGroupCache.visibleTileHash = visibleTileHash;
            renderGroupCache.lodSelectionHash = lodSelectionHash;
            renderGroupCache.renderStateHash = renderStateHash;
            renderGroupCache.dirty = true;
            RebuildProceduralGrassRenderGroups(foliage, typeIdx, localCameraPosition);
        }

        foliage.proceduralGrassStats.activeTiles += static_cast<u32>(tiles.size());
        for (const auto& [_, tile] : tiles)
        {
            if (tile.visible)
            {
                foliage.proceduralGrassStats.visibleTiles++;
            }
            if (tile.dirty)
            {
                foliage.proceduralGrassStats.dirtyTiles++;
            }
            foliage.proceduralGrassStats.generatedInstances += tile.instanceCount;
        }
        foliage.proceduralGrassStats.renderGroups += static_cast<u32>(renderGroupCache.orderedKeys.size());
    }

    if (!useGpuGeneration && !frameJobs.empty())
    {
        if (jobSystem != nullptr)
        {
            Genesis::Jobs::JobCounter counter(static_cast<i32>(frameJobs.size()));
            for (const auto& job : frameJobs)
            {
                jobSystem->Submit(
                    &ProceduralGrassTileGenerationJobFunction,
                    static_cast<void*>(job.get()),
                    &counter);
            }
            jobSystem->WaitForCounter(&counter);
        }
        else
        {
            for (const auto& job : frameJobs)
            {
                ProceduralGrassTileGenerationJobFunction(static_cast<void*>(job.get()));
            }
        }

        for (auto& job : frameJobs)
        {
            const ProceduralGrassQueuedResultKey key = BuildQueuedResultKey(
                job->job.grassType,
                job->job.tileCoord);
            foliage.proceduralInFlightSet.erase(key);
            QueueProceduralGrassResult(foliage, std::move(job->result));
        }
    }

    const auto endTime = std::chrono::high_resolution_clock::now();
    foliage.proceduralGrassStats.generationCpuMs = std::chrono::duration<f32, std::milli>(endTime - startTime).count();
    foliage.proceduralGrassStats.instanceBufferUploads = appliedTileUploads;
    foliage.stats.proceduralGrassDispatchCount = 0u;
    foliage.stats.proceduralGrassComputeDispatchCount = 0u;
    foliage.stats.proceduralGrassCandidateCount = 0u;
    foliage.stats.proceduralGrassAcceptedCount = 0u;
    foliage.stats.proceduralGrassDroppedInstances = 0u;
    foliage.stats.proceduralGrassDroppedInstancesPerChunk.clear();
    foliage.stats.proceduralGrassGpuInstanceCapacity = 0u;
    foliage.stats.proceduralGrassMaxCandidateCapacity = std::max(foliage.maxGrassCandidatesPerFrame, 1u);
    foliage.stats.proceduralGrassCandidateRenderChunks = 0u;
    foliage.stats.proceduralGrassVisibleRenderChunks = 0u;
    foliage.stats.proceduralGrassFrustumCulledChunks = 0u;
    foliage.stats.proceduralGrassDistanceCulledChunks = 0u;
    foliage.stats.proceduralGrassActiveRenderChunks = 0u;
    foliage.stats.proceduralGrassChunkActivatedCount = 0u;
    foliage.stats.proceduralGrassChunkDeactivatedCount = 0u;
    foliage.stats.proceduralGrassTotalGpuReservedInstanceBudget = 0u;
    foliage.stats.proceduralGrassMaxTotalGpuGrassInstances = 0u;
    foliage.stats.proceduralGrassActiveIndirectDrawCount = 0u;
    foliage.stats.proceduralGrassLodChunkCounts.clear();
    foliage.stats.proceduralGrassIndirectInstanceCount = 0u;
    foliage.stats.proceduralGrassBufferOverflowFlag = 0u;
    foliage.stats.proceduralGrassCounterOverflowFlag = candidateBudgetExceeded ? 1u : 0u;
    if (useGpuGeneration)
    {
        for (const auto& [typeIndex, gpuTypeState] : foliage.proceduralGpuTypes)
        {
            if (typeIndex < foliage.foliageTypes.size())
            {
                foliage.stats.proceduralGrassMaxTotalGpuGrassInstances += foliage.foliageTypes[typeIndex].maxTotalGpuGrassInstances;
            }
            foliage.stats.proceduralGrassDispatchCount += static_cast<u32>(gpuTypeState.dispatchChunks.size());
            foliage.stats.proceduralGrassCandidateRenderChunks += static_cast<u32>(gpuTypeState.renderChunks.size());
            foliage.stats.proceduralGrassVisibleRenderChunks += gpuTypeState.visibleChunkCount;
            foliage.stats.proceduralGrassFrustumCulledChunks += gpuTypeState.frustumCulledChunkCount;
            foliage.stats.proceduralGrassDistanceCulledChunks += gpuTypeState.distanceCulledChunkCount;
            foliage.stats.proceduralGrassActiveRenderChunks += gpuTypeState.activeChunkCount;
            foliage.stats.proceduralGrassChunkActivatedCount += gpuTypeState.activatedChunkCount;
            foliage.stats.proceduralGrassChunkDeactivatedCount += gpuTypeState.deactivatedChunkCount;
            foliage.stats.proceduralGrassTotalGpuReservedInstanceBudget += gpuTypeState.totalReservedInstanceBudget;
            foliage.stats.proceduralGrassActiveIndirectDrawCount += gpuTypeState.activeIndirectDrawCount;
            if (foliage.stats.proceduralGrassLodChunkCounts.size() < gpuTypeState.lodChunkCounts.size())
            {
                foliage.stats.proceduralGrassLodChunkCounts.resize(gpuTypeState.lodChunkCounts.size(), 0u);
            }
            for (usize lodIndex = 0u; lodIndex < gpuTypeState.lodChunkCounts.size(); ++lodIndex)
            {
                foliage.stats.proceduralGrassLodChunkCounts[lodIndex] += gpuTypeState.lodChunkCounts[lodIndex];
            }
        }
        foliage.stats.proceduralGrassComputeDispatchCount = foliage.stats.proceduralGrassDispatchCount;
    }

    foliage.stats.proceduralActiveTiles = foliage.proceduralGrassStats.activeTiles;
    foliage.stats.proceduralVisibleTiles = foliage.proceduralGrassStats.visibleTiles;
    foliage.stats.proceduralDirtyTiles = foliage.proceduralGrassStats.dirtyTiles;
    foliage.stats.proceduralGrassCandidateCount = foliage.proceduralGrassStats.candidateCount;
    foliage.stats.proceduralGeneratedInstances = foliage.proceduralGrassStats.generatedInstances;
    foliage.stats.proceduralRenderGroups = foliage.proceduralGrassStats.renderGroups;
    foliage.stats.proceduralDrawCalls = foliage.proceduralGrassStats.drawCalls;
    foliage.stats.proceduralInstancedDrawCalls = foliage.proceduralGrassStats.instancedDrawCalls;
    foliage.stats.proceduralSubmittedInstances = foliage.proceduralGrassStats.submittedInstances;
    foliage.stats.proceduralInstanceBufferUploads = foliage.proceduralGrassStats.instanceBufferUploads;
    foliage.stats.proceduralUploadBytes = foliage.proceduralGrassStats.uploadedBytes;
    foliage.stats.proceduralAverageInstancesPerDraw = foliage.proceduralGrassStats.averageInstancesPerDraw;
    foliage.stats.proceduralGenerationCpuMs = foliage.proceduralGrassStats.generationCpuMs;
    foliage.stats.proceduralRenderSubmissionCpuMs = foliage.proceduralGrassStats.renderSubmissionCpuMs;
}

} // namespace Genesis::Scene


