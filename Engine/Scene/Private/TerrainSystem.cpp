/// @file TerrainSystem.cpp
/// @brief Dirty terrain rebuild orchestration for generated runtime terrain meshes.

#include <Genesis/Scene/TerrainSystem.h>

#include <Genesis/Scene/TerrainMeshGenerator.h>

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
#include <cstdint>
#include <cstdio>

#include <tracy/Tracy.hpp>

namespace Genesis::Scene
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Core;
static constexpr u32 kMaxChunkRebuildsPerFrame = 2u;

[[nodiscard]] static Asset::AssetHandleBase EnsureTerrainChunkMeshHandle(TerrainComponent& terrain,
                                                                         TerrainChunk& chunk,
                                                                         Asset::AssetRegistry& assetRegistry)
{
    ZoneScopedN("Terrain/EnsureChunkMeshHandle");

    if (assetRegistry.IsValid(chunk.mesh))
    {
        return chunk.mesh;
    }

    char runtimePath[128]{};
    const auto terrainAddress = static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(&terrain));
    std::snprintf(
        runtimePath,
        sizeof(runtimePath),
        "__runtime/terrain/%llx/chunk_%u_%u",
        terrainAddress,
        static_cast<unsigned int>(chunk.chunkX),
        static_cast<unsigned int>(chunk.chunkZ));

    const auto registerResult = assetRegistry.RegisterAsset<Asset::GenaRuntimeAssetTag>(StringView(runtimePath));
    if (registerResult.IsError())
    {
        return Asset::AssetHandleBase::Invalid();
    }

    chunk.mesh = registerResult.Value().ToBase();
    return chunk.mesh;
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

TerrainSystem::TerrainSystem(Asset::AssetRegistry* assetRegistry, Core::Memory::Allocator* allocator)
    : m_assetRegistry(assetRegistry)
    , m_allocator(allocator)
{
}

void TerrainSystem::SetDependencies(Asset::AssetRegistry* assetRegistry, Core::Memory::Allocator* allocator)
{
    m_assetRegistry = assetRegistry;
    m_allocator = allocator;
}

bool TerrainSystem::Update(ECS::Registry& registry, TerrainRebuildResult* outResult)
{
    ZoneScopedN("TerrainSystem/Update");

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

    ECS::Query<ECS::Write<TerrainComponent>> terrainQuery(registry);
    terrainQuery.ForEach(
        [this,
         outResult,
         &rebuiltAny,
         &rebuildBudget,
         &terrainCount,
         &pendingTerrainCount,
         &scannedChunkTotal,
         &rebuiltChunkTotal,
         &pendingChunkTotal](TerrainComponent& terrain)
    {
        ++terrainCount;
        pendingChunkTotal += terrain.pendingChunkRebuildCount;
        if (rebuildBudget == 0u || !terrain.autoRebuild || !terrain.IsValid())
        {
            return;
        }

        if (terrain.chunks.empty())
        {
            InitializeTerrainChunks(terrain);
        }

        if (terrain.pendingChunkRebuildCount == 0u || terrain.chunks.empty())
        {
            return;
        }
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
            if (!chunk.dirty && chunk.mesh.IsValid())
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
                    outResult->AddRebuiltMesh(chunk.mesh);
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
    });

    TracyPlot("TerrainSystem/Update/Terrains", static_cast<int64_t>(terrainCount));
    TracyPlot("TerrainSystem/Update/PendingTerrains", static_cast<int64_t>(pendingTerrainCount));
    TracyPlot("TerrainSystem/Update/PendingChunks", static_cast<int64_t>(pendingChunkTotal));
    TracyPlot("TerrainSystem/Update/ScannedChunks", static_cast<int64_t>(scannedChunkTotal));
    TracyPlot("TerrainSystem/Update/RebuiltChunks", static_cast<int64_t>(rebuiltChunkTotal));

    return rebuiltAny;
}

bool TerrainSystem::Update(World& world, TerrainRebuildResult* outResult)
{
    return Update(world.GetRegistry(), outResult);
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
        if (!chunk.dirty && chunk.mesh.IsValid())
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

    const MeshData meshData = GenerateTerrainChunkMesh(terrain, chunk);
    if (meshData.vertices.empty() || meshData.indices.empty())
    {
        GEN_LOG_WARN(
            kLogCategory,
            "[TerrainSystem] Terrain chunk rebuild failed for chunk (%u, %u).",
            static_cast<unsigned int>(chunk.chunkX),
            static_cast<unsigned int>(chunk.chunkZ));
        return false;
    }

    Asset::MeshPrimitiveData primitive(m_allocator);
    if (!BuildPrimitiveMeshData(meshData, m_allocator, primitive))
    {
        GEN_LOG_WARN(
            kLogCategory,
            "[TerrainSystem] Terrain chunk rebuild failed for chunk (%u, %u).",
            static_cast<unsigned int>(chunk.chunkX),
            static_cast<unsigned int>(chunk.chunkZ));
        return false;
    }

    auto bytesResult = [&primitive, this]()
    {
        ZoneScopedN("Terrain/BuildGenaMeshBytes");
        return Asset::BuildGenaMeshBytes(primitive, m_allocator);
    }();
    if (bytesResult.IsError())
    {
        GEN_LOG_WARN(
            kLogCategory,
            "[TerrainSystem] Terrain chunk rebuild failed for chunk (%u, %u).",
            static_cast<unsigned int>(chunk.chunkX),
            static_cast<unsigned int>(chunk.chunkZ));
        return false;
    }

    const Asset::AssetHandleBase handle = EnsureTerrainChunkMeshHandle(terrain, chunk, *m_assetRegistry);
    if (!handle.IsValid())
    {
        GEN_LOG_WARN(
            kLogCategory,
            "[TerrainSystem] Terrain chunk rebuild failed for chunk (%u, %u).",
            static_cast<unsigned int>(chunk.chunkX),
            static_cast<unsigned int>(chunk.chunkZ));
        return false;
    }

    const Array<u8>& bytes = bytesResult.Value();
    if (!UploadTerrainMeshBytes(*m_assetRegistry, handle, Span<const u8>(bytes.Data(), bytes.Size())))
    {
        GEN_LOG_WARN(
            kLogCategory,
            "[TerrainSystem] Terrain chunk rebuild failed for chunk (%u, %u).",
            static_cast<unsigned int>(chunk.chunkX),
            static_cast<unsigned int>(chunk.chunkZ));
        return false;
    }

    chunk.mesh = handle;
    chunk.dirty = false;
    return true;
}

} // namespace Genesis::Scene
