/// @file TerrainSharedIndexBufferCache.cpp
/// @brief Shared terrain index buffer asset cache implementation.

#include <Genesis/Scene/TerrainSharedIndexBufferCache.h>

#include <Genesis/Scene/TerrainMeshGenerator.h>
#include <Genesis/Scene/TerrainComponent.h>

#include <Genesis/Asset/AssetRegistry.h>
#include <Genesis/Asset/MeshPrimitives.h>
#include <Genesis/Asset/RuntimeAssetTags.h>
#include <Genesis/Core/Containers/Array.h>
#include <Genesis/Core/Containers/Span.h>
#include <Genesis/Core/Memory/Allocator.h>
#include <Genesis/Core/String/StringView.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <unordered_map>

namespace Genesis::Scene
{

namespace
{

struct TerrainSharedIndexCacheEntry
{
    Asset::AssetHandleBase handle = Asset::AssetHandleBase::Invalid();
    u32 indexCount = 0u;
};

struct TerrainSharedIndexRuntimeKey
{
    u32 chunkResolution = 0u;
    u32 lodLevel = 0u;
    bool useSkirts = false;

    [[nodiscard]] bool operator==(const TerrainSharedIndexRuntimeKey& other) const
    {
        return chunkResolution == other.chunkResolution
            && lodLevel == other.lodLevel
            && useSkirts == other.useSkirts;
    }
};

struct TerrainSharedIndexRuntimeKeyHasher
{
    [[nodiscard]] usize operator()(const TerrainSharedIndexRuntimeKey& key) const
    {
        usize seed = static_cast<usize>(key.chunkResolution);
        seed ^= (static_cast<usize>(key.lodLevel) + 0x9e3779b9u + (seed << 6u) + (seed >> 2u));
        seed ^= (static_cast<usize>(key.useSkirts ? 1u : 0u) + 0x9e3779b9u + (seed << 6u) + (seed >> 2u));
        return seed;
    }
};

std::unordered_map<TerrainSharedIndexRuntimeKey, TerrainSharedIndexCacheEntry, TerrainSharedIndexRuntimeKeyHasher> s_sharedIndexCache{};

[[nodiscard]] static bool UploadTerrainMeshBytes(Asset::AssetRegistry& assetRegistry,
                                                 Asset::AssetHandleBase handle,
                                                 Span<const u8> bytes)
{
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

    return assetRegistry.SetState(handle, Asset::AssetLoadState::Loaded).IsOk();
}

[[nodiscard]] static bool BuildPrimitiveMeshData(const MeshData& meshData,
                                                 Core::Memory::Allocator* allocator,
                                                 Asset::MeshPrimitiveData& outPrimitive)
{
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

[[nodiscard]] static MeshData BuildSharedIndexTemplateMesh(u32 chunkResolution, u32 lodLevel, bool useSkirts)
{
    TerrainComponent templateTerrain{};
    templateTerrain.chunkResolution = std::max(chunkResolution, 2u);
    templateTerrain.heightResolution = templateTerrain.chunkResolution;
    templateTerrain.width = static_cast<f32>(templateTerrain.chunkResolution - 1u);
    templateTerrain.length = static_cast<f32>(templateTerrain.chunkResolution - 1u);
    templateTerrain.maxHeight = 1.0f;
    templateTerrain.useLODSkirts = useSkirts;
    templateTerrain.skirtDepth = useSkirts ? 1.0f : 0.0f;
    templateTerrain.heightData.assign(
        static_cast<usize>(templateTerrain.heightResolution) * static_cast<usize>(templateTerrain.heightResolution),
        0.0f);

    TerrainChunk chunk{};
    chunk.startX = 0u;
    chunk.startZ = 0u;
    chunk.resolution = templateTerrain.chunkResolution;
    return GenerateTerrainChunkMeshLOD(
        templateTerrain,
        chunk,
        std::min(lodLevel, TerrainComponent::MaxLODLevels - 1u));
}

} // namespace

TerrainSharedIndexBufferCache::TerrainSharedIndexBufferCache(Asset::AssetRegistry* assetRegistry,
                                                             Core::Memory::Allocator* allocator)
    : m_assetRegistry(assetRegistry)
    , m_allocator(allocator)
{
}

void TerrainSharedIndexBufferCache::SetDependencies(Asset::AssetRegistry* assetRegistry,
                                                    Core::Memory::Allocator* allocator)
{
    m_assetRegistry = assetRegistry;
    m_allocator = allocator;
}

Asset::AssetHandleBase TerrainSharedIndexBufferCache::GetOrCreate(u32 chunkResolution,
                                                                  u32 lodLevel,
                                                                  bool useSkirts)
{
    if (m_assetRegistry == nullptr || m_allocator == nullptr)
    {
        return Asset::AssetHandleBase::Invalid();
    }

    TerrainSharedIndexRuntimeKey key{};
    key.chunkResolution = std::max(chunkResolution, 2u);
    key.lodLevel = std::min(lodLevel, TerrainComponent::MaxLODLevels - 1u);
    key.useSkirts = useSkirts;

    const auto existingIt = s_sharedIndexCache.find(key);
    if (existingIt != s_sharedIndexCache.end() && m_assetRegistry->IsValid(existingIt->second.handle))
    {
        return existingIt->second.handle;
    }

    char runtimePath[160]{};
    std::snprintf(
        runtimePath,
        sizeof(runtimePath),
        "__runtime/terrain/shared_indices/res_%u_lod_%u_skirts_%u",
        static_cast<unsigned int>(key.chunkResolution),
        static_cast<unsigned int>(key.lodLevel),
        static_cast<unsigned int>(key.useSkirts ? 1u : 0u));

    Asset::AssetHandleBase handle = Asset::AssetHandleBase::Invalid();
    const auto registerResult = m_assetRegistry->RegisterAsset<Asset::GenaRuntimeAssetTag>(StringView(runtimePath));
    if (registerResult.IsError())
    {
        return Asset::AssetHandleBase::Invalid();
    }
    handle = registerResult.Value().ToBase();
    if (!handle.IsValid())
    {
        return Asset::AssetHandleBase::Invalid();
    }

    const MeshData templateMesh = BuildSharedIndexTemplateMesh(
        key.chunkResolution,
        key.lodLevel,
        key.useSkirts);
    if (templateMesh.vertices.empty() || templateMesh.indices.empty())
    {
        return Asset::AssetHandleBase::Invalid();
    }

    Asset::MeshPrimitiveData primitive(m_allocator);
    if (!BuildPrimitiveMeshData(templateMesh, m_allocator, primitive))
    {
        return Asset::AssetHandleBase::Invalid();
    }

    auto bytesResult = Asset::BuildGenaMeshBytes(primitive, m_allocator);
    if (bytesResult.IsError())
    {
        return Asset::AssetHandleBase::Invalid();
    }

    const Array<u8>& bytes = bytesResult.Value();
    if (!UploadTerrainMeshBytes(*m_assetRegistry, handle, Span<const u8>(bytes.Data(), bytes.Size())))
    {
        return Asset::AssetHandleBase::Invalid();
    }

    s_sharedIndexCache[key] = TerrainSharedIndexCacheEntry{
        .handle = handle,
        .indexCount = static_cast<u32>(templateMesh.indices.size()),
    };
    return handle;
}

} // namespace Genesis::Scene
