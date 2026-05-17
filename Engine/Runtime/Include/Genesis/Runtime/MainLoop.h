#pragma once

/// @file MainLoop.h
/// @brief Engine main loop with fixed + variable timestep.
/// @details Implements the standard game loop pattern:
///          PollInput → FixedUpdate(dt) → Update(dt) → RenderPrep → Render → Present
///
///          Fixed update runs at a stable rate (default 60Hz) for physics and
///          gameplay. Variable update runs once per frame for animation, cameras,
///          and UI. Render preparation extracts data from ECS for the renderer.
///
///          Accumulator-based fixed timestep prevents spiral of death via
///          configurable max steps per frame.

#include <Genesis/Core/Types.h>
#include <Genesis/Asset/AssetRegistry.h>
#include <Genesis/Asset/GenaFormat.h>
#include <Genesis/Core/Containers/Span.h>
#include <Genesis/Core/Math/Mat4x4.h>
#include <Genesis/Core/Math/Vec3.h>
#include <Genesis/Core/Math/Vec4.h>
#include <Genesis/Runtime/MaterialResolver.h>

#include <array>
#include <vector>
#include <unordered_map>

namespace Genesis
{
struct Frustum;

namespace ECS
{
struct Entity;
}

namespace Render
{
class Renderer;
struct BindlessMeshDrawDesc;
}

namespace Scene
{
struct MaterialComponent;
struct MeshComponent;
struct TerrainComponent;
struct TransformComponent;
}
} // namespace Genesis

namespace Genesis::Runtime
{

struct EngineContext;

/// @brief Drives the engine each frame: input, fixed update, variable update, render.
///
/// Usage:
///   MainLoop loop;
///   loop.Initialize(ctx);
///   loop.Run();   // blocks until ShouldQuit
///   loop.Shutdown();
///
/// The loop calls ECS SystemScheduler for updates, and Renderer for rendering.
/// Frame-temporary allocations are reset each frame via FrameAllocator.
class MainLoop
{
public:
    MainLoop() = default;
    ~MainLoop() = default;

    MainLoop(const MainLoop&) = delete;
    MainLoop& operator=(const MainLoop&) = delete;
    MainLoop(MainLoop&&) = delete;
    MainLoop& operator=(MainLoop&&) = delete;

    /// @brief Initializes the main loop with the engine context.
    /// @param ctx Engine context containing all subsystem references.
    void Initialize(EngineContext& ctx);

    /// @brief Runs the main loop until quit is requested.
    /// @details Blocks the calling thread. Returns when the window is closed
    ///          or RequestQuit() is called.
    void Run();

    /// @brief Shuts down the main loop.
    void Shutdown();

    /// @brief Requests the main loop to stop at the end of the current frame.
    void RequestQuit();

    /// @brief Returns true if the main loop is currently running.
    [[nodiscard]] bool IsRunning() const { return m_isRunning; }

    /// @brief Returns the number of frames completed so far.
    [[nodiscard]] u64 GetFrameCount() const { return m_frameCount; }

private:
    struct MeshViewCacheEntry
    {
        Asset::AssetLoadState lastObservedState = Asset::AssetLoadState::Unloaded;
        bool                  loadedParseResolved = false;
        bool                  valid = false;
        u32                   vertexCount = 0;
        u32                   indexCount = 0;
        u32                   vertexStride = 0;
        u32                   indexElementSize = 0;
        Span<const u8>        dependencies{};
        u32                   dependencyCount = 0;
        Span<const u8>        vertexData{};
        Span<const u8>        indexData{};
        Span<const u8>        subMeshData{};
        u32                   subMeshCount = 0;
        u32                   subMeshStride = 0;
        bool                  hasWindMask = false;
        Asset::GenaWindDistribution windDistribution = Asset::GenaWindDistribution::None;
    };

    struct HISMTypeResolvedState
    {
        struct SubMeshPrep
        {
            u32 indexOffset = 0u;
            u32 indexCount = 0u;
            u32 importedSlotIndex = MaterialResolver::kInvalidSlotIndex;
            Asset::AssetID slotMaterialAssetId{};
            Scene::MaterialComponent resolvedMaterial{};
            bool materialResolved = false;
            bool transparent = false;
            u64 materialKey = 0ull;
        };

        bool valid = false;
        u64 meshKey = 0ull;
        u64 renderStateHash = 0ull;
        std::vector<SubMeshPrep> subMeshes{};
        // Tracked to detect when a re-resolve is required.
        Asset::AssetID lastMeshAssetId{};
        Asset::AssetID lastMaterialAssetId{};
        Asset::AssetID lastShaderAssetId{};
        bool lastCastShadows = false;
    };

    struct VisibleMeshSubmission
    {
        static constexpr u32 MaxGrassFloatParameters = 4u;
        static constexpr u32 MaxGrassVectorParameters = 4u;
        static constexpr u32 MaxGrassTextureParameters = 4u;

        u64                     meshKey = 0;
        Span<const u8>          vertexData{};
        Span<const u8>          indexData{};
        u32                     vertexStride = 0;
        u32                     indexElementSize = 0;
        u32                     indexOffset = 0;
        u32                     indexCount = 0;
        u64                     sharedIndexBufferKey = 0;
        Mat4x4                  model = Mat4x4::Identity();
        Scene::MaterialComponent material{};
        u64                     materialKey = 0;
        u64                     batchKey = 0;
        u32                     albedoTextureIndex = 0;
        u32                     emissiveTextureIndex = Genesis::kInvalidIndex;
        Span<const Mat4x4>      boneMatrices{};
        bool                    hasResolvedMaterial = false;
        bool                    enableSkinning = false;
        bool                    transparent = false;
        bool                    castShadows = true;
        bool                    isFoliage = false;
        bool                    meshResident = false;
        Scene::TerrainComponent* terrain = nullptr;
        bool                    useTerrainDrawPath = false;
        u32                     terrainResolvedLod = 0u;
        bool                    grassRenderEnabled = false;
        u32                     grassShaderAssetHigh = 0u;
        u32                     grassShaderAssetLow = 0u;
        u32                     grassFloatCount = 0u;
        std::array<f32, MaxGrassFloatParameters> grassFloatValues = {};
        u32                     grassVectorCount = 0u;
        std::array<Vec4, MaxGrassVectorParameters> grassVectorValues = {};
        u32                     grassTextureCount = 0u;
        std::array<Asset::AssetID, MaxGrassTextureParameters> grassTextureAssetIds = {};
        std::array<u32, MaxGrassTextureParameters> grassTextureIndices = {};
    };

    struct VisibleFoliageHismSubmission
    {
        static constexpr u32 MaxGrassFloatParameters = 4u;
        static constexpr u32 MaxGrassVectorParameters = 4u;
        static constexpr u32 MaxGrassTextureParameters = 4u;

        u64                     batchKey = 0ull;
        u64                     uploadRevision = 0ull;
        u64                     meshKey = 0ull;
        Span<const u8>          vertexData{};
        Span<const u8>          indexData{};
        u32                     vertexStride = 0u;
        u32                     indexElementSize = 0u;
        u32                     indexOffset = 0u;
        u32                     indexCount = 0u;
        u64                     sharedIndexBufferKey = 0ull;
        Scene::MaterialComponent material{};
        u64                     materialKey = 0ull;
        u32                     albedoTextureIndex = 0u;
        u32                     emissiveTextureIndex = Genesis::kInvalidIndex;
        bool                    hasResolvedMaterial = false;
        bool                    transparent = false;
        bool                    castShadows = false;
        bool                    meshResident = false;
        bool                    grassRenderEnabled = false;
        u32                     grassShaderAssetHigh = 0u;
        u32                     grassShaderAssetLow = 0u;
        u32                     grassFloatCount = 0u;
        std::array<f32, MaxGrassFloatParameters> grassFloatValues = {};
        u32                     grassVectorCount = 0u;
        std::array<Vec4, MaxGrassVectorParameters> grassVectorValues = {};
        u32                     grassTextureCount = 0u;
        std::array<Asset::AssetID, MaxGrassTextureParameters> grassTextureAssetIds = {};
        std::array<u32, MaxGrassTextureParameters> grassTextureIndices = {};
        Span<const Mat4x4>      instances{};
    };

    struct TerrainDebugOptions
    {
        bool enabled = false;
        bool forceFlatShader = false;
        bool disableShadows = false;
        bool disableOverlays = false;
        bool disableLayerBlending = false;
        i32  forceLod = -1;
        u32  maxSubmittedChunks = 0;
    };

    struct TerrainDebugStats
    {
        u32 totalChunks = 0;
        u32 visibleChunks = 0;
        u32 submittedChunks = 0;
        u32 culledChunks = 0;
        u32 submittedDraws = 0;
        u32 terrainBatches = 0;
        u32 pipelineBinds = 0;
        u32 materialBinds = 0;
        u32 descriptorBinds = 0;
        u32 indexBufferBinds = 0;
        u32 vertexBufferBinds = 0;
        u64 submittedTriangles = 0;
        u64 submittedVertices = 0;
        std::array<u32, 4u> lodDistribution = { 0u, 0u, 0u, 0u };
    };

    struct FoliageDebugStats
    {
        u32 totalInstances = 0u;
        u32 visibleInstances = 0u;
        u32 culledInstances = 0u;
        u32 drawCalls = 0u;
        u32 batches = 0u;
        u32 totalCells = 0u;
        u32 grassCellsTotal = 0u;
        u32 visibleCells = 0u;
        u32 visibleGrassCells = 0u;
        u32 grassCellsChecked = 0u;
        u32 dirtyCells = 0u;
        u32 rebuiltCellBatches = 0u;
        u32 rebuiltGrassBatches = 0u;
        u32 grassInstanceCount = 0u;
        u32 visibleGrassInstances = 0u;
        u32 treeInstanceCount = 0u;
        u32 grassDrawCalls = 0u;
        u32 grassIndirectDrawCalls = 0u;
        u32 grassBatchesSubmitted = 0u;
        u32 grassPipelineBinds = 0u;
        u32 grassDescriptorBinds = 0u;
        u32 grassVertexBufferBinds = 0u;
        u32 grassIndexBufferBinds = 0u;
        u32 grassInstanceBufferBinds = 0u;
        u32 grassSubmissionInstances = 0u;
        u32 grassInstancesSubmitted = 0u;
        u32 grassInstancesSkippedByCellCulling = 0u;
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
        u32 shadowCastingInstances = 0u;
        u32 foliageShadowDrawCalls = 0u;
        u32 grassShadowDrawCalls = 0u;
        u32 foliageTypeCount = 0u;
        u32 hismTreeCount = 0u;
        u32 clusterNodeCount = 0u;
        u32 visibleLeafNodes = 0u;
        u32 uploadedClusterBuffers = 0u;
        u32 hismDrawCalls = 0u;
        u32 hismSubmittedInstances = 0u;
        u32 visibleClusters = 0u;
        u32 dirtyClusters = 0u;
        u32 rebuiltClustersThisFrame = 0u;
        u32 uploadedInstanceBuffersThisFrame = 0u;
        u32 submittedBatches = 0u;
        u32 submittedInstances = 0u;
        u32 grassSubmittedInstances = 0u;
        u32 treeSubmittedInstances = 0u;
        f32 foliageCpuTimeMs = 0.0f;
        f32 cellCullCpuMs = 0.0f;
        f32 batchRebuildCpuMs = 0.0f;
        f32 instanceUploadCpuMs = 0.0f;
        f32 submissionCpuMs = 0.0f;
        f32 grassSubmissionCpuMs = 0.0f;
        f32 hismCullCpuMs = 0.0f;
        f32 hismSubmitCpuMs = 0.0f;
        f32 paintingCpuMs = 0.0f;
        f32 eraseQueryCpuMs = 0.0f;
        // HISM cache efficiency counters (Part 7)
        u32 resolvedRenderStateRebuilds = 0u;
        u32 visibilityCacheHits = 0u;
        u32 visibilityCacheMisses = 0u;
        u32 renderGroupCacheHits = 0u;
        u32 renderGroupCacheMisses = 0u;
        u32 instanceContentRebuilds = 0u;
        u32 duplicatedTransformCopiesAvoided = 0u;
        u32 prepareFoliageSubmissionCacheHits = 0u;
        u32 prepareFoliageSubmissionCacheMisses = 0u;
    };

    [[nodiscard]] bool TryGetCachedMeshView(Asset::AssetHandleBase handle, MeshViewCacheEntry& outMesh);
    void InvalidateMeshViewCache(Asset::AssetHandleBase handle);
    void ClearMeshViewCache();
    [[nodiscard]] bool TryResolveSubmissionMaterial(const Scene::MeshComponent& mesh,
                                                    Asset::AssetID slotMaterialAssetId,
                                                    u32 importedSlotIndex,
                                                    const Scene::MaterialComponent* entityMaterial,
                                                    Asset::AssetID meshAssetOverride,
                                                    Scene::MaterialComponent& outMaterial);
    [[nodiscard]] bool TryResolveRuntimeMeshHandle(Asset::AssetID meshAssetId,
                                                   Asset::AssetHandleBase& outHandle);
    [[nodiscard]] bool TryGetEntitySkinningMatrices(ECS::Entity entity,
                                                    Span<const Mat4x4>& outBoneMatrices);
    void UploadTerrainWeightmapsIfDirty(Scene::TerrainComponent& terrain);
    void ApplyPreparedMaterialToDraw(const VisibleMeshSubmission& submission,
                                     Render::BindlessMeshDrawDesc& ioDraw);
    void QueueMeshViewSubmissions(ECS::Entity entity,
                                  const Scene::MeshComponent& mesh,
                                  const Scene::TransformComponent& transform,
                                  Asset::AssetHandleBase handle,
                                  const MeshViewCacheEntry& meshView,
                                  const Frustum& cameraFrustum,
                                  bool hasCameraFrustum,
                                  bool enableFrustumCulling,
                                  Asset::AssetID meshAssetOverride = Asset::AssetID::Invalid(),
                                  Scene::TerrainComponent* terrainOverride = nullptr,
                                  u64 sharedIndexBufferKey = 0,
                                  u32 terrainResolvedLod = 0u);
    void QueueTerrainFoliageSubmissions(ECS::Entity terrainEntity,
                                        const Scene::TransformComponent& terrainTransform,
                                        Scene::TerrainComponent& terrain,
                                        const Frustum& cameraFrustum,
                                        bool hasCameraFrustum,
                                        bool enableFrustumCulling,
                                        const Vec3& cameraPosition,
                                        bool hasCameraPosition);
    void BuildVisibleSceneMeshSubmissions(const Frustum& cameraFrustum,
                                          bool hasCameraFrustum,
                                          bool enableFrustumCulling,
                                          const Vec3& cameraPosition,
                                          bool hasCameraPosition);
    void PrepareVisibleSceneMeshSubmissions(Render::Renderer& renderer);
    void PrepareVisibleFoliageSubmissions(Render::Renderer& renderer);
    void FlushVisibleSceneMeshSubmissions(Render::Renderer& renderer);
    void RenderVisibleFoliage(Render::Renderer& renderer);
    void RenderProceduralGrass(Render::Renderer& renderer,
                               Scene::TerrainComponent& terrain,
                               const Mat4x4& terrainWorldMatrix);

    EngineContext* m_ctx        = nullptr;
    bool           m_isRunning  = false;
    bool           m_quitRequested = false;
    u64            m_frameCount = 0;
    f64            m_accumulator = 0.0;
    u32            m_lastFramebufferWidth  = 0;
    u32            m_lastFramebufferHeight = 0;
    MaterialResolver m_materialResolver{};
    std::unordered_map<u64, MeshViewCacheEntry> m_meshViewCache{};
    std::vector<VisibleMeshSubmission> m_visibleMeshSubmissions{};
    std::vector<VisibleFoliageHismSubmission> m_visibleFoliageSubmissions{};
    TerrainDebugOptions m_terrainDebugOptions{};
    TerrainDebugStats m_terrainDebugStats{};
    FoliageDebugStats m_foliageDebugStats{};
    std::unordered_map<u64, HISMTypeResolvedState> m_hismResolvedStateCache{};
    bool m_foliageSubmissionsNeedSort = true;
};


} // namespace Genesis::Runtime
