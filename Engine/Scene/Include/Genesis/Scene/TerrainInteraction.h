#pragma once

/// @file TerrainInteraction.h
/// @brief Terrain query helpers for editor/runtime interaction workflows.

#include <Genesis/Core/Math/AABB.h>
#include <Genesis/Core/Math/Mat4x4.h>
#include <Genesis/Core/Math/Ray.h>
#include <Genesis/Scene/TerrainComponent.h>

#include <glm/vec2.hpp>

namespace Genesis::Scene
{

struct TerrainRaycastHit
{
    bool hit = false;

    Vec3 worldPosition = Vec3::Zero();
    Vec3 normal = Vec3::Up();

    u32 sampleX = 0;
    u32 sampleZ = 0;

    f32 distance = 0.0f;

    const TerrainChunk* chunk = nullptr;
};

[[nodiscard]] AABB ComputeChunkBounds(const TerrainComponent& terrain, const TerrainChunk& chunk);

[[nodiscard]] glm::ivec2 WorldToTerrainSample(const TerrainComponent& terrain,
                                             const glm::vec3& worldPosition);
[[nodiscard]] glm::ivec2 WorldToTerrainSample(const TerrainComponent& terrain,
                                             const Mat4x4& terrainWorldMatrix,
                                             const glm::vec3& worldPosition);

[[nodiscard]] TerrainRaycastHit RaycastTerrain(const TerrainComponent& terrain, const Ray& ray);
[[nodiscard]] TerrainRaycastHit RaycastTerrain(const TerrainComponent& terrain,
                                              const Mat4x4& terrainWorldMatrix,
                                              const Ray& ray);

} // namespace Genesis::Scene