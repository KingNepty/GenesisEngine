#pragma once

/// @file TerrainMeshGenerator.h
/// @brief Heightmap-to-mesh generation helpers for terrain rendering.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/Vec2.h>
#include <Genesis/Core/Math/Vec3.h>
#include <Genesis/Core/Math/Vec4.h>
#include <Genesis/Scene/TerrainComponent.h>

#include <vector>

namespace Genesis::Scene
{

struct TerrainVertex
{
    Vec3 position = Vec3::Zero();
    Vec3 normal = Vec3(0.0f, 1.0f, 0.0f);
    Vec4 tangent = Vec4(1.0f, 0.0f, 0.0f, 1.0f);
    Vec2 uv = Vec2::Zero();
};

struct MeshData
{
    std::vector<TerrainVertex> vertices{};
    std::vector<u32>           indices{};
};

[[nodiscard]] MeshData GenerateTerrainChunkMesh(const TerrainComponent& terrain,
                                                const TerrainChunk& chunk);
[[nodiscard]] MeshData GenerateTerrainChunkMeshLOD(const TerrainComponent& terrain,
                                                   const TerrainChunk& chunk,
                                                   u32 lodLevel);
[[nodiscard]] MeshData GenerateTerrainMesh(const TerrainComponent& terrain);

} // namespace Genesis::Scene
