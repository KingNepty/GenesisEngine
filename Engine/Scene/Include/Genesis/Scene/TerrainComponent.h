#pragma once

/// @file TerrainComponent.h
/// @brief Heightmap-backed terrain authoring data stored on scene entities.

#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/AABB.h>
#include <Genesis/Core/Math/Frustum.h>
#include <Genesis/Core/Math/Mat4x4.h>
#include <Genesis/Asset/AssetHandle.h>
#include <Genesis/Asset/AssetID.h>
#include <Genesis/ECS/Entity.h>

#include <array>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstddef>
#include <deque>
#include <limits>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <glm/gtc/quaternion.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

namespace Genesis::Jobs
{
class JobSystem;
}

namespace Genesis::Scene
{

struct TerrainComponent;

using AssetHandle = Asset::AssetID;

static constexpr u32 kTerrainPaintLayersPerSplatMap = 4u;

void InitializeTerrainChunks(TerrainComponent& terrain);
void MarkChunksDirty(TerrainComponent& terrain, u32 minX, u32 minZ, u32 maxX, u32 maxZ);
void MarkAllChunksDirty(TerrainComponent& terrain);

enum class TerrainLayerType : u32
{
    ManualPaint = 0u,
    AutoPlacement = 1u
};

struct TerrainAutoLayerRule
{
    bool enabled = false;

    f32 minWorldHeight = -100000.0f;
    f32 maxWorldHeight = 100000.0f;
    f32 heightBlendRange = 10.0f;

    f32 minSlopeDegrees = 0.0f;
    f32 maxSlopeDegrees = 90.0f;
    f32 slopeBlendRange = 5.0f;

    f32 noiseScale = 0.0f;
    f32 noiseStrength = 0.0f;

    f32 weight = 1.0f;
};

enum class TerrainAutoPaintMode : u32
{
    AutomaticOnly = 0u,
    AutoPlusPaint = 1u,
    PaintOverridesAuto = 2u,
    AutoWithPaintExclusion = 3u
};

struct TerrainAutoLayerMaskValues
{
    f32 heightMask = 1.0f;
    f32 slopeMask = 1.0f;
    f32 noiseMask = 1.0f;
    f32 autoWeight = 0.0f;
};

struct TerrainAutoPlacementMaterialSlot
{
    std::string name = "Material";

    AssetHandle material = AssetHandle::Invalid();

    f32 minHeight = -100000.0f;
    f32 maxHeight = 100000.0f;
    f32 heightBlendRange = 20.0f;

    f32 minSlopeDegrees = 0.0f;
    f32 maxSlopeDegrees = 90.0f;
    f32 slopeBlendRange = 8.0f;

    f32 weight = 1.0f;
};

struct TerrainAutoPlacementLayer
{
    bool enabled = true;

    std::string name = "Auto Placement";

    std::vector<TerrainAutoPlacementMaterialSlot> slots{};

    f32 noiseScale = 0.02f;
    f32 noiseStrength = 0.2f;

    f32 globalBlendSoftness = 1.0f;

    bool normalizeSlotWeights = true;

    TerrainAutoPaintMode manualInteractionMode = TerrainAutoPaintMode::PaintOverridesAuto;
};

struct TerrainPaintLayer
{
    TerrainLayerType type = TerrainLayerType::ManualPaint;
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

    TerrainAutoLayerRule autoRule{};
    TerrainAutoPaintMode autoPaintMode = TerrainAutoPaintMode::PaintOverridesAuto;
    TerrainAutoPlacementLayer autoPlacement{};
};

using TerrainMaterialLayer = TerrainPaintLayer;

struct TerrainWeightmap
{
    u32 resolution = 512u;

    std::vector<glm::vec4> weights{};

    Asset::AssetHandleBase gpuTexture = Asset::AssetHandleBase::Invalid();

    bool dirty = true;
    bool dirtyRegionValid = false;
    u32 dirtyMinX = 0u;
    u32 dirtyMinZ = 0u;
    u32 dirtyMaxX = 0u;
    u32 dirtyMaxZ = 0u;
};

struct TerrainWeightDirtyRegion
{
    u32 x0 = 0u;
    u32 y0 = 0u;
    u32 x1 = 0u;
    u32 y1 = 0u;
};

struct TerrainEffectiveWeightStats
{
    bool autoPlacementRebuildPending = false;
    f32 autoPlacementRebuildTimeMs = 0.0f;
    u32 effectiveWeightDirtyRegions = 0u;
    u32 effectiveWeightPixelsUpdated = 0u;
    u32 effectiveWeightFullRebuildCount = 0u;
    u32 effectiveWeightPartialRebuildCount = 0u;
    u32 grassChunksDirtiedByWeightChange = 0u;
    bool autoPlacementWorkerBusy = false;
};

bool AddTerrainPaintLayer(TerrainComponent& terrain, const TerrainPaintLayer& layer);
bool AddTerrainAutoPlacementLayer(TerrainComponent& terrain, const TerrainAutoPlacementLayer& autoLayer);
bool RemoveTerrainPaintLayer(TerrainComponent& terrain, u32 layerIndex);
void MoveTerrainPaintLayer(TerrainComponent& terrain, u32 fromIndex, u32 toIndex);
void SelectTerrainPaintLayer(TerrainComponent& terrain, int layerIndex);
void InitializeDefaultTerrainAutoPlacementLayer(TerrainPaintLayer& layer);
void InitializeTerrainWeightmaps(TerrainComponent& terrain);
void MarkWeightmapRegionDirty(TerrainWeightmap& weightmap,
                              u32 minX,
                              u32 minZ,
                              u32 maxX,
                              u32 maxZ);
void ClearWeightmapDirtyRegion(TerrainWeightmap& weightmap);
void EnsureTerrainSplatMaps(TerrainComponent& terrain);
void InitializeTerrainSplatMap(TerrainComponent& terrain);
void NormalizeTerrainWeightPixel(TerrainComponent& terrain, glm::vec4& pixel);
void NormalizeSplatWeight(glm::vec4& weight);
void NormalizeAllSplatWeights(TerrainComponent& terrain);
void MarkTerrainAutoLayerWeightsDirty(TerrainComponent& terrain);
void MarkTerrainAutoLayerWeightsDirtyRegion(TerrainComponent& terrain, u32 minX, u32 minZ, u32 maxX, u32 maxZ);
void MarkTerrainEffectiveWeightsDirty(TerrainComponent& terrain);
void MarkTerrainEffectiveWeightsDirtyRegion(TerrainComponent& terrain, u32 minX, u32 minZ, u32 maxX, u32 maxZ);
void RegenerateTerrainEffectiveWeightmaps(TerrainComponent& terrain);
[[nodiscard]] const TerrainWeightmap* GetTerrainEffectiveWeightmap(const TerrainComponent& terrain, u32 weightmapIndex = 0u);
[[nodiscard]] TerrainAutoLayerMaskValues EvaluateTerrainAutoLayerMasksAtUv(const TerrainComponent& terrain,
                                                                            u32 layerIndex,
                                                                            f32 u,
                                                                            f32 v);
[[nodiscard]] TerrainAutoLayerMaskValues EvaluateTerrainAutoPlacementSlotMasksAtUv(const TerrainComponent& terrain,
                                                                                    u32 layerIndex,
                                                                                    u32 slotIndex,
                                                                                    f32 u,
                                                                                    f32 v);
[[nodiscard]] f32 SampleTerrainLayerWeight(const TerrainComponent& terrain,
                                           u32 layerIndex,
                                           f32 u,
                                           f32 v,
                                           bool useEffectiveWeights = true);
[[nodiscard]] bool IsTerrainRenderChannelUsed(const TerrainComponent& terrain, u32 channelIndex);
[[nodiscard]] Asset::AssetID ResolveTerrainRenderLayerMaterial(const TerrainComponent& terrain, u32 channelIndex);
[[nodiscard]] f32 ResolveTerrainRenderLayerTiling(const TerrainComponent& terrain, u32 channelIndex);
[[nodiscard]] Asset::AssetID ResolveTerrainBaseMaterial(const TerrainComponent& terrain);

enum class TerrainType : u32
{
    Static = 0,
    Infinite = 1,
    Voxel = 2,
    VoxelInfinite = 3,
};

enum class FoliagePlacementMode
{
    Paint,
    Erase,
    Single
};

enum class FoliageRenderType : u32
{
    Mesh,
    Grass,
    ProceduralGrass
};

[[nodiscard]] inline bool IsProceduralGrassRenderType(FoliageRenderType renderType)
{
    return renderType == FoliageRenderType::Grass
        || renderType == FoliageRenderType::ProceduralGrass;
}

enum class GrassLayerBlendMode : u32
{
    Any,
    All,
    WeightedSum
};

enum class GrassGenerationMode : u32
{
    CPU = 0u,
    GPUCompute = 1u,
};

enum class GrassSpawnMode : u32
{
    Automatic = 0u,
    PaintedInclusion = 1u,
    AutomaticWithExclusion = 2u,
    AutomaticWithInclusionAndExclusion = 3u
};

enum class GrassMaskPaintMode : u32
{
    Inclusion = 0u,
    Exclusion = 1u,
};

enum class GrassLayerMaskMode : u32
{
    Include = 0u,
    Exclude = 1u,
};

struct GrassLayerMask
{
    int layerIndex = -1;
    float minWeight = 0.25f;
    float influence = 1.0f;
    GrassLayerMaskMode mode = GrassLayerMaskMode::Include;
};

struct ProceduralGrassLODLevel
{
    std::string name = "LOD";
    float startDistance = 0.0f;
    AssetHandle mesh = AssetHandle::Invalid();
    AssetHandle material = AssetHandle::Invalid();
    std::vector<AssetHandle> materialSlots{};
    u32 candidatesPerAxis = 8u;
    float densityMultiplier = 1.0f;
    float jitterMultiplier = 1.0f;
    float minScale = 0.0f;
    float maxScale = 0.0f;
    u32 maxInstancesPerChunk = 4096u;
    bool enabled = true;
};

enum class FoliageSurfaceType : u8
{
    Terrain = 0,
    StaticMesh = 1,
};

struct FoliageTypeId
{
    u32 value = 0u;

    constexpr FoliageTypeId() = default;
    constexpr FoliageTypeId(u32 inValue)
        : value(inValue)
    {
    }

    [[nodiscard]] constexpr operator u32() const noexcept
    {
        return value;
    }
};

using TerrainHandle = ECS::Entity;
using ProceduralGrassTypeId = u32;

struct FoliageInstanceId
{
    u64 value = 0ull;

    constexpr FoliageInstanceId() = default;
    constexpr FoliageInstanceId(u64 inValue)
        : value(inValue)
    {
    }

    [[nodiscard]] constexpr operator u64() const noexcept
    {
        return value;
    }
};

struct FoliageType
{
    FoliageTypeId typeId{};

    std::string name = "Foliage";

    FoliageRenderType renderType = FoliageRenderType::Mesh;

    AssetHandle mesh;
    AssetHandle material; // Legacy slot-0 fallback for backward compatibility.
    std::vector<AssetHandle> materialSlots{};

    AssetHandle grassShader;

    bool enabled = true;
    bool castShadows = true;
    bool receiveShadows = true;
    bool selectable = false;
    bool enableCollisions = true;
    bool enableCollision = true;

    float density = 1.0f;

    float minScale = 0.8f;
    float maxScale = 1.2f;
    float minSpacing = 0.0f;

    bool randomYaw = true;

    bool alignToSurface = true;
    bool paintOnTerrain = true;
    bool paintOnStaticMeshes = true;

    float minSlope = 0.0f;
    float maxSlope = 45.0f;

    float minHeight = -100000.0f;
    float maxHeight = 100000.0f;

    float cullStartDistance = 500.0f;
    float cullEndDistance = 1500.0f;

    bool useLayerMask = false;
    int terrainLayerIndex = -1;
    float minLayerWeight = 0.5f;

    struct GrassFloatParameter
    {
        std::string name = "Float";
        float value = 0.0f;
    };

    struct GrassVectorParameter
    {
        std::string name = "Vector";
        glm::vec4 value = glm::vec4(0.0f);
    };

    struct GrassTextureParameter
    {
        std::string name = "Texture";
        AssetHandle texture = AssetHandle::Invalid();
    };

    std::vector<GrassFloatParameter> grassFloatParameters{};
    std::vector<GrassVectorParameter> grassVectorParameters{};
    std::vector<GrassTextureParameter> grassTextureParameters{};

    // Procedural grass fields (used when renderType == ProceduralGrass)
    GrassSpawnMode proceduralSpawnMode = GrassSpawnMode::AutomaticWithExclusion;
    float proceduralBaseDensity = 0.5f;
    AssetHandle proceduralInclusionMaskTexture = AssetHandle::Invalid();
    AssetHandle proceduralExclusionMaskTexture = AssetHandle::Invalid();
    uint32_t proceduralSeed = 12345;
    float proceduralCellSize = 8.0f;
    float proceduralCullDistance = 80.0f;
    float proceduralFadeDistance = 24.0f;
    float proceduralPatchScale = 0.05f;
    float proceduralPatchThreshold = 0.25f;
    uint32_t proceduralCandidatesPerAxis = 8;
    float proceduralJitterStrength = 0.35f;
    uint32_t cellsPerRenderChunk = 4u;
    bool enableChunkFrustumCulling = true;
    bool enableChunkLOD = true;
    float proceduralGenerationRadiusExtra = 16.0f;
    float proceduralChunkUnloadHysteresis = 12.0f;
    float proceduralChunkBoundsPadding = 2.0f;
    uint32_t maxTotalGpuGrassInstances = 250000u;
    float cellRandomOffsetStrength = 0.5f;
    float proceduralSurfaceOffset = 0.0f;
    float cellRotationRangeDegrees = 180.0f;
    float densityVariationScale = 0.035f;
    float densityVariationStrength = 0.35f;
    uint32_t proceduralDensityMapResolution = 512;
    GrassLayerBlendMode proceduralLayerBlendMode = GrassLayerBlendMode::WeightedSum;
    std::vector<ProceduralGrassLODLevel> lodLevels{};
    std::vector<GrassLayerMask> proceduralAllowedTerrainLayers{};
    std::vector<float> proceduralInclusionMask{};
    std::vector<float> proceduralExclusionMask{};
    bool proceduralInclusionMaskDirty = true;
    bool proceduralExclusionMaskDirty = true;
};

struct FoliageInstance
{
    FoliageInstanceId id{};

    FoliageTypeId typeId{};

    glm::vec3 position{};
    glm::quat rotation{};
    glm::vec3 scale{};

    glm::vec3 normal{};

    uint32_t foliageTypeIndex = 0;

    ECS::Entity sourceSurface = ECS::Entity::Invalid();
    FoliageSurfaceType sourceSurfaceType = FoliageSurfaceType::Terrain;
};

struct ProceduralGrassInstanceBufferHandle
{
    u32 index = kInvalidIndex;
    u32 generation = 0;

    [[nodiscard]] bool IsValid() const { return index != kInvalidIndex; }
    bool operator==(const ProceduralGrassInstanceBufferHandle&) const = default;
};

struct GrassInstanceGPU
{
    Mat4x4 transform{};
    float scaleVariation = 1.0f;
    float pad[3] = {};
};

struct ProceduralGrassChunkKey
{
    i32 x = 0;
    i32 z = 0;

    [[nodiscard]] bool operator==(const ProceduralGrassChunkKey& other) const = default;
};

struct ProceduralGrassChunkKeyHasher
{
    [[nodiscard]] size_t operator()(const ProceduralGrassChunkKey& key) const noexcept
    {
        size_t hash = 0xcbf29ce484222325ull;
        hash = (hash * 16777619ull) ^ static_cast<size_t>(static_cast<u32>(key.x));
        hash = (hash * 16777619ull) ^ static_cast<size_t>(static_cast<u32>(key.z));
        return hash;
    }
};

struct ProceduralGrassRenderChunk
{
    ProceduralGrassChunkKey key{};
    AABB worldBounds{};
    AABB expandedWorldBounds{};
    float distanceToCamera = 0.0f;
    int selectedLOD = -1;
    bool visible = false;
    bool active = false;
    bool toggledActiveThisFrame = false;
    bool toggledInactiveThisFrame = false;
    bool insideFrustum = false;
    u32 visibleCellCount = 0u;
    u32 candidateCount = 0u;
    u32 generatedInstanceBudget = 0u;
};

struct ProceduralGrassChunkDispatchGPU
{
    i32 chunkX = 0;
    i32 chunkZ = 0;
    u32 grassTypeIndex = 0u;
    u32 lodIndex = 0u;
    u32 cellsPerChunk = 0u;
    u32 candidatesPerAxis = 0u;
    f32 densityMultiplier = 1.0f;
    f32 jitterMultiplier = 1.0f;
    f32 minScale = 1.0f;
    f32 maxScale = 1.0f;
    u32 maxInstancesForChunk = 0u;
    u32 chunkInstanceBaseOffset = 0u;
};

struct GrassTypeGPU
{
    u32 seed = 0u;
    u32 candidatesPerAxis = 0u;
    u32 densityMapTextureIndex = kInvalidIndex;
    u32 terrainLayerMaskCount = 0u;

    f32 cellSize = 1.0f;
    f32 density = 1.0f;
    f32 cullDistance = 0.0f;
    f32 jitterStrength = 0.0f;

    f32 patchScale = 0.0f;
    f32 patchThreshold = 0.0f;
    f32 minScale = 1.0f;
    f32 maxScale = 1.0f;
    f32 minHeight = -1000.0f;

    f32 maxHeight = 1000.0f;
    f32 minSlope = 0.0f;
    f32 maxSlope = 90.0f;
    f32 padding0 = 0.0f;

    i32 terrainLayerIndices[4] = { -1, -1, -1, -1 };
    f32 terrainLayerMinWeights[4] = {};
    f32 terrainLayerInfluences[4] = {};
    u32 terrainLayerModes[4] = {};

    u32 layerBlendMode = 0u;
    u32 spawnMode = 0u;
    u32 inclusionMaskTextureIndex = kInvalidIndex;
    u32 exclusionMaskTextureIndex = kInvalidIndex;
    u32 alignToSurface = 1u;
    u32 randomYaw = 1u;
    f32 cellRandomOffsetStrength = 0.5f;
    f32 cellRotationRangeDegrees = 180.0f;
    f32 densityVariationScale = 0.035f;
    f32 densityVariationStrength = 0.35f;
};

struct GrassGenerationCounterGPU
{
    u32 instanceCount = 0u;
    u32 droppedCount = 0u;
};

struct ProceduralGrassGpuTypeState
{
    std::vector<ProceduralGrassChunkDispatchGPU> dispatchChunks{};
    std::vector<ProceduralGrassRenderChunk> renderChunks{};
    std::vector<u32> lodChunkCounts{};
    std::unordered_map<ProceduralGrassChunkKey, bool, ProceduralGrassChunkKeyHasher> chunkActiveStates{};
    u64 dispatchHash = 0ull;
    u64 dispatchRevision = 0ull;
    u64 lastSubmittedDispatchRevision = 0ull;
    u32 visibleChunkCount = 0u;
    u32 frustumCulledChunkCount = 0u;
    u32 distanceCulledChunkCount = 0u;
    u32 activeChunkCount = 0u;
    u32 activatedChunkCount = 0u;
    u32 deactivatedChunkCount = 0u;
    u32 totalReservedInstanceBudget = 0u;
    u32 activeIndirectDrawCount = 0u;
    Asset::AssetHandleBase inclusionMaskTexture = Asset::AssetHandleBase::Invalid();
    Asset::AssetHandleBase exclusionMaskTexture = Asset::AssetHandleBase::Invalid();
    u64 inclusionMaskTextureRevision = 0ull;
    u64 exclusionMaskTextureRevision = 0ull;
};

struct GrassTileGenerationJob
{
    TerrainHandle terrain = ECS::Entity::Invalid();
    ProceduralGrassTypeId grassType = 0u;
    glm::ivec2 tileCoord{};
    u64 tileRevision = 0ull;
};

struct GrassTileGenerationResult
{
    ProceduralGrassTypeId grassType = 0u;
    glm::ivec2 tileCoord{};
    u64 tileRevision = 0ull;
    std::vector<GrassInstanceGPU> instances{};
};

struct ProceduralGrassQueuedResultKey
{
    ProceduralGrassTypeId grassType = 0u;
    glm::ivec2 tileCoord{};

    [[nodiscard]] bool operator==(const ProceduralGrassQueuedResultKey& other) const
    {
        return grassType == other.grassType
            && tileCoord.x == other.tileCoord.x
            && tileCoord.y == other.tileCoord.y;
    }
};

struct ProceduralGrassQueuedResultKeyHasher
{
    [[nodiscard]] size_t operator()(const ProceduralGrassQueuedResultKey& key) const noexcept
    {
        size_t hash = 0xcbf29ce484222325ull;
        hash = (hash * 16777619ull) ^ static_cast<size_t>(key.grassType);
        hash = (hash * 16777619ull) ^ static_cast<size_t>(key.tileCoord.x);
        hash = (hash * 16777619ull) ^ static_cast<size_t>(key.tileCoord.y);
        return hash;
    }
};

struct ProceduralGrassTile
{
    glm::ivec2 coord{};
    AABB bounds{};

    std::vector<GrassInstanceGPU> instances{};
    std::vector<Mat4x4> instanceTransforms{};
    ProceduralGrassInstanceBufferHandle instanceBuffer{};

    uint32_t instanceCount = 0;
    u64 uploadRevision = 0ull;
    u64 lastSubmittedUploadRevision = 0ull;
    u32 lastSubmittedInstanceCapacity = 0u;
    u64 tileRevision = 1ull;
    u32 lastTouchedFrame = 0u;

    bool dirty = true;
    bool visible = false;
};

struct ProceduralGrassTileKey
{
    glm::ivec2 coord{};

    [[nodiscard]] bool operator==(const ProceduralGrassTileKey& other) const
    {
        return coord.x == other.coord.x && coord.y == other.coord.y;
    }
};

struct ProceduralGrassTileKeyHasher
{
    [[nodiscard]] size_t operator()(const ProceduralGrassTileKey& key) const noexcept
    {
        size_t h = 0xcbf29ce484222325ull;
        h = (h * 16777619ull) ^ static_cast<size_t>(key.coord.x);
        h = (h * 16777619ull) ^ static_cast<size_t>(key.coord.y);
        return h;
    }
};

struct ProceduralGrassStats
{
    u32 activeTiles = 0;
    u32 visibleTiles = 0;
    u32 dirtyTiles = 0;
    u32 candidateCount = 0;
    u32 generatedInstances = 0;
    u32 renderGroups = 0;
    u32 drawCalls = 0;
    u32 instancedDrawCalls = 0;
    u32 submittedInstances = 0;
    u32 instanceBufferUploads = 0;
    u64 uploadedBytes = 0ull;
    f32 averageInstancesPerDraw = 0.0f;
    f32 generationCpuMs = 0.0f;
    f32 renderSubmissionCpuMs = 0.0f;
};

struct ProceduralGrassRenderGroup
{
    AssetHandle mesh = AssetHandle::Invalid();
    AssetHandle material = AssetHandle::Invalid();
    std::vector<AssetHandle> materialSlots{};
    AssetHandle shader = AssetHandle::Invalid();

    u32 typeIndex = 0u;
    u32 lod = 0u;

    std::vector<GrassInstanceGPU> instances{};
    std::vector<Mat4x4> instanceTransforms{};
    ProceduralGrassInstanceBufferHandle instanceBuffer{};
    u64 groupKey = 0ull;
    u64 uploadRevision = 0ull;
    u64 lastSubmittedUploadRevision = 0ull;
    u32 instanceCount = 0u;
    u32 instanceCapacity = 0u;

    bool castShadows = true;
    bool receiveShadows = true;
    bool dirty = true;
};

struct ProceduralGrassRenderGroupKey
{
    AssetHandle mesh = AssetHandle::Invalid();
    std::vector<AssetHandle> materialSlots{};
    AssetHandle material = AssetHandle::Invalid();
    AssetHandle shader = AssetHandle::Invalid();
    u32 typeIndex = 0u;
    u32 lod = 0u;
    bool castShadows = true;
    bool receiveShadows = true;

    [[nodiscard]] bool operator==(const ProceduralGrassRenderGroupKey& other) const
    {
        return mesh == other.mesh
            && materialSlots == other.materialSlots
            && material == other.material
            && shader == other.shader
            && typeIndex == other.typeIndex
            && lod == other.lod
            && castShadows == other.castShadows
            && receiveShadows == other.receiveShadows;
    }
};

struct ProceduralGrassRenderGroupKeyHasher
{
    [[nodiscard]] size_t operator()(const ProceduralGrassRenderGroupKey& key) const noexcept
    {
        size_t hash = 0xcbf29ce484222325ull;
        hash = (hash * 16777619ull) ^ static_cast<size_t>(key.mesh.high);
        hash = (hash * 16777619ull) ^ static_cast<size_t>(key.mesh.low);
        hash = (hash * 16777619ull) ^ static_cast<size_t>(key.material.high);
        hash = (hash * 16777619ull) ^ static_cast<size_t>(key.material.low);
        hash = (hash * 16777619ull) ^ static_cast<size_t>(key.shader.high);
        hash = (hash * 16777619ull) ^ static_cast<size_t>(key.shader.low);
        hash = (hash * 16777619ull) ^ static_cast<size_t>(key.typeIndex);
        hash = (hash * 16777619ull) ^ static_cast<size_t>(key.lod);
        hash = (hash * 16777619ull) ^ static_cast<size_t>(key.castShadows ? 1u : 0u);
        hash = (hash * 16777619ull) ^ static_cast<size_t>(key.receiveShadows ? 1u : 0u);
        for (const AssetHandle materialSlot : key.materialSlots)
        {
            hash = (hash * 16777619ull) ^ static_cast<size_t>(materialSlot.high);
            hash = (hash * 16777619ull) ^ static_cast<size_t>(materialSlot.low);
        }
        return hash;
    }
};

struct ProceduralGrassRenderGroupCache
{
    u64 visibleTileHash = 0ull;
    u64 lodSelectionHash = 0ull;
    u64 renderStateHash = 0ull;
    bool dirty = true;
    std::unordered_map<ProceduralGrassRenderGroupKey,
                       ProceduralGrassRenderGroup,
                       ProceduralGrassRenderGroupKeyHasher> groups{};
    std::vector<ProceduralGrassRenderGroupKey> orderedKeys{};
};

struct FoliageTypeRuntime
{
    u32 typeId = 0u;

    AssetHandle mesh = AssetHandle::Invalid();
    AssetHandle material = AssetHandle::Invalid();
    AssetHandle shader = AssetHandle::Invalid();

    FoliageRenderType renderType = FoliageRenderType::Mesh;

    bool enabled = true;
    bool castShadows = false;
    bool enableCollision = false;
    bool selectable = false;

    float cullStartDistance = 40.0f;
    float cullEndDistance = 120.0f;
};

struct FoliageClusterKey
{
    i32 x = 0;
    i32 y = 0;
    i32 z = 0;

    [[nodiscard]] bool operator==(const FoliageClusterKey& other) const = default;
};

struct FoliageClusterKeyHasher
{
    [[nodiscard]] size_t operator()(const FoliageClusterKey& key) const noexcept
    {
        const u64 packedX = static_cast<u64>(static_cast<u32>(key.x));
        const u64 packedY = static_cast<u64>(static_cast<u32>(key.y));
        const u64 packedZ = static_cast<u64>(static_cast<u32>(key.z));
        return static_cast<size_t>(
            (packedX * 73856093ull)
            ^ (packedY * 19349663ull)
            ^ (packedZ * 83492791ull));
    }
};

using FoliageCellKey = FoliageClusterKey;
using FoliageCellKeyHasher = FoliageClusterKeyHasher;

struct FoliageCellBatchKey
{
    u32 foliageTypeIndex = 0u;
    AssetHandle mesh = AssetHandle::Invalid();
    std::vector<AssetHandle> materialSlots{};
    AssetHandle material = AssetHandle::Invalid();
    AssetHandle shader = AssetHandle::Invalid();
    FoliageRenderType renderType = FoliageRenderType::Mesh;
    bool castShadows = true;
    bool receiveShadows = true;

    [[nodiscard]] bool operator==(const FoliageCellBatchKey& other) const
    {
        return foliageTypeIndex == other.foliageTypeIndex
            && mesh == other.mesh
            && materialSlots == other.materialSlots
            && material == other.material
            && shader == other.shader
            && renderType == other.renderType
            && castShadows == other.castShadows
            && receiveShadows == other.receiveShadows;
    }
};

struct FoliageCellBatchKeyHasher
{
    [[nodiscard]] size_t operator()(const FoliageCellBatchKey& key) const noexcept
    {
        size_t hash = static_cast<size_t>(key.foliageTypeIndex);
        hash = (hash * 16777619ull) ^ static_cast<size_t>(key.mesh.high);
        hash = (hash * 16777619ull) ^ static_cast<size_t>(key.mesh.low);
        hash = (hash * 16777619ull) ^ static_cast<size_t>(key.material.high);
        hash = (hash * 16777619ull) ^ static_cast<size_t>(key.material.low);
        hash = (hash * 16777619ull) ^ static_cast<size_t>(key.shader.high);
        hash = (hash * 16777619ull) ^ static_cast<size_t>(key.shader.low);
        hash = (hash * 16777619ull) ^ static_cast<size_t>(key.renderType);
        hash = (hash * 16777619ull) ^ static_cast<size_t>(key.castShadows ? 1u : 0u);
        hash = (hash * 16777619ull) ^ static_cast<size_t>(key.receiveShadows ? 1u : 0u);
        for (const AssetHandle materialSlot : key.materialSlots)
        {
            hash = (hash * 16777619ull) ^ static_cast<size_t>(materialSlot.high);
            hash = (hash * 16777619ull) ^ static_cast<size_t>(materialSlot.low);
        }

        return hash;
    }
};

struct FoliageCellBatch
{
    static constexpr u32 MaxGrassFloatParameters = 8u;
    static constexpr u32 MaxGrassVectorParameters = 8u;
    static constexpr u32 MaxGrassTextureParameters = 8u;

    FoliageCellBatchKey key{};
    std::vector<u64> instanceIds{};
    std::vector<u32> instanceIndices{};
    bool dirty = true;
    u64 uploadRevision = 0u;

    u32 grassFloatCount = 0u;
    std::array<float, MaxGrassFloatParameters> grassFloatValues = {};

    u32 grassVectorCount = 0u;
    std::array<glm::vec4, MaxGrassVectorParameters> grassVectorValues = {};

    u32 grassTextureCount = 0u;
    std::array<AssetHandle, MaxGrassTextureParameters> grassTextureValues = {};
};

using FoliageRenderBatch = FoliageCellBatch;

struct FoliageClusterNode
{
    AABB bounds{};
    std::vector<u64> instanceIds{};
    std::vector<u32> children{};
    bool leaf = true;
    bool dirty = true;
    bool visible = false;
    u32 lod = 0u;
    u64 uploadRevision = 0ull;
    u32 instanceCount = 0u;
    std::vector<Mat4x4> instanceTransforms{};
};

struct HISMVisibilityCache
{
    glm::ivec3 lastCameraCell = glm::ivec3(std::numeric_limits<i32>::min());
    u64 foliageRevision = 0ull;
    u64 cullSettingsHash = 0ull;
    u64 frustumHash = 0ull;
    u64 visibilityRevision = 1ull;
    std::vector<u32> visibleLeafNodes{};
    bool dirty = true;
};

struct HISMRenderGroup
{
    u64 batchKey = 0ull;
    u64 uploadRevision = 0ull;
    u64 groupKey = 0ull;
    u32 subMeshIndex = 0u;
    u32 indexOffset = 0u;
    u32 indexCount = 0u;
    u32 lod = 0u;
    bool castShadows = false;
    bool grassRenderEnabled = false;
    std::vector<u32> visibleLeafNodes{};
    std::vector<Mat4x4> instances{};
    bool dirty = true;
};

struct HISMRenderGroupCache
{
    u64 visibilityRevision = 0ull;
    u64 foliageRevision = 0ull;
    u64 renderStateHash = 0ull;
    u64 terrainTransformHash = 0ull;
    std::vector<HISMRenderGroup> groups{};
    bool dirty = true;
    // Shared instance buffer: all submesh groups for a given visibility revision share one
    // copy of instance transforms.  Groups reference this span rather than duplicating it.
    std::vector<Mat4x4> sharedInstances{};
    // Increments only when the visible instance set changes (new visibilityRevision or
    // foliageRevision).  Stable across pure render-state (material/shader) changes.
    u64 instanceContentRevision = 0ull;
};

struct FoliageHISMTree
{
    u32 foliageTypeId = 0u;
    std::vector<FoliageClusterNode> nodes{};
    u32 rootNode = 0u;
    bool dirty = true;
    HISMVisibilityCache visibilityCache{};
    HISMRenderGroupCache renderGroupCache{};
};

struct FoliageCell
{
    AABB bounds{};
    std::vector<u64> instanceIds{};
    std::unordered_map<FoliageCellBatchKey, FoliageCellBatch, FoliageCellBatchKeyHasher> batches{};
    bool dirty = true;
    bool visible = false;
};

using FoliageCluster = FoliageCell;
using FoliageTypeRegistry = std::vector<FoliageType>;
using FoliageInstanceStorage = std::unordered_map<u64, FoliageInstance>;
using FoliageSpatialGrid = std::unordered_map<FoliageClusterKey, FoliageCluster, FoliageClusterKeyHasher>;
using FoliageTreeStorage = std::unordered_map<u32, FoliageHISMTree>;

struct GrassVisibilityCache
{
    glm::ivec2 lastCameraCell = glm::ivec2(std::numeric_limits<i32>::min());
    float lastCullDistance = 0.0f;
    std::vector<FoliageCellKey> candidateCells{};  // distance-culled only; frustum NOT applied
    u64 lastFrustumVisibleHash = 0ull;              // hash of last frustum-visible cell set
    bool dirty = true;
};

struct GrassRenderGroupKey
{
    AssetHandle mesh = AssetHandle::Invalid();
    std::vector<AssetHandle> materialSlots{};
    AssetHandle material = AssetHandle::Invalid();
    AssetHandle shader = AssetHandle::Invalid();
    u32 lod = 0u;
    bool castShadows = true;

    [[nodiscard]] bool operator==(const GrassRenderGroupKey& other) const
    {
        return mesh == other.mesh
            && materialSlots == other.materialSlots
            && material == other.material
            && shader == other.shader
            && lod == other.lod
            && castShadows == other.castShadows;
    }
};

struct GrassRenderGroupKeyHasher
{
    [[nodiscard]] size_t operator()(const GrassRenderGroupKey& key) const noexcept
    {
        size_t hash = 0xcbf29ce484222325ull;
        hash = (hash * 16777619ull) ^ static_cast<size_t>(key.mesh.high);
        hash = (hash * 16777619ull) ^ static_cast<size_t>(key.mesh.low);
        hash = (hash * 16777619ull) ^ static_cast<size_t>(key.material.high);
        hash = (hash * 16777619ull) ^ static_cast<size_t>(key.material.low);
        hash = (hash * 16777619ull) ^ static_cast<size_t>(key.shader.high);
        hash = (hash * 16777619ull) ^ static_cast<size_t>(key.shader.low);
        hash = (hash * 16777619ull) ^ static_cast<size_t>(key.lod);
        hash = (hash * 16777619ull) ^ static_cast<size_t>(key.castShadows ? 1u : 0u);
        for (const AssetHandle materialSlot : key.materialSlots)
        {
            hash = (hash * 16777619ull) ^ static_cast<size_t>(materialSlot.high);
            hash = (hash * 16777619ull) ^ static_cast<size_t>(materialSlot.low);
        }
        return hash;
    }
};

struct GrassRenderGroupSource
{
    FoliageCellKey cellKey{};
    FoliageCellBatchKey batchKey{};
};

struct GrassRenderGroup
{
    GrassRenderGroupKey key{};
    std::vector<GrassRenderGroupSource> sources{};
};

struct GrassSubmissionCache
{
    bool dirty = true;
    std::vector<GrassRenderGroup> groups{};
};

struct TerrainFoliageComponent
{
    struct PerformanceStats
    {
        u32 totalInstances = 0u;
        u32 visibleGrassInstances = 0u;
        u32 totalCells = 0u;
        u32 grassCellsTotal = 0u;
        u32 visibleCells = 0u;
        u32 visibleGrassCells = 0u;
        u32 grassCellsChecked = 0u;
        u32 dirtyCells = 0u;
        u32 totalBatches = 0u;
        u32 rebuiltCellBatches = 0u;
        u32 rebuiltGrassBatches = 0u;
        u32 submittedInstances = 0u;
        u32 skippedByCellCulling = 0u;
        u32 visibleInstances = 0u;
        u32 culledInstances = 0u;
        u32 grassInstanceCount = 0u;
        u32 treeInstanceCount = 0u;
        u32 foliageDrawCalls = 0u;
        u32 foliageBatches = 0u;
        u32 grassDrawCalls = 0u;
        u32 grassIndirectDrawCalls = 0u;
        u32 grassBatchesSubmitted = 0u;
        u32 grassPipelineBinds = 0u;
        u32 grassDescriptorBinds = 0u;
        u32 grassVertexBufferBinds = 0u;
        u32 grassIndexBufferBinds = 0u;
        u32 grassInstanceBufferBinds = 0u;
        u32 grassSubmissionInstances = 0u;
        f32 grassSubmissionCpuMs = 0.0f;
        u32 instanceBufferUploads = 0u;
        u32 grassInstanceBufferUploads = 0u;
        u64 uploadBytes = 0u;
        u64 grassUploadBytes = 0u;
        u32 vectorReallocations = 0u;
        u32 descriptorUpdates = 0u;
        u32 materialBinds = 0u;
        u32 shaderBinds = 0u;
        u32 grassSortingCount = 0u;
        u32 grassCollisionRegistrations = 0u;
        u32 grassRaycastRegistrations = 0u;
        u32 grassDebugRowsDrawn = 0u;
        u32 dirtyBatchCount = 0u;
        u32 shadowCastingInstances = 0u;
        u32 foliageShadowDrawCalls = 0u;
        u32 grassShadowDrawCalls = 0u;
        u32 foliageTypeCount = 0u;
        u32 hismTreeCount = 0u;
        u32 totalClusterNodes = 0u;
        u32 visibleLeafNodes = 0u;
        u32 uploadedClusterBuffers = 0u;
        u32 hismDrawCalls = 0u;
        u32 hismSubmittedInstances = 0u;
        u32 foliageVisibleClusters = 0u;
        u32 foliageDirtyClusters = 0u;
        u32 rebuiltClustersThisFrame = 0u;
        u32 uploadedInstanceBuffersThisFrame = 0u;
        u32 submittedBatches = 0u;
        u32 grassSubmittedInstances = 0u;
        u32 treeSubmittedInstances = 0u;
        f32 foliageCpuTimeMs = 0.0f;
        f32 foliageGpuTimeMs = 0.0f;
        f32 grassGpuTimeMs = 0.0f;
        f32 treeGpuTimeMs = 0.0f;
        f32 foliageUpdateCpuMs = 0.0f;
        f32 cellCullCpuMs = 0.0f;
        f32 batchRebuildCpuMs = 0.0f;
        f32 instanceUploadCpuMs = 0.0f;
        f32 submissionCpuMs = 0.0f;
        f32 hismCullCpuMs = 0.0f;
        f32 hismSubmitCpuMs = 0.0f;
        f32 paintingCpuMs = 0.0f;
        f32 eraseQueryCpuMs = 0.0f;
        u32 proceduralActiveTiles = 0u;
        u32 proceduralVisibleTiles = 0u;
        u32 proceduralDirtyTiles = 0u;
        u32 proceduralGeneratedInstances = 0u;
        u32 proceduralRenderGroups = 0u;
        u32 proceduralDrawCalls = 0u;
        u32 proceduralInstancedDrawCalls = 0u;
        u32 proceduralSubmittedInstances = 0u;
        u32 proceduralInstanceBufferUploads = 0u;
        u64 proceduralUploadBytes = 0ull;
        f32 proceduralAverageInstancesPerDraw = 0.0f;
        f32 proceduralGenerationCpuMs = 0.0f;
        f32 proceduralRenderSubmissionCpuMs = 0.0f;
        u32 proceduralGrassDispatchCount = 0u;
        u32 proceduralGrassComputeDispatchCount = 0u;
        u32 proceduralGrassCandidateCount = 0u;
        u32 proceduralGrassAcceptedCount = 0u;
        u32 proceduralGrassDroppedInstances = 0u;
        std::vector<u32> proceduralGrassDroppedInstancesPerChunk{};
        u32 proceduralGrassGpuInstanceCapacity = 0u;
        u32 proceduralGrassMaxCandidateCapacity = 0u;
        u32 proceduralGrassCandidateRenderChunks = 0u;
        u32 proceduralGrassVisibleRenderChunks = 0u;
        u32 proceduralGrassFrustumCulledChunks = 0u;
        u32 proceduralGrassDistanceCulledChunks = 0u;
        u32 proceduralGrassActiveRenderChunks = 0u;
        u32 proceduralGrassChunkActivatedCount = 0u;
        u32 proceduralGrassChunkDeactivatedCount = 0u;
        u32 proceduralGrassTotalGpuReservedInstanceBudget = 0u;
        u32 proceduralGrassMaxTotalGpuGrassInstances = 0u;
        u32 proceduralGrassActiveIndirectDrawCount = 0u;
        std::vector<u32> proceduralGrassLodChunkCounts{};
        u32 proceduralGrassIndirectInstanceCount = 0u;
        u32 proceduralGrassBufferOverflowFlag = 0u;
        u32 proceduralGrassCounterOverflowFlag = 0u;
        u32 proceduralGrassRejectOutOfBounds = 0u;
        u32 proceduralGrassRejectInclusion = 0u;
        u32 proceduralGrassRejectExclusion = 0u;
        u32 proceduralGrassRejectLayer = 0u;
        u32 proceduralGrassRejectPatch = 0u;
        u32 proceduralGrassRejectHeight = 0u;
        u32 proceduralGrassRejectSlope = 0u;
        u32 proceduralGrassRejectDensity = 0u;
        f32 proceduralGrassJitterStrengthUploaded = 0.0f;
        f32 proceduralGrassJitterStrengthGpu = 0.0f;
        f32 proceduralGrassCellRandomOffsetStrengthUploaded = 0.0f;
        f32 proceduralGrassCellRotationRangeUploaded = 0.0f;
        u32 proceduralGrassWindEnabledUploaded = 0u;
        f32 proceduralGrassWindAmplitudeUploaded = 0.0f;
        f32 proceduralGrassWindFrequencyUploaded = 0.0f;
        f32 proceduralGrassWindStiffnessUploaded = 0.0f;
        f32 proceduralGrassWindGustStrengthUploaded = 0.0f;
        f32 proceduralGrassComputeGpuMs = 0.0f;
        f32 proceduralGrassRenderGpuMs = 0.0f;
    };

    // FoliageWorld v2 logical layout:
    // - type registry
    // - stable instance storage
    // - spatial clusters
    // - per-cluster render batches
    FoliageTypeRegistry foliageTypes;
    std::vector<FoliageTypeRuntime> runtimeTypes{};
    std::vector<FoliageInstance> instances;
    FoliageInstanceStorage instanceStorage{};
    std::unordered_map<u64, u32> instanceIdToIndex{};
    FoliageSpatialGrid cells{};
    FoliageTreeStorage hismTrees{};
    f32 grassCellSize = 256.0f;
    f32 treeCellSize = 512.0f;
    u32 maxHismLeafInstances = 256u;

    uint64_t nextInstanceId = 1;
    uint64_t nextHismUploadRevision = 1;
    uint64_t foliageRevision = 1;

    bool dirtyAllBatches = true;
    std::vector<u32> dirtyTypeIndices{};
    std::unordered_set<u32> dirtyTypeSet{};
    std::vector<FoliageCellKey> dirtyCellKeys{};
    std::unordered_set<FoliageCellKey, FoliageCellKeyHasher> dirtyCellSet{};
    bool cellsDirty = true;
    bool dirty = true;
    bool deferHismRebuilds = false;
    GrassVisibilityCache grassVisibilityCache{};
    GrassSubmissionCache grassSubmissionCache{};

    std::unordered_map<u32, std::unordered_map<ProceduralGrassTileKey, ProceduralGrassTile, ProceduralGrassTileKeyHasher>> proceduralTiles{};
    // Legacy serialized inclusion-mask storage kept for backward compatibility.
    std::unordered_map<u32, std::vector<float>> proceduralDensityMaps{};
    std::unordered_map<u32, ProceduralGrassGpuTypeState> proceduralGpuTypes{};
    std::unordered_map<u32, ProceduralGrassRenderGroupCache> proceduralRenderGroupCaches{};
    std::deque<GrassTileGenerationResult> proceduralQueuedTileResults{};
    std::unordered_set<ProceduralGrassQueuedResultKey, ProceduralGrassQueuedResultKeyHasher> proceduralQueuedResultSet{};
    std::unordered_set<ProceduralGrassQueuedResultKey, ProceduralGrassQueuedResultKeyHasher> proceduralInFlightSet{};
    std::unordered_map<u32, u64> proceduralGrassTypeSettingsHash{};
    u32 maxGrassGenerationJobsPerFrame = 8u;
    u32 maxGrassTileUploadsPerFrame = 4u;
    u64 terrainHeightRevision = 1ull;
    u64 grassInclusionMaskRevision = 1ull;
    u64 grassExclusionMaskRevision = 1ull;
    u64 grassDensityRevision = 1ull;
    u64 terrainPaintRevision = 1ull;
    u64 lastObservedTerrainHeightHash = 0ull;
    u64 lastObservedTerrainPaintHash = 0ull;
    u64 lastObservedTerrainHeightDirtySignalHash = 0ull;
    u64 lastObservedTerrainPaintDirtySignalHash = 0ull;
    u32 proceduralTileUpdateFrame = 0u;
    ProceduralGrassStats proceduralGrassStats{};
    GrassGenerationMode grassGenerationMode = GrassGenerationMode::GPUCompute;
    u32 maxGeneratedGrassInstances = 262144u;
    u32 maxGrassCandidatesPerFrame = 1048576u;

    PerformanceStats stats{};
};

void RebuildFoliageBatches(TerrainComponent& terrain);
u32 RebuildFoliageCellBatches(TerrainComponent& terrain, const FoliageCellKey& cellKey);
void ApplyFoliageTypeDefaults(FoliageType& type);
int SelectProceduralGrassChunkLOD(const FoliageType& grassType, float chunkDistance);
void CullFoliageTree(const FoliageHISMTree& tree,
                     const FoliageTypeRuntime& typeRuntime,
                     const Frustum& frustum,
                     const Mat4x4& worldMatrix,
                     bool hasFrustum,
                     bool enableFrustumCulling,
                     const glm::vec3& cameraPosition,
                     bool hasCameraPosition,
                     std::vector<u32>& visibleLeafNodes);
FoliageInstanceId AddFoliageInstance(TerrainComponent& terrain, const FoliageInstance& instance);
u32 RemoveFoliageInstancesInRadius(TerrainComponent& terrain,
                                   const glm::vec3& localCenter,
                                   f32 localRadius,
                                   u32 selectedFoliageType = std::numeric_limits<u32>::max(),
                                    std::vector<FoliageInstance>* outRemovedInstances = nullptr);

void PaintProceduralGrassDensity(TerrainComponent& terrain,
                                  const Mat4x4& terrainWorldMatrix,
                                  u32 grassTypeIndex,
                                  const glm::vec2& worldXZ,
                                  float radius,
                                  float strength,
                                  bool erase,
                                  GrassMaskPaintMode paintMode);

void UpdateProceduralGrassTiles(TerrainComponent& terrain,
                                 TerrainHandle terrainHandle,
                                 Genesis::Jobs::JobSystem* jobSystem,
                                 const Mat4x4& terrainWorldMatrix,
                                 const glm::vec3& cameraPosition,
                                 float frustumPlanes[6][4],
                                 bool hasFrustum);

struct TerrainChunk
{
    u32                    chunkX = 0;
    u32                    chunkZ = 0;
    u32                    startX = 0;
    u32                    startZ = 0;
    u32                    resolution = 64;
    std::array<Asset::AssetHandleBase, 4u> lodMeshes = {
        Asset::AssetHandleBase::Invalid(),
        Asset::AssetHandleBase::Invalid(),
        Asset::AssetHandleBase::Invalid(),
        Asset::AssetHandleBase::Invalid()};
    std::array<Asset::AssetHandleBase, 4u> lodSharedIndexBuffers = {
        Asset::AssetHandleBase::Invalid(),
        Asset::AssetHandleBase::Invalid(),
        Asset::AssetHandleBase::Invalid(),
        Asset::AssetHandleBase::Invalid()};
    u32                    currentLOD = 0;
    u32                    targetLOD = 0;
    AABB                   bounds{};
    bool                   dirty = true;
};

struct TerrainComponent
{
    static constexpr uint32_t MaxPaintLayers = 4;
    static constexpr uint32_t MaxLODLevels = 4;

    TerrainType type = TerrainType::Static;
    f32         width = 1000.0f;
    f32         length = 1000.0f;
    f32         maxHeight = 100.0f;
    u32         heightResolution = 512;
    u32         detailResolution = 256;
    u32         chunkResolution = 129;
    bool        enableLOD = true;
    std::array<f32, MaxLODLevels> lodDistances = { 0.0f, 80.0f, 180.0f, 350.0f };
    f32         lodHysteresis = 25.0f;
    bool        useLODSkirts = true;
    f32         skirtDepth = 10.0f;
    f32         lodDistance = 80.0f;
    f32         maxRenderDistance = 1500.0f;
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
    // Source user-authored paint weights (ManualWeightMap).
    std::vector<TerrainWeightmap> weightmaps{};
    // Generated procedural placement weights (AutoWeightMap).
    std::vector<TerrainWeightmap> autoWeightmaps{};
    // Logical single-channel manual override mask stored in R (ManualOverrideMask).
    std::vector<TerrainWeightmap> manualOverrideWeightmaps{};
    // Renderer-consumed merged/normalized weights (FinalWeightMap).
    std::vector<TerrainWeightmap> effectiveWeightmaps{};
    bool                   autoLayerWeightsDirty = true;
    bool                   effectiveLayerWeightsDirty = true;
    std::vector<TerrainWeightDirtyRegion> effectiveWeightDirtyRegions{};
    TerrainEffectiveWeightStats effectiveWeightStats{};
    Asset::AssetHandleBase heightmapGpuTexture = Asset::AssetHandleBase::Invalid();
    u64 heightmapGpuTextureRevision = 0ull;
    TerrainFoliageComponent foliage{};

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
        MarkTerrainAutoLayerWeightsDirty(*this);
    }

    void Initialize(u32 resolution)
    {
        heightResolution = std::max(resolution, 2u);
        heightData.assign(static_cast<usize>(GetSampleCount()), 0.0f);
        InitializeTerrainChunks(*this);
        MarkTerrainAutoLayerWeightsDirty(*this);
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
        MarkTerrainAutoLayerWeightsDirty(*this);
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
        MarkTerrainAutoLayerWeightsDirty(*this);
    }

    void SetLodDistance(f32 newLodDistance)
    {
        const f32 clampedDistance = std::max(newLodDistance, 1.0f);
        if (lodDistance == clampedDistance)
        {
            return;
        }

        lodDistance = clampedDistance;
        lodDistances[1] = clampedDistance;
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

[[nodiscard]] inline Asset::AssetHandleBase ResolveTerrainChunkRenderMesh(const TerrainChunk& chunk)
{
    const u32 clampedCurrentLod = std::min(chunk.currentLOD, TerrainComponent::MaxLODLevels - 1u);
    for (i32 lodIndex = static_cast<i32>(clampedCurrentLod); lodIndex >= 0; --lodIndex)
    {
        const Asset::AssetHandleBase candidate = chunk.lodMeshes[static_cast<usize>(lodIndex)];
        if (candidate.IsValid())
        {
            return candidate;
        }
    }

    return Asset::AssetHandleBase::Invalid();
}

static constexpr u32 kMaxTerrainPaintLayers = static_cast<u32>(TerrainComponent::MaxPaintLayers);

} // namespace Genesis::Scene
