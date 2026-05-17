#pragma once

/// @file TerrainInteraction.h
/// @brief Terrain query helpers for editor/runtime interaction workflows.

#include <Genesis/Core/Math/AABB.h>
#include <Genesis/Core/Math/Mat4x4.h>
#include <Genesis/Core/Math/Ray.h>
#include <Genesis/ECS/Entity.h>
#include <Genesis/Scene/TerrainComponent.h>

#include <glm/vec2.hpp>

namespace Genesis::ECS
{
class Registry;
}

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

struct FoliageSurfaceHit
{
    bool hit = false;

    FoliageSurfaceType surfaceType = FoliageSurfaceType::Terrain;
    ECS::Entity entity = ECS::Entity::Invalid();

    glm::vec3 position = glm::vec3(0.0f);
    glm::vec3 normal = glm::vec3(0.0f, 1.0f, 0.0f);

    f32 distance = 0.0f;

    u32 terrainSampleX = 0u;
    u32 terrainSampleZ = 0u;
    u32 terrainLayerIndex = 0u;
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

[[nodiscard]] FoliageSurfaceHit RaycastFoliageSurface(ECS::Registry& scene, const Ray& ray);

} // namespace Genesis::Scene
