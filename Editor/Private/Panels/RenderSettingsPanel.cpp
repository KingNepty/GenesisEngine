/// @file RenderSettingsPanel.cpp
/// @brief Implementation of scene-level render settings panel.

#include <Genesis/Editor/Panels/RenderSettingsPanel.h>
#include <Genesis/Editor/ImGuiPanelHelpers.h>

#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/Scene/RenderSettingsComponent.h>
#include <Genesis/Runtime/Profiling/ProfilerManager.h>

#include <imgui.h>

namespace Genesis::Editor
{

namespace
{

[[nodiscard]] f32 SumGpuSampleMs(
    const std::vector<Runtime::ProfileSample>& samples,
    const char* sampleName)
{
    f32 sumMs = 0.0f;
    for (const Runtime::ProfileSample& sample : samples)
    {
        if (sample.name == sampleName)
        {
            sumMs += sample.durationMs;
        }
    }

    return sumMs;
}

} // namespace

bool RenderSettingsPanel::Draw(ECS::Registry& registry, ECS::Entity* outCreatedEntity, bool* pOpen)
{
    bool changed = false;
    ImGui::Begin("Render Settings", pOpen);

    if (outCreatedEntity != nullptr)
    {
        *outCreatedEntity = ECS::Entity::Invalid();
    }

    ECS::Entity settingsEntity = ECS::Entity::Invalid();
    ECS::Query<ECS::Read<Scene::RenderSettingsComponent>> query(registry);
    query.ForEachWithEntity([&](ECS::Entity entity, const Scene::RenderSettingsComponent&)
    {
        if (!settingsEntity.IsValid())
        {
            settingsEntity = entity;
        }
    });

    if (!settingsEntity.IsValid())
    {
        ImGui::TextDisabled("No RenderSettingsComponent found in this scene");
        if (ImGui::Button("Create Render Settings"))
        {
            ECS::Entity entity = registry.CreateEntity();
            registry.AddComponent<Scene::RenderSettingsComponent>(entity, Scene::RenderSettingsComponent{});
            if (outCreatedEntity != nullptr)
            {
                *outCreatedEntity = entity;
            }
            changed = true;
        }

        ImGui::End();
        return changed;
    }

    Scene::RenderSettingsComponent& settings = registry.GetComponent<Scene::RenderSettingsComponent>(settingsEntity);

    if (BeginInspectorSection({"RenderSettingsRendering", "Rendering", nullptr, nullptr, true}))
    {
        if (BeginPropertyGrid("RenderingGrid"))
        {
            changed |= DrawPropertyCheckbox("Enable Frustum Culling", &settings.enableFrustumCulling);
            changed |= DrawPropertyCheckbox("Enable Occlusion Culling", &settings.enableOcclusionCulling);
            EndPropertyGrid();
        }
        DrawSectionDescription("Occlusion culling is currently stored as scene config only.");
        EndInspectorSection();
    }

    const bool windWasEnabled = settings.enableWind;
    if (BeginInspectorSection({"RenderSettingsWind", "Wind", nullptr, nullptr, true, &settings.enableWind}))
    {
        changed |= (settings.enableWind != windWasEnabled);
        if (BeginPropertyGrid("WindGrid"))
        {
            changed |= DrawPropertyCheckbox("Freeze Wind Time", &settings.freezeWindTime);
            changed |= DrawPropertySliderFloat("Wind Speed", &settings.windSpeed, 0.0f, 10.0f, "%.3f");
            changed |= DrawPropertySliderFloat("Wind Strength", &settings.windStrength, 0.0f, 8.0f, "%.3f");
            changed |= DrawPropertyDragFloat2("Wind Direction", &settings.windDirection.x, 0.01f, -1.0f, 1.0f, "%.3f");
            EndPropertyGrid();
        }
        EndInspectorSection();
    }

    const bool terrainDebugWasEnabled = settings.terrainGpuDebugMode;
    if (BeginInspectorSection({"RenderSettingsTerrainDebug", "Terrain GPU Debug", nullptr, nullptr, true, &settings.terrainGpuDebugMode}))
    {
        changed |= (settings.terrainGpuDebugMode != terrainDebugWasEnabled);

        if (settings.terrainGpuDebugMode && BeginPropertyGrid("TerrainDebugGrid"))
        {
            changed |= DrawPropertyCheckbox("Force Flat Terrain Shader", &settings.terrainForceFlatShader);
            changed |= DrawPropertyCheckbox("Disable Terrain Shadows", &settings.terrainDisableShadows);
            changed |= DrawPropertyCheckbox("Disable Terrain Overlays", &settings.terrainDisableOverlays);
            changed |= DrawPropertyCheckbox("Disable Terrain Layer Blending", &settings.terrainDisableLayerBlending);
            changed |= DrawPropertyDragInt("Force Terrain LOD", &settings.terrainForceLod, 1.0f, -1, 3);
            DrawPropertyRowLabel("Max Submitted Chunks");
            changed |= ImGui::DragScalar(
                "##MaxTerrainSubmittedChunks",
                ImGuiDataType_U32,
                &settings.terrainMaxSubmittedChunks,
                1.0f,
                nullptr,
                nullptr,
                "%u");
            EndPropertyGrid();
        }
        else if (!settings.terrainGpuDebugMode)
        {
            DrawSectionDescription("Enable this section to expose terrain shader and submission diagnostics overrides.");
        }
        EndInspectorSection();
    }

    Runtime::ProfilerManager& profiler = Runtime::ProfilerManager::Get();
    if (profiler.HasFrameData())
    {
        const Runtime::FrameProfileData& frame = profiler.GetLatestFrameData();
        settings.terrainGpuMainPassMs = SumGpuSampleMs(frame.gpuSamples, "Terrain main pass");
        settings.terrainGpuShadowPassMs = SumGpuSampleMs(frame.gpuSamples, "Terrain shadow pass");
        settings.terrainGpuMaterialSamplingMs = SumGpuSampleMs(frame.gpuSamples, "Terrain material sampling");
        settings.terrainGpuOverlayPassMs = SumGpuSampleMs(frame.gpuSamples, "Terrain debug overlay pass");
        settings.terrainGpuTimeMs =
            settings.terrainGpuMainPassMs
            + settings.terrainGpuShadowPassMs
            + settings.terrainGpuMaterialSamplingMs
            + settings.terrainGpuOverlayPassMs;

        const f32 foliageMainMs = SumGpuSampleMs(frame.gpuSamples, "Foliage main pass");
        const f32 foliageShadowMs = SumGpuSampleMs(frame.gpuSamples, "Foliage shadow pass");
        const f32 grassMainMs = SumGpuSampleMs(frame.gpuSamples, "Grass main pass");
        const f32 grassShadowMs = SumGpuSampleMs(frame.gpuSamples, "Grass shadow pass");
        const f32 treeMainMs = SumGpuSampleMs(frame.gpuSamples, "Tree main pass");
        const f32 treeShadowMs = SumGpuSampleMs(frame.gpuSamples, "Tree shadow pass");

        settings.foliageGpuTimeMs = foliageMainMs + foliageShadowMs;
        settings.grassGpuTimeMs = grassMainMs + grassShadowMs;
        settings.treeGpuTimeMs = treeMainMs + treeShadowMs;
    }

    if (BeginInspectorSection({"RenderSettingsTerrainStats", "Terrain GPU Stats", nullptr, nullptr, true}))
    {
        if (BeginPropertyGrid("TerrainStatsGrid"))
        {
            DrawPropertyValueText("Total Chunks", "%u", settings.terrainTotalChunks);
            DrawPropertyValueText("Visible Chunks", "%u", settings.terrainVisibleChunks);
            DrawPropertyValueText("Submitted Chunks", "%u", settings.terrainSubmittedChunks);
            DrawPropertyValueText("Culled Chunks", "%u", settings.terrainCulledChunks);
            DrawPropertyValueText("Submitted Draws", "%u", settings.terrainSubmittedDraws);
            DrawPropertyValueText("Terrain Batches", "%u", settings.terrainBatchCount);
            DrawPropertyValueText("Pipeline Binds", "%u", settings.terrainPipelineBinds);
            DrawPropertyValueText("Material Binds", "%u", settings.terrainMaterialBinds);
            DrawPropertyValueText("Descriptor Binds", "%u", settings.terrainDescriptorBinds);
            DrawPropertyValueText("Index Buffer Binds", "%u", settings.terrainIndexBufferBinds);
            DrawPropertyValueText("Vertex Buffer Binds", "%u", settings.terrainVertexBufferBinds);
            DrawPropertyValueText("Submitted Triangles", "%llu", static_cast<unsigned long long>(settings.terrainSubmittedTriangles));
            DrawPropertyValueText("Submitted Vertices", "%llu", static_cast<unsigned long long>(settings.terrainSubmittedVertices));
            DrawPropertyValueText(
                "LOD Distribution",
                "L0=%u  L1=%u  L2=%u  L3=%u",
                settings.terrainLodDistribution[0],
                settings.terrainLodDistribution[1],
                settings.terrainLodDistribution[2],
                settings.terrainLodDistribution[3]);
            DrawPropertyValueText("GPU Time", "%.3f ms", settings.terrainGpuTimeMs);
            DrawPropertyValueText("Main GPU", "%.3f ms", settings.terrainGpuMainPassMs);
            DrawPropertyValueText("Shadow GPU", "%.3f ms", settings.terrainGpuShadowPassMs);
            DrawPropertyValueText("Material Sampling GPU", "%.3f ms", settings.terrainGpuMaterialSamplingMs);
            DrawPropertyValueText("Overlay GPU", "%.3f ms", settings.terrainGpuOverlayPassMs);
            EndPropertyGrid();
        }
        EndInspectorSection();
    }

    if (BeginInspectorSection({"RenderSettingsBindlessStats", "Bindless Mesh Stats", nullptr, nullptr, true}))
    {
        if (BeginPropertyGrid("BindlessStatsGrid"))
        {
            DrawPropertyValueText("Submitted Mesh Items", "%u", settings.bindlessTotalSubmittedItems);
            DrawPropertyValueText("Static Mesh Items", "%u", settings.bindlessStaticMeshItems);
            DrawPropertyValueText("Terrain Items", "%u", settings.bindlessTerrainItems);
            DrawPropertyValueText("Foliage Items", "%u", settings.bindlessFoliageItems);
            DrawPropertyValueText("Grass Items", "%u", settings.bindlessGrassItems);
            DrawPropertyValueText("Draw Calls", "%u", settings.bindlessDrawCalls);
            DrawPropertyValueText("Sort Time", "%.3f ms", settings.bindlessSortTimeMs);
            DrawPropertyValueText("Material Lookup", "%.3f ms", settings.bindlessMaterialLookupTimeMs);
            DrawPropertyValueText("Descriptor Lookup", "%.3f ms", settings.bindlessDescriptorLookupTimeMs);
            DrawPropertyValueText("Pipeline Binds", "%u", settings.bindlessPipelineBinds);
            DrawPropertyValueText("Vertex/Index Binds", "%u", settings.bindlessVertexIndexBufferBinds);
            EndPropertyGrid();
        }
        EndInspectorSection();
    }

    if (BeginInspectorSection({"RenderSettingsFrameDiagnostics", "Renderer Frame Diagnostics", nullptr, nullptr, true}))
    {
        if (BeginPropertyGrid("FrameDiagnosticsGrid"))
        {
            DrawPropertyValueText("Command Buffers", "%u", settings.diagCommandBuffersSubmitted);
            DrawPropertyValueText("Render Queues", "%u", settings.diagRenderQueuesSubmitted);
            DrawPropertyValueText("Draw Calls", "%u", settings.diagDrawCallsSubmitted);
            DrawPropertyValueText("Descriptor Sets Allocated", "%u", settings.diagDescriptorSetsAllocated);
            DrawPropertyValueText("Descriptor Sets Updated", "%u", settings.diagDescriptorSetsUpdated);
            DrawPropertyValueText("Buffers Created", "%u", settings.diagBuffersCreated);
            DrawPropertyValueText("Buffers Destroyed", "%u", settings.diagBuffersDestroyed);
            DrawPropertyValueText("Textures Created", "%u", settings.diagTexturesCreated);
            DrawPropertyValueText("Textures Destroyed", "%u", settings.diagTexturesDestroyed);
            DrawPropertyValueText("Staging Uploads", "%u", settings.diagStagingUploads);
            DrawPropertyValueText("Deletion Queue Size", "%u", settings.diagDeletionQueueSize);
            DrawPropertyValueText("Frames In Flight", "%u", settings.diagFramesInFlight);
            DrawPropertyValueText("Frame Fence Wait", "%.3f ms", settings.diagFrameFenceWaitMs);
            DrawPropertyValueText("Acquire Image", "%.3f ms", settings.diagAcquireImageMs);
            DrawPropertyValueText("Present", "%.3f ms", settings.diagPresentMs);
            DrawPropertyValueText("GPU Frame", "%.3f ms", settings.diagGpuFrameMs);
            DrawPropertyValueText("CPU Frame", "%.3f ms", settings.diagCpuFrameMs);
            EndPropertyGrid();
        }
        EndInspectorSection();
    }

    if (BeginInspectorSection({"RenderSettingsFoliageStats", "Foliage Stats", nullptr, nullptr, true}))
    {
    ImGui::Text("Total Foliage Instances: %u", settings.foliageTotalInstances);
    ImGui::Text("Visible Foliage Instances: %u", settings.foliageVisibleInstances);
    ImGui::Text("Culled Foliage Instances: %u", settings.foliageCulledInstances);
    ImGui::Text("Foliage Draw Calls (Grouped): %u", settings.foliageDrawCalls);
    ImGui::Text("Foliage Batches: %u", settings.foliageBatches);
    ImGui::Text("Foliage Cells Total: %u", settings.foliageCellsTotal);
    ImGui::Text("Grass Cells Total: %u", settings.grassCellsTotal);
    ImGui::Text("Foliage Cells Visible: %u", settings.foliageCellsVisible);
    ImGui::Text("Grass Cells Visible: %u", settings.grassCellsVisible);
    ImGui::Text("Grass Cells Checked/Frame: %u", settings.grassCellsChecked);
    ImGui::Text("Dirty Foliage Cells: %u", settings.dirtyFoliageCells);
    ImGui::Text("Cell Batches Rebuilt: %u", settings.foliageCellBatchesRebuilt);
    ImGui::Text("Grass Cell Batches Rebuilt: %u", settings.grassCellBatchesRebuilt);
    ImGui::Text("Grass Instance Count: %u", settings.grassInstanceCount);
    ImGui::Text("Visible Grass Instances: %u", settings.visibleGrassInstances);
    ImGui::Text("Tree Instance Count: %u", settings.treeInstanceCount);
    ImGui::Text("Grass Draw Calls: %u", settings.grassDrawCalls);
    ImGui::Text("Grass Indirect Draw Calls: %u", settings.grassIndirectDrawCalls);
    ImGui::Text("Grass Batches Submitted: %u", settings.grassBatchesSubmitted);
    ImGui::Text("Grass Pipeline Binds: %u", settings.grassPipelineBinds);
    ImGui::Text("Grass Descriptor Binds: %u", settings.grassDescriptorBinds);
    ImGui::Text("Grass Vertex Buffer Binds: %u", settings.grassVertexBufferBinds);
    ImGui::Text("Grass Index Buffer Binds: %u", settings.grassIndexBufferBinds);
    ImGui::Text("Grass Instance Buffer Binds: %u", settings.grassInstanceBufferBinds);
    ImGui::Text("Grass Submission Instances: %u", settings.grassSubmissionInstances);
    ImGui::Text("Grass Instances Submitted: %u", settings.grassInstancesSubmitted);
    ImGui::Text("Grass Skipped By Cell Culling: %u", settings.grassInstancesSkippedByCellCulling);
    ImGui::Text("Instance Buffer Uploads This Frame: %u", settings.foliageInstanceBufferUploads);
    ImGui::Text("Grass Instance Buffer Uploads/Frame: %u", settings.grassInstanceBufferUploads);
    ImGui::Text("Upload Bytes This Frame: %llu", static_cast<unsigned long long>(settings.foliageUploadBytes));
    ImGui::Text("Grass Upload Bytes This Frame: %llu", static_cast<unsigned long long>(settings.grassUploadBytes));
    ImGui::Text("Vector Reallocations/Frame: %u", settings.foliageVectorReallocations);
    ImGui::Text("Descriptor Updates/Frame: %u", settings.foliageDescriptorUpdates);
    ImGui::Text("Material Binds/Frame: %u", settings.foliageMaterialBinds);
    ImGui::Text("Shader Binds/Frame: %u", settings.foliageShaderBinds);
    ImGui::Text("Grass Sorting Count/Frame: %u", settings.grassSortingCount);
    ImGui::Text("Grass Collision Registrations: %u", settings.grassCollisionRegistrations);
    ImGui::Text("Grass Physics/Raycast Registrations: %u", settings.grassRaycastRegistrations);
    ImGui::Text("Grass Debug Rows Drawn: %u", settings.grassDebugRowsDrawn);
    ImGui::Text("Shadow-Casting Foliage Instances: %u", settings.shadowCastingFoliageInstances);
    ImGui::Text("Foliage Shadow Draw Calls: %u", settings.foliageShadowDrawCalls);
    ImGui::Text("Grass Shadow Draw Calls: %u", settings.grassShadowDrawCalls);
    ImGui::Text("Foliage Types: %u", settings.foliageTypeCount);
    ImGui::Text("HISM Trees: %u", settings.foliageHismTreeCount);
    ImGui::Text("Total Cluster Nodes: %u", settings.foliageClusterNodeCount);
    ImGui::Text("Visible Leaf Nodes: %u", settings.foliageVisibleLeafNodes);
    ImGui::Text("Uploaded Cluster Buffers: %u", settings.foliageUploadedClusterBuffers);
    ImGui::Text("HISM Draw Calls: %u", settings.foliageHismDrawCalls);
    ImGui::Text("HISM Submitted Instances: %u", settings.foliageHismSubmittedInstances);
    ImGui::Text("Visible Clusters: %u", settings.foliageVisibleClusters);
    ImGui::Text("Dirty Clusters: %u", settings.foliageDirtyClusters);
    ImGui::Text("Rebuilt Clusters This Frame: %u", settings.foliageRebuiltClustersThisFrame);
    ImGui::Text("Uploaded Instance Buffers This Frame: %u", settings.foliageUploadedInstanceBuffersThisFrame);
    ImGui::Text("Submitted Batches: %u", settings.foliageSubmittedBatches);
    ImGui::Text("Submitted Instances: %u", settings.foliageSubmittedInstances);
    ImGui::Text("Grass Submitted Instances: %u", settings.foliageGrassSubmittedInstances);
    ImGui::Text("Tree Submitted Instances: %u", settings.foliageTreeSubmittedInstances);
    ImGui::Text("Foliage CPU Time: %.3f ms", settings.foliageCpuTimeMs);
    ImGui::Text("Cell Culling CPU: %.3f ms", settings.foliageCellCullCpuMs);
    ImGui::Text("Batch Rebuild CPU: %.3f ms", settings.foliageBatchRebuildCpuMs);
    ImGui::Text("Instance Upload CPU: %.3f ms", settings.foliageInstanceUploadCpuMs);
    ImGui::Text("Submission CPU: %.3f ms", settings.foliageSubmissionCpuMs);
    ImGui::Text("Grass Submission CPU: %.3f ms", settings.grassSubmissionCpuMs);
    ImGui::Text("HISM Cull CPU: %.3f ms", settings.foliageHismCullCpuMs);
    ImGui::Text("HISM Submit CPU: %.3f ms", settings.foliageHismSubmitCpuMs);
    ImGui::Text("Foliage Paint CPU: %.3f ms", settings.foliagePaintingCpuMs);
    ImGui::Text("Foliage Erase Query CPU: %.3f ms", settings.foliageEraseQueryCpuMs);
    ImGui::Text("Foliage GPU Time: %.3f ms", settings.foliageGpuTimeMs);
    ImGui::Text("Grass GPU Time: %.3f ms", settings.grassGpuTimeMs);
    ImGui::Text("Tree GPU Time: %.3f ms", settings.treeGpuTimeMs);
        EndInspectorSection();
    }

    ImGui::End();
    return changed;
}

bool RenderSettingsPanel::Draw(ECS::Registry& registry, bool* pOpen)
{
    return Draw(registry, nullptr, pOpen);
}

} // namespace Genesis::Editor
