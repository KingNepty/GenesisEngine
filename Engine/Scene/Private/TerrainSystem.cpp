/// @file TerrainSystem.cpp
/// @brief Dirty terrain rebuild orchestration for generated runtime terrain meshes.

#include <Genesis/Scene/TerrainSystem.h>

#include <Genesis/Scene/TerrainMeshGenerator.h>
#include <Genesis/Scene/TerrainInteraction.h>
#include <Genesis/Scene/LodSelection.h>

#include <Genesis/Asset/AssetRegistry.h>
#include <Genesis/Asset/MeshPrimitives.h>
#include <Genesis/Asset/RuntimeAssetTags.h>
#include <Genesis/Core/Containers/Array.h>
#include <Genesis/Core/Containers/Span.h>
#include <Genesis/Core/Log/Log.h>
#include <Genesis/Core/Memory/Allocator.h>
#include <Genesis/Core/String/StringView.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/Scene/World.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <vector>

#include <glm/geometric.hpp>

#include <tracy/Tracy.hpp>

namespace Genesis::Scene
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Core;
static constexpr u32 kMaxChunkRebuildsPerFrame = 2u;

[[nodiscard]] static Asset::AssetHandleBase EnsureTerrainChunkMeshHandle(TerrainComponent& terrain,
                                                                         TerrainChunk& chunk,
                                                                         u32 lodLevel,
                                                                         Asset::AssetRegistry& assetRegistry)
{
    ZoneScopedN("Terrain/EnsureChunkMeshHandle");

    const u32 clampedLod = std::min(lodLevel, TerrainComponent::MaxLODLevels - 1u);
    Asset::AssetHandleBase& lodMeshHandle = chunk.lodMeshes[clampedLod];
    if (assetRegistry.IsValid(lodMeshHandle))
    {
        return lodMeshHandle;
    }

    char runtimePath[128]{};
    const auto terrainAddress = static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(&terrain));
    std::snprintf(
        runtimePath,
        sizeof(runtimePath),
        "__runtime/terrain/%llx/chunk_%u_%u_lod_%u",
        terrainAddress,
        static_cast<unsigned int>(chunk.chunkX),
        static_cast<unsigned int>(chunk.chunkZ),
        static_cast<unsigned int>(clampedLod));

    const auto registerResult = assetRegistry.RegisterAsset<Asset::GenaRuntimeAssetTag>(StringView(runtimePath));
    if (registerResult.IsError())
    {
        return Asset::AssetHandleBase::Invalid();
    }

    lodMeshHandle = registerResult.Value().ToBase();
    return lodMeshHandle;
}

[[nodiscard]] static bool AreAllChunkLodMeshesValid(const TerrainChunk& chunk)
{
    for (u32 lodIndex = 0u; lodIndex < TerrainComponent::MaxLODLevels; ++lodIndex)
    {
        if (!chunk.lodMeshes[lodIndex].IsValid())
        {
            return false;
        }
    }

    return true;
}

[[nodiscard]] static bool UploadTerrainMeshBytes(Asset::AssetRegistry& assetRegistry,
                                                 Asset::AssetHandleBase handle,
                                                 Span<const u8> bytes)
{
    ZoneScopedN("Terrain/UploadMeshBytes");
    ZoneValue(static_cast<uint64_t>(bytes.Size()));
    TracyPlot("Terrain/UploadMeshBytes/Bytes", static_cast<int64_t>(bytes.Size()));

    const auto stateResult = assetRegistry.GetState(handle);
    if (stateResult.IsError())
    {
        return false;
    }

    const Asset::AssetLoadState state = stateResult.Value();
    if (state == Asset::AssetLoadState::Loading)
    {
        return false;
    }

    if (state != Asset::AssetLoadState::Unloaded)
    {
        if (assetRegistry.SetState(handle, Asset::AssetLoadState::Unloaded).IsError())
        {
            return false;
        }
    }

    if (assetRegistry.SetState(handle, Asset::AssetLoadState::Loading).IsError())
    {
        return false;
    }

    if (assetRegistry.SetBinaryData(handle, bytes).IsError())
    {
        static_cast<void>(assetRegistry.SetState(handle, Asset::AssetLoadState::Failed));
        return false;
    }

    if (assetRegistry.SetState(handle, Asset::AssetLoadState::Loaded).IsError())
    {
        return false;
    }

    return true;
}

[[nodiscard]] static bool BuildPrimitiveMeshData(const MeshData& meshData,
                                                 Core::Memory::Allocator* allocator,
                                                 Asset::MeshPrimitiveData& outPrimitive)
{
    ZoneScopedN("Terrain/BuildPrimitiveMeshData");
    ZoneValue(static_cast<uint64_t>(meshData.vertices.size()));

    if (allocator == nullptr || meshData.vertices.empty() || meshData.indices.empty())
    {
        return false;
    }

    outPrimitive.vertices.Reserve(meshData.vertices.size());
    for (const TerrainVertex& vertex : meshData.vertices)
    {
        outPrimitive.vertices.PushBack(Asset::MeshPrimitiveVertex{
            .px = vertex.position.x,
            .py = vertex.position.y,
            .pz = vertex.position.z,
            .nx = vertex.normal.x,
            .ny = vertex.normal.y,
            .nz = vertex.normal.z,
            .u = vertex.uv.x,
            .v = vertex.uv.y,
            .tx = vertex.tangent.x,
            .ty = vertex.tangent.y,
            .tz = vertex.tangent.z,
            .tw = vertex.tangent.w,
        });
    }

    outPrimitive.indices.Reserve(meshData.indices.size());
    for (u32 index : meshData.indices)
    {
        outPrimitive.indices.PushBack(index);
    }

    return true;
}

} // namespace

u32 ComputeTerrainChunkLOD(const TerrainComponent& terrain,
                          const TerrainChunk& chunk,
                          const glm::vec3& cameraPosition)
{
    if (!terrain.enableLOD)
    {
        return 0u;
    }

    const u32 maxLod = TerrainComponent::MaxLODLevels - 1u;
    const u32 currentLod = std::min(chunk.currentLOD, maxLod);
    if (!chunk.bounds.IsValid())
    {
        return currentLod;
    }

    const f32 distanceToChunk = glm::length(cameraPosition - chunk.bounds.Center());
    const f32 hysteresis = std::max(terrain.lodHysteresis, 0.0f);

    std::vector<float> lodDistances{};
    lodDistances.reserve(TerrainComponent::MaxLODLevels);
    for (u32 lodIndex = 0u; lodIndex < TerrainComponent::MaxLODLevels; ++lodIndex)
    {
        lodDistances.push_back(terrain.lodDistances[lodIndex]);
    }

    return SelectLODByDistance(lodDistances, distanceToChunk, currentLod, hysteresis);
}

void ClampTerrainNeighborLODs(TerrainComponent& terrain)
{
    if (terrain.chunks.empty())
    {
        return;
    }

    u32 maxChunkX = 0u;
    u32 maxChunkZ = 0u;
    for (const TerrainChunk& chunk : terrain.chunks)
    {
        maxChunkX = std::max(maxChunkX, chunk.chunkX);
        maxChunkZ = std::max(maxChunkZ, chunk.chunkZ);
    }

    const usize axisWidth = static_cast<usize>(maxChunkX) + 1u;
    const usize axisHeight = static_cast<usize>(maxChunkZ) + 1u;
    std::vector<i32> chunkIndexByCoord(axisWidth * axisHeight, -1);
    for (usize chunkIndex = 0u; chunkIndex < terrain.chunks.size(); ++chunkIndex)
    {
        const TerrainChunk& chunk = terrain.chunks[chunkIndex];
        const usize packedIndex = static_cast<usize>(chunk.chunkZ) * axisWidth + static_cast<usize>(chunk.chunkX);
        if (packedIndex < chunkIndexByCoord.size())
        {
            chunkIndexByCoord[packedIndex] = static_cast<i32>(chunkIndex);
        }
    }

    const auto findChunkIndex = [&](i32 chunkX, i32 chunkZ) -> i32
    {
        if (chunkX < 0 || chunkZ < 0)
        {
            return -1;
        }

        const usize x = static_cast<usize>(chunkX);
        const usize z = static_cast<usize>(chunkZ);
        if (x >= axisWidth || z >= axisHeight)
        {
            return -1;
        }

        return chunkIndexByCoord[z * axisWidth + x];
    };

    bool changed = true;
    u32 iterationCount = 0u;
    const u32 maxIterations = static_cast<u32>(terrain.chunks.size()) * 2u;
    while (changed && iterationCount < maxIterations)
    {
        changed = false;
        ++iterationCount;

        for (TerrainChunk& chunk : terrain.chunks)
        {
            const i32 chunkX = static_cast<i32>(chunk.chunkX);
            const i32 chunkZ = static_cast<i32>(chunk.chunkZ);

            const i32 neighborIndices[4] = {
                findChunkIndex(chunkX - 1, chunkZ),
                findChunkIndex(chunkX + 1, chunkZ),
                findChunkIndex(chunkX, chunkZ - 1),
                findChunkIndex(chunkX, chunkZ + 1),
            };

            for (i32 neighborIndex : neighborIndices)
            {
                if (neighborIndex < 0)
                {
                    continue;
                }

                TerrainChunk& neighbor = terrain.chunks[static_cast<usize>(neighborIndex)];
                const i32 lodDelta = static_cast<i32>(chunk.targetLOD) - static_cast<i32>(neighbor.targetLOD);
                if (lodDelta > 1)
                {
                    chunk.targetLOD = neighbor.targetLOD + 1u;
                    changed = true;
                }
                else if (lodDelta < -1)
                {
                    neighbor.targetLOD = chunk.targetLOD + 1u;
                    changed = true;
                }
            }
        }
    }
}

TerrainSystem::TerrainSystem(Asset::AssetRegistry* assetRegistry, Core::Memory::Allocator* allocator)
    : m_assetRegistry(assetRegistry)
    , m_allocator(allocator)
    , m_sharedIndexBufferCache(assetRegistry, allocator)
{
}

void TerrainSystem::SetDependencies(Asset::AssetRegistry* assetRegistry, Core::Memory::Allocator* allocator)
{
    m_assetRegistry = assetRegistry;
    m_allocator = allocator;
    m_sharedIndexBufferCache.SetDependencies(assetRegistry, allocator);
}

bool TerrainSystem::Update(ECS::Registry& registry,
                           TerrainRebuildResult* outResult,
                           const Vec3* cameraPosition)
{
    ZoneScopedN("TerrainSystem/Update");
    const auto updateStart = std::chrono::steady_clock::now();

    if (m_assetRegistry == nullptr || m_allocator == nullptr)
    {
        return false;
    }

    bool rebuiltAny = false;
    u32 rebuildBudget = kMaxChunkRebuildsPerFrame;
    u32 terrainCount = 0u;
    u32 pendingTerrainCount = 0u;
    u32 scannedChunkTotal = 0u;
    u32 rebuiltChunkTotal = 0u;
    u32 pendingChunkTotal = 0u;
    u32 maxScannedChunksPerTerrain = 0u;
    u32 maxPendingChunksPerTerrain = 0u;

    ECS::Query<ECS::Write<TerrainComponent>> terrainQuery(registry);
    terrainQuery.ForEach(
        [this,
         cameraPosition,
         outResult,
         &rebuiltAny,
         &rebuildBudget,
         &terrainCount,
         &pendingTerrainCount,
         &scannedChunkTotal,
         &rebuiltChunkTotal,
         &pendingChunkTotal,
         &maxScannedChunksPerTerrain,
         &maxPendingChunksPerTerrain](TerrainComponent& terrain)
    {
        ++terrainCount;
        maxPendingChunksPerTerrain = std::max(maxPendingChunksPerTerrain, terrain.pendingChunkRebuildCount);
        pendingChunkTotal += terrain.pendingChunkRebuildCount;
        if (!terrain.IsValid())
        {
            return;
        }

        if (terrain.chunks.empty())
        {
            InitializeTerrainChunks(terrain);
        }

        if (rebuildBudget > 0u && terrain.autoRebuild)
        {
            if (terrain.pendingChunkRebuildCount > 0u && !terrain.chunks.empty())
            {
                ++pendingTerrainCount;

                if (terrain.nextChunkRebuildIndex >= terrain.chunks.size())
                {
                    terrain.nextChunkRebuildIndex = 0u;
                }

                u32 scannedChunkCount = 0u;
                const u32 chunkCount = static_cast<u32>(terrain.chunks.size());
                bool foundPendingChunk = false;
                while (rebuildBudget > 0u
                    && terrain.pendingChunkRebuildCount > 0u
                    && scannedChunkCount < chunkCount)
                {
                    const usize seedChunkIndex = terrain.nextChunkRebuildIndex;
                    TerrainChunk& chunk = terrain.chunks[seedChunkIndex];
                    terrain.nextChunkRebuildIndex = (terrain.nextChunkRebuildIndex + 1u) % chunkCount;
                    ++scannedChunkCount;
                    ++scannedChunkTotal;
                    if (!chunk.dirty && AreAllChunkLodMeshesValid(chunk))
                    {
                        continue;
                    }

                    foundPendingChunk = true;
                    chunk.dirty = true;
                    if (RebuildTerrainChunk(terrain, chunk))
                    {
                        rebuiltAny = true;
                        if (outResult != nullptr)
                        {
                            for (u32 lodIndex = 0u; lodIndex < TerrainComponent::MaxLODLevels; ++lodIndex)
                            {
                                outResult->AddRebuiltMesh(chunk.lodMeshes[lodIndex]);
                            }
                        }
                        if (terrain.pendingChunkRebuildCount > 0u)
                        {
                            --terrain.pendingChunkRebuildCount;
                        }
                        --rebuildBudget;
                        ++rebuiltChunkTotal;
                    }
                }

                if (!foundPendingChunk && scannedChunkCount == chunkCount)
                {
                    terrain.pendingChunkRebuildCount = 0u;
                }

                maxScannedChunksPerTerrain = std::max(maxScannedChunksPerTerrain, scannedChunkCount);
            }
        }

        if (terrain.chunks.empty())
        {
            return;
        }

        if (cameraPosition != nullptr)
        {
            for (TerrainChunk& chunk : terrain.chunks)
            {
                chunk.targetLOD = ComputeTerrainChunkLOD(terrain, chunk, *cameraPosition);
            }
            ClampTerrainNeighborLODs(terrain);
            for (TerrainChunk& chunk : terrain.chunks)
            {
                chunk.currentLOD = std::min(chunk.targetLOD, TerrainComponent::MaxLODLevels - 1u);
            }
        }
        else
        {
            for (TerrainChunk& chunk : terrain.chunks)
            {
                chunk.targetLOD = std::min(chunk.currentLOD, TerrainComponent::MaxLODLevels - 1u);
            }
        }
    });

    const auto updateEnd = std::chrono::steady_clock::now();
    const auto updateCpuUs =
        std::chrono::duration_cast<std::chrono::microseconds>(updateEnd - updateStart).count();

    TracyPlot("TerrainSystem/Update/Terrains", static_cast<int64_t>(terrainCount));
    TracyPlot("TerrainSystem/Update/PendingTerrains", static_cast<int64_t>(pendingTerrainCount));
    TracyPlot("TerrainSystem/Update/PendingChunks", static_cast<int64_t>(pendingChunkTotal));
    TracyPlot("TerrainSystem/Update/ScannedChunks", static_cast<int64_t>(scannedChunkTotal));
    TracyPlot("TerrainSystem/Update/RebuiltChunks", static_cast<int64_t>(rebuiltChunkTotal));
    TracyPlot("TerrainSystem/Update/MaxScannedChunksPerTerrain", static_cast<int64_t>(maxScannedChunksPerTerrain));
    TracyPlot("TerrainSystem/Update/MaxPendingChunksPerTerrain", static_cast<int64_t>(maxPendingChunksPerTerrain));
    TracyPlot("TerrainSystem/Update/CpuUs", static_cast<int64_t>(updateCpuUs));

    return rebuiltAny;
}

bool TerrainSystem::Update(World& world,
                           TerrainRebuildResult* outResult,
                           const Vec3* cameraPosition)
{
    return Update(world.GetRegistry(), outResult, cameraPosition);
}

bool TerrainSystem::RebuildTerrainMesh(TerrainComponent& terrain)
{
    ZoneScopedN("TerrainSystem/RebuildTerrainMesh");

    if (m_assetRegistry == nullptr || m_allocator == nullptr)
    {
        GEN_LOG_WARN(kLogCategory, "[TerrainSystem] Terrain rebuild failed: missing asset registry or allocator.");
        return false;
    }

    if (!terrain.IsValid() || terrain.heightResolution < 2u)
    {
        GEN_LOG_WARN(kLogCategory, "[TerrainSystem] Terrain rebuild failed: terrain data is invalid.");
        return false;
    }

    if (terrain.chunks.empty())
    {
        InitializeTerrainChunks(terrain);
    }

    MarkAllChunksDirty(terrain);

    bool rebuiltAny = false;
    bool allSucceeded = !terrain.chunks.empty();
    for (TerrainChunk& chunk : terrain.chunks)
    {
        if (!chunk.dirty && AreAllChunkLodMeshesValid(chunk))
        {
            continue;
        }

        if (!RebuildTerrainChunk(terrain, chunk))
        {
            allSucceeded = false;
            continue;
        }

        if (terrain.pendingChunkRebuildCount > 0u)
        {
            --terrain.pendingChunkRebuildCount;
        }
        rebuiltAny = true;
    }

    if (allSucceeded)
    {
        terrain.pendingChunkRebuildCount = 0u;
        terrain.nextChunkRebuildIndex = 0u;
    }

    return rebuiltAny && allSucceeded;
}

bool TerrainSystem::RebuildTerrainChunk(TerrainComponent& terrain, TerrainChunk& chunk)
{
    ZoneScopedN("TerrainSystem/RebuildTerrainChunk");
    const auto rebuildStart = std::chrono::steady_clock::now();

    if (m_assetRegistry == nullptr || m_allocator == nullptr)
    {
        GEN_LOG_WARN(kLogCategory, "[TerrainSystem] Terrain chunk rebuild failed: missing asset registry or allocator.");
        return false;
    }

    if (!terrain.IsValid() || terrain.heightResolution < 2u)
    {
        GEN_LOG_WARN(kLogCategory, "[TerrainSystem] Terrain chunk rebuild failed: terrain data is invalid.");
        return false;
    }

    usize totalVertexCount = 0u;
    usize totalIndexCount = 0u;
    usize totalUploadBytes = 0u;
    int64_t meshGenAccumUs = 0;
    int64_t primitiveBuildAccumUs = 0;
    int64_t genaBuildAccumUs = 0;
    int64_t uploadAccumUs = 0;

    bool generatedAllLods = true;
    for (u32 lodIndex = 0u; lodIndex < TerrainComponent::MaxLODLevels; ++lodIndex)
    {
        const auto meshGenStart = std::chrono::steady_clock::now();
        const MeshData meshData = GenerateTerrainChunkMeshLOD(terrain, chunk, lodIndex);
        const auto meshGenEnd = std::chrono::steady_clock::now();
        meshGenAccumUs += std::chrono::duration_cast<std::chrono::microseconds>(meshGenEnd - meshGenStart).count();
        if (meshData.vertices.empty() || meshData.indices.empty())
        {
            generatedAllLods = false;
            break;
        }

        const Asset::AssetHandleBase sharedIndexHandle = m_sharedIndexBufferCache.GetOrCreate(
            chunk.resolution,
            lodIndex,
            terrain.useLODSkirts);
        if (!sharedIndexHandle.IsValid())
        {
            generatedAllLods = false;
            break;
        }
        chunk.lodSharedIndexBuffers[lodIndex] = sharedIndexHandle;

        totalVertexCount += meshData.vertices.size();
        totalIndexCount += meshData.indices.size();

        Asset::MeshPrimitiveData primitive(m_allocator);
        const auto primitiveBuildStart = std::chrono::steady_clock::now();
        if (!BuildPrimitiveMeshData(meshData, m_allocator, primitive))
        {
            generatedAllLods = false;
            break;
        }
        const auto primitiveBuildEnd = std::chrono::steady_clock::now();
        primitiveBuildAccumUs += std::chrono::duration_cast<std::chrono::microseconds>(primitiveBuildEnd - primitiveBuildStart).count();

        const auto genaBuildStart = std::chrono::steady_clock::now();
        auto bytesResult = [&primitive, this]()
        {
            ZoneScopedN("Terrain/BuildGenaMeshBytes");
            return Asset::BuildGenaMeshBytes(primitive, m_allocator);
        }();
        const auto genaBuildEnd = std::chrono::steady_clock::now();
        genaBuildAccumUs += std::chrono::duration_cast<std::chrono::microseconds>(genaBuildEnd - genaBuildStart).count();
        if (bytesResult.IsError())
        {
            generatedAllLods = false;
            break;
        }

        const Asset::AssetHandleBase handle = EnsureTerrainChunkMeshHandle(terrain, chunk, lodIndex, *m_assetRegistry);
        if (!handle.IsValid())
        {
            generatedAllLods = false;
            break;
        }

        const Array<u8>& bytes = bytesResult.Value();
        totalUploadBytes += bytes.Size();
        const auto uploadStart = std::chrono::steady_clock::now();
        if (!UploadTerrainMeshBytes(*m_assetRegistry, handle, Span<const u8>(bytes.Data(), bytes.Size())))
        {
            generatedAllLods = false;
            break;
        }
        const auto uploadEnd = std::chrono::steady_clock::now();
        uploadAccumUs += std::chrono::duration_cast<std::chrono::microseconds>(uploadEnd - uploadStart).count();

        chunk.lodMeshes[lodIndex] = handle;
    }

    if (!generatedAllLods)
    {
        GEN_LOG_WARN(
            kLogCategory,
            "[TerrainSystem] Terrain chunk rebuild failed for chunk (%u, %u).",
            static_cast<unsigned int>(chunk.chunkX),
            static_cast<unsigned int>(chunk.chunkZ));
        return false;
    }

    chunk.bounds = ComputeChunkBounds(terrain, chunk);
    if (chunk.bounds.IsValid() && terrain.useLODSkirts && terrain.skirtDepth > 0.0f)
    {
        chunk.bounds.min.y -= terrain.skirtDepth;
    }
    chunk.currentLOD = std::min(chunk.currentLOD, TerrainComponent::MaxLODLevels - 1u);
    chunk.targetLOD = chunk.currentLOD;

    const auto rebuildEnd = std::chrono::steady_clock::now();
    const auto rebuildUs =
        std::chrono::duration_cast<std::chrono::microseconds>(rebuildEnd - rebuildStart).count();

    TracyPlot("TerrainSystem/RebuildChunk/MeshGenUs", meshGenAccumUs);
    TracyPlot("TerrainSystem/RebuildChunk/BuildPrimitiveUs", primitiveBuildAccumUs);
    TracyPlot("TerrainSystem/RebuildChunk/BuildGenaUs", genaBuildAccumUs);
    TracyPlot("TerrainSystem/RebuildChunk/UploadUs", uploadAccumUs);
    TracyPlot("TerrainSystem/RebuildChunk/TotalUs", static_cast<int64_t>(rebuildUs));
    TracyPlot("TerrainSystem/RebuildChunk/VertexCount", static_cast<int64_t>(totalVertexCount));
    TracyPlot("TerrainSystem/RebuildChunk/IndexCount", static_cast<int64_t>(totalIndexCount));
    TracyPlot("TerrainSystem/RebuildChunk/UploadBytes", static_cast<int64_t>(totalUploadBytes));

    chunk.dirty = false;
    return true;
}

} // namespace Genesis::Scene
