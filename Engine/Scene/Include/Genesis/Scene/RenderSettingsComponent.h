#pragma once

/// @file RenderSettingsComponent.h
/// @brief Scene-level render settings stored in ECS.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/Vec2.h>

#include <array>

namespace Genesis::Scene
{

/// @brief Scene-level render settings.
struct RenderSettingsComponent
{
    bool enableFrustumCulling = true;
    bool enableOcclusionCulling = false;
    bool enableWind = true;
    bool freezeWindTime = false;
    float windSpeed = 1.0f;
    float windStrength = 1.0f;
    Vec2 windDirection = Vec2(1.0f, 0.0f);

    // Terrain GPU debug controls.
    bool terrainGpuDebugMode = false;
    bool terrainForceFlatShader = false;
    bool terrainDisableShadows = false;
    i32 terrainForceLod = -1;
    u32 terrainMaxSubmittedChunks = 0;
    bool terrainDisableOverlays = false;
    bool terrainDisableLayerBlending = false;

    // Terrain stats (updated at runtime/editor submission seams every frame).
    u32 terrainTotalChunks = 0;
    u32 terrainVisibleChunks = 0;
    u32 terrainSubmittedChunks = 0;
    u32 terrainCulledChunks = 0;
    u32 terrainSubmittedDraws = 0;
    u32 terrainBatchCount = 0;
    u32 terrainPipelineBinds = 0;
    u32 terrainMaterialBinds = 0;
    u32 terrainDescriptorBinds = 0;
    u32 terrainIndexBufferBinds = 0;
    u32 terrainVertexBufferBinds = 0;
    u64 terrainSubmittedTriangles = 0;
    u64 terrainSubmittedVertices = 0;
    std::array<u32, 4u> terrainLodDistribution = { 0u, 0u, 0u, 0u };
    f32 terrainGpuTimeMs = 0.0f;
    f32 terrainGpuMainPassMs = 0.0f;
    f32 terrainGpuShadowPassMs = 0.0f;
    f32 terrainGpuMaterialSamplingMs = 0.0f;
    f32 terrainGpuOverlayPassMs = 0.0f;

    // Foliage stats (updated at runtime/editor submission seams every frame).
    u32 foliageTotalInstances = 0u;
    u32 foliageVisibleInstances = 0u;
    u32 foliageCulledInstances = 0u;
    u32 foliageDrawCalls = 0u;
    u32 foliageBatches = 0u;
    u32 foliageCellsTotal = 0u;
    u32 grassCellsTotal = 0u;
    u32 foliageCellsVisible = 0u;
    u32 grassCellsVisible = 0u;
    u32 grassCellsChecked = 0u;
    u32 dirtyFoliageCells = 0u;
    u32 foliageCellBatchesRebuilt = 0u;
    u32 grassCellBatchesRebuilt = 0u;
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
    u32 foliageInstanceBufferUploads = 0u;
    u32 grassInstanceBufferUploads = 0u;
    u64 foliageUploadBytes = 0u;
    u64 grassUploadBytes = 0u;
    u32 foliageVectorReallocations = 0u;
    u32 foliageDescriptorUpdates = 0u;
    u32 foliageMaterialBinds = 0u;
    u32 foliageShaderBinds = 0u;
    u32 grassSortingCount = 0u;
    u32 grassCollisionRegistrations = 0u;
    u32 grassRaycastRegistrations = 0u;
    u32 grassDebugRowsDrawn = 0u;
    u32 shadowCastingFoliageInstances = 0u;
    u32 foliageShadowDrawCalls = 0u;
    u32 grassShadowDrawCalls = 0u;
    u32 foliageVisibleClusters = 0u;
    u32 foliageDirtyClusters = 0u;
    u32 foliageRebuiltClustersThisFrame = 0u;
    u32 foliageUploadedInstanceBuffersThisFrame = 0u;
    u32 foliageTypeCount = 0u;
    u32 foliageHismTreeCount = 0u;
    u32 foliageClusterNodeCount = 0u;
    u32 foliageVisibleLeafNodes = 0u;
    u32 foliageUploadedClusterBuffers = 0u;
    u32 foliageHismDrawCalls = 0u;
    u32 foliageHismSubmittedInstances = 0u;
    u32 foliageSubmittedBatches = 0u;
    u32 foliageSubmittedInstances = 0u;
    u32 foliageGrassSubmittedInstances = 0u;
    u32 foliageTreeSubmittedInstances = 0u;
    f32 foliageGpuTimeMs = 0.0f;
    f32 grassGpuTimeMs = 0.0f;
    f32 treeGpuTimeMs = 0.0f;
    f32 foliageCpuTimeMs = 0.0f;
    f32 foliageCellCullCpuMs = 0.0f;
    f32 foliageBatchRebuildCpuMs = 0.0f;
    f32 foliageInstanceUploadCpuMs = 0.0f;
    f32 foliageSubmissionCpuMs = 0.0f;
    f32 grassSubmissionCpuMs = 0.0f;
    f32 foliageHismCullCpuMs = 0.0f;
    f32 foliageHismSubmitCpuMs = 0.0f;
    f32 foliagePaintingCpuMs = 0.0f;
    f32 foliageEraseQueryCpuMs = 0.0f;

    // Generic bindless mesh pass stats (from Renderer::DrawSubmittedBindlessMeshes).
    u32 bindlessTotalSubmittedItems = 0u;
    u32 bindlessStaticMeshItems = 0u;
    u32 bindlessTerrainItems = 0u;
    u32 bindlessFoliageItems = 0u;
    u32 bindlessGrassItems = 0u;
    u32 bindlessDrawCalls = 0u;
    u32 bindlessPipelineBinds = 0u;
    u32 bindlessVertexIndexBufferBinds = 0u;
    f32 bindlessSortTimeMs = 0.0f;
    f32 bindlessMaterialLookupTimeMs = 0.0f;
    f32 bindlessDescriptorLookupTimeMs = 0.0f;

    u32 diagCommandBuffersSubmitted = 0u;
    u32 diagRenderQueuesSubmitted = 0u;
    u32 diagDrawCallsSubmitted = 0u;
    u32 diagDescriptorSetsAllocated = 0u;
    u32 diagDescriptorSetsUpdated = 0u;
    u32 diagBuffersCreated = 0u;
    u32 diagBuffersDestroyed = 0u;
    u32 diagTexturesCreated = 0u;
    u32 diagTexturesDestroyed = 0u;
    u32 diagStagingUploads = 0u;
    u32 diagDeletionQueueSize = 0u;
    u32 diagFramesInFlight = 0u;
    f32 diagFrameFenceWaitMs = 0.0f;
    f32 diagAcquireImageMs = 0.0f;
    f32 diagPresentMs = 0.0f;
    f32 diagGpuFrameMs = 0.0f;
    f32 diagCpuFrameMs = 0.0f;
};

} // namespace Genesis::Scene
