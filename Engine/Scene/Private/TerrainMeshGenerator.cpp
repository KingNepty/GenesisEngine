/// @file TerrainMeshGenerator.cpp
/// @brief Heightmap-backed terrain mesh generation helpers.

#include <Genesis/Scene/TerrainMeshGenerator.h>

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>

#include <tracy/Tracy.hpp>

namespace Genesis::Scene
{

namespace
{
[[nodiscard]] static u32 GetChunkStep(const TerrainComponent& terrain)
{
    return std::max(terrain.chunkResolution, 2u) - 1u;
}

[[nodiscard]] static u32 GetChunkResolutionX(const TerrainComponent& terrain, const TerrainChunk& chunk)
{
    if (!terrain.IsValid() || chunk.startX >= terrain.heightResolution)
    {
        return 0;
    }

    return std::min(std::max(chunk.resolution, 2u), terrain.heightResolution - chunk.startX);
}

[[nodiscard]] static u32 GetChunkResolutionZ(const TerrainComponent& terrain, const TerrainChunk& chunk)
{
    if (!terrain.IsValid() || chunk.startZ >= terrain.heightResolution)
    {
        return 0;
    }

    return std::min(std::max(chunk.resolution, 2u), terrain.heightResolution - chunk.startZ);
}

[[nodiscard]] static u32 GetChunkEndX(const TerrainComponent& terrain, const TerrainChunk& chunk)
{
    const u32 resolutionX = GetChunkResolutionX(terrain, chunk);
    if (resolutionX == 0)
    {
        return chunk.startX;
    }

    return chunk.startX + resolutionX - 1u;
}

[[nodiscard]] static u32 GetChunkEndZ(const TerrainComponent& terrain, const TerrainChunk& chunk)
{
    const u32 resolutionZ = GetChunkResolutionZ(terrain, chunk);
    if (resolutionZ == 0)
    {
        return chunk.startZ;
    }

    return chunk.startZ + resolutionZ - 1u;
}

[[nodiscard]] static Vec3 BuildTerrainSamplePosition(const TerrainComponent& terrain, u32 sampleX, u32 sampleZ)
{
    const f32 denom = static_cast<f32>(terrain.heightResolution - 1u);
    const f32 u = static_cast<f32>(sampleX) / denom;
    const f32 v = static_cast<f32>(sampleZ) / denom;
    return Vec3(
        u * terrain.width,
        terrain.GetWorldHeight(sampleX, sampleZ),
        v * terrain.length);
}

[[nodiscard]] static Vec3 ComputeTerrainSampleNormal(const TerrainComponent& terrain, u32 sampleX, u32 sampleZ)
{
    const u32 maxIndex = terrain.heightResolution - 1u;
    const u32 leftX = (sampleX > 0u) ? (sampleX - 1u) : sampleX;
    const u32 rightX = std::min(sampleX + 1u, maxIndex);
    const u32 downZ = (sampleZ > 0u) ? (sampleZ - 1u) : sampleZ;
    const u32 upZ = std::min(sampleZ + 1u, maxIndex);

    const Vec3 left = BuildTerrainSamplePosition(terrain, leftX, sampleZ);
    const Vec3 right = BuildTerrainSamplePosition(terrain, rightX, sampleZ);
    const Vec3 down = BuildTerrainSamplePosition(terrain, sampleX, downZ);
    const Vec3 up = BuildTerrainSamplePosition(terrain, sampleX, upZ);

    const glm::vec3 dx = right - left;
    const glm::vec3 dz = up - down;
    glm::vec3 normal = glm::cross(dz, dx);
    const f32 lengthSq = glm::dot(normal, normal);
    if (lengthSq <= 1e-12f)
    {
        return Vec3(0.0f, 1.0f, 0.0f);
    }

    return Vec3(normal / std::sqrt(lengthSq));
}

} // namespace

void InitializeTerrainChunks(TerrainComponent& terrain)
{
    ZoneScopedN("Terrain/InitializeChunks");

    terrain.chunkResolution = std::max(terrain.chunkResolution, 2u);
    terrain.chunks.clear();
    terrain.pendingChunkRebuildCount = 0u;
    terrain.nextChunkRebuildIndex = 0u;

    if (!terrain.IsValid())
    {
        return;
    }

    const u32 step = GetChunkStep(terrain);
    const u32 chunkAxisCount = (terrain.heightResolution > 1u)
        ? ((terrain.heightResolution - 1u + step - 1u) / step)
        : 0u;
    terrain.chunks.reserve(static_cast<usize>(chunkAxisCount) * static_cast<usize>(chunkAxisCount));

    for (u32 chunkZ = 0; chunkZ < chunkAxisCount; ++chunkZ)
    {
        for (u32 chunkX = 0; chunkX < chunkAxisCount; ++chunkX)
        {
            TerrainChunk chunk{};
            chunk.chunkX = chunkX;
            chunk.chunkZ = chunkZ;
            chunk.startX = chunkX * step;
            chunk.startZ = chunkZ * step;
            chunk.resolution = terrain.chunkResolution;
            chunk.mesh = Asset::AssetHandleBase::Invalid();
            chunk.dirty = true;
            terrain.chunks.push_back(chunk);
        }
    }

    terrain.pendingChunkRebuildCount = static_cast<u32>(terrain.chunks.size());
}

void MarkChunksDirty(TerrainComponent& terrain, u32 minX, u32 minZ, u32 maxX, u32 maxZ)
{
    ZoneScopedN("Terrain/MarkChunksDirty");

    if (!terrain.IsValid())
    {
        return;
    }

    if (terrain.chunks.empty())
    {
        InitializeTerrainChunks(terrain);
    }

    if (terrain.chunks.empty())
    {
        return;
    }

    if (minX > maxX)
    {
        std::swap(minX, maxX);
    }
    if (minZ > maxZ)
    {
        std::swap(minZ, maxZ);
    }

    const u32 maxSampleIndex = terrain.heightResolution - 1u;
    minX = std::min(minX, maxSampleIndex);
    minZ = std::min(minZ, maxSampleIndex);
    maxX = std::min(maxX, maxSampleIndex);
    maxZ = std::min(maxZ, maxSampleIndex);

    minX = (minX > 0u) ? (minX - 1u) : 0u;
    minZ = (minZ > 0u) ? (minZ - 1u) : 0u;
    maxX = std::min(maxX + 1u, maxSampleIndex);
    maxZ = std::min(maxZ + 1u, maxSampleIndex);

    bool prioritizedEditedChunk = false;
    usize prioritizedChunkIndex = 0u;
    for (usize chunkIndex = 0u; chunkIndex < terrain.chunks.size(); ++chunkIndex)
    {
        TerrainChunk& chunk = terrain.chunks[chunkIndex];
        const u32 chunkMinX = chunk.startX;
        const u32 chunkMinZ = chunk.startZ;
        const u32 chunkMaxX = GetChunkEndX(terrain, chunk);
        const u32 chunkMaxZ = GetChunkEndZ(terrain, chunk);
        const bool overlaps = !(chunkMaxX < minX || maxX < chunkMinX || chunkMaxZ < minZ || maxZ < chunkMinZ);
        if (overlaps)
        {
            if (!chunk.dirty)
            {
                ++terrain.pendingChunkRebuildCount;
            }
            chunk.dirty = true;

            if (!prioritizedEditedChunk)
            {
                prioritizedEditedChunk = true;
                prioritizedChunkIndex = chunkIndex;
            }
        }
    }

    if (prioritizedEditedChunk)
    {
        terrain.nextChunkRebuildIndex = static_cast<u32>(prioritizedChunkIndex);
    }
}

void MarkAllChunksDirty(TerrainComponent& terrain)
{
    ZoneScopedN("Terrain/MarkAllChunksDirty");

    if (terrain.chunks.empty() && terrain.IsValid())
    {
        InitializeTerrainChunks(terrain);
        return;
    }

    for (TerrainChunk& chunk : terrain.chunks)
    {
        chunk.dirty = true;
    }
    terrain.pendingChunkRebuildCount = static_cast<u32>(terrain.chunks.size());
    terrain.nextChunkRebuildIndex = 0u;
}

MeshData GenerateTerrainChunkMesh(const TerrainComponent& terrain, const TerrainChunk& chunk)
{
    ZoneScopedN("Terrain/GenerateChunkMesh");

    MeshData mesh{};

    if (!terrain.IsValid() || terrain.heightResolution < 2u)
    {
        return mesh;
    }

    const u32 resolutionX = GetChunkResolutionX(terrain, chunk);
    const u32 resolutionZ = GetChunkResolutionZ(terrain, chunk);
    if (resolutionX < 2u || resolutionZ < 2u)
    {
        return mesh;
    }

    const usize vertexCount = static_cast<usize>(resolutionX) * static_cast<usize>(resolutionZ);
    const usize quadCount = static_cast<usize>(resolutionX - 1u) * static_cast<usize>(resolutionZ - 1u);
    const usize indexCount = quadCount * 6u;
    const f32 denom = static_cast<f32>(terrain.heightResolution - 1u);
    ZoneValue(static_cast<uint64_t>(vertexCount));
    TracyPlot("Terrain/GenerateChunkMesh/Vertices", static_cast<int64_t>(vertexCount));
    TracyPlot("Terrain/GenerateChunkMesh/Indices", static_cast<int64_t>(indexCount));

    mesh.vertices.resize(vertexCount);
    mesh.indices.reserve(indexCount);

    for (u32 localZ = 0; localZ < resolutionZ; ++localZ)
    {
        for (u32 localX = 0; localX < resolutionX; ++localX)
        {
            const u32 sampleX = chunk.startX + localX;
            const u32 sampleZ = chunk.startZ + localZ;
            const f32 u = static_cast<f32>(sampleX) / denom;
            const f32 v = static_cast<f32>(sampleZ) / denom;
            const usize vertexIndex = static_cast<usize>(localZ) * static_cast<usize>(resolutionX) + static_cast<usize>(localX);

            TerrainVertex& vertex = mesh.vertices[vertexIndex];
            vertex.position = Vec3(
                u * terrain.width,
                terrain.GetWorldHeight(sampleX, sampleZ),
                v * terrain.length);
            vertex.normal = ComputeTerrainSampleNormal(terrain, sampleX, sampleZ);
            vertex.tangent = Vec4(1.0f, 0.0f, 0.0f, 1.0f);
            vertex.uv = Vec2(u, v);
        }
    }

    for (u32 z = 0; z < resolutionZ - 1u; ++z)
    {
        for (u32 x = 0; x < resolutionX - 1u; ++x)
        {
            const u32 v0 = z * resolutionX + x;
            const u32 v1 = v0 + 1u;
            const u32 v2 = (z + 1u) * resolutionX + x;
            const u32 v3 = v2 + 1u;

            mesh.indices.push_back(v0);
            mesh.indices.push_back(v2);
            mesh.indices.push_back(v1);

            mesh.indices.push_back(v1);
            mesh.indices.push_back(v2);
            mesh.indices.push_back(v3);
        }
    }

    return mesh;
}

MeshData GenerateTerrainMesh(const TerrainComponent& terrain)
{
    TerrainChunk wholeTerrain{};
    wholeTerrain.startX = 0u;
    wholeTerrain.startZ = 0u;
    wholeTerrain.resolution = terrain.heightResolution;
    return GenerateTerrainChunkMesh(terrain, wholeTerrain);
}

} // namespace Genesis::Scene
