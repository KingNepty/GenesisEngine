#include <Genesis/Scene/TerrainComponent.h>

#include <Genesis/Core/Math/Quat.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <unordered_set>

#include <tracy/Tracy.hpp>

namespace Genesis::Scene
{

namespace
{
constexpr f32 kGrassDefaultDensity = 0.5f;
constexpr i32 kTreeCellCoordOffset = 1 << 27;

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

} // namespace Genesis::Scene
