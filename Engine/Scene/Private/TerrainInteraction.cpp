/// @file TerrainInteraction.cpp
/// @brief Terrain query helpers for editor/runtime interaction workflows.

#include <Genesis/Scene/TerrainInteraction.h>

#include <Genesis/Core/Math/MathCommon.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/Physics/PhysicsComponents.h>
#include <Genesis/Physics/PhysicsQueries.h>
#include <Genesis/Scene/MeshComponent.h>
#include <Genesis/Scene/TransformSystem.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace Genesis::Scene
{

namespace
{
[[nodiscard]] static u32 GetChunkResolutionX(const TerrainComponent& terrain, const TerrainChunk& chunk)
{
    if (!terrain.IsValid() || chunk.startX >= terrain.heightResolution)
    {
        return 0u;
    }

    return std::min(std::max(chunk.resolution, 2u), terrain.heightResolution - chunk.startX);
}

[[nodiscard]] static u32 GetChunkResolutionZ(const TerrainComponent& terrain, const TerrainChunk& chunk)
{
    if (!terrain.IsValid() || chunk.startZ >= terrain.heightResolution)
    {
        return 0u;
    }

    return std::min(std::max(chunk.resolution, 2u), terrain.heightResolution - chunk.startZ);
}

[[nodiscard]] static u32 GetChunkStep(const TerrainComponent& terrain)
{
    return std::max(terrain.chunkResolution, 2u) - 1u;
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

[[nodiscard]] static AABB ComputeTerrainBounds(const TerrainComponent& terrain)
{
    return AABB(
        Vec3(0.0f, -std::max(terrain.maxHeight, 0.001f), 0.0f),
        Vec3(
            std::max(terrain.width, 0.001f),
            std::max(terrain.maxHeight, 0.001f),
            std::max(terrain.length, 0.001f)));
}

[[nodiscard]] static Vec3 TransformNormalToWorld(const Mat4x4& terrainWorldMatrix, const Vec3& localNormal)
{
    const glm::mat3 normalMatrix = glm::transpose(glm::inverse(glm::mat3(terrainWorldMatrix)));
    return Vec3(normalMatrix * localNormal.Glm()).NormalizedSafe();
}

[[nodiscard]] static glm::ivec2 LocalToTerrainSample(const TerrainComponent& terrain, const Vec3& localPosition)
{
    if (!terrain.IsValid())
    {
        return glm::ivec2(0, 0);
    }

    const f32 clampedWidth = std::max(terrain.width, 0.001f);
    const f32 clampedLength = std::max(terrain.length, 0.001f);
    const f32 maxSample = static_cast<f32>(terrain.heightResolution - 1u);
    const f32 normalizedX = std::clamp(localPosition.x / clampedWidth, 0.0f, 1.0f);
    const f32 normalizedZ = std::clamp(localPosition.z / clampedLength, 0.0f, 1.0f);
    const i32 sampleX = static_cast<i32>(std::lround(normalizedX * maxSample));
    const i32 sampleZ = static_cast<i32>(std::lround(normalizedZ * maxSample));
    return glm::ivec2(
        std::clamp(sampleX, 0, static_cast<i32>(terrain.heightResolution - 1u)),
        std::clamp(sampleZ, 0, static_cast<i32>(terrain.heightResolution - 1u)));
}

[[nodiscard]] static u32 LocalCoordinateToTerrainCell(f32 coordinate, f32 size, u32 cellCount)
{
    if (cellCount == 0u)
    {
        return 0u;
    }

    const f32 safeSize = std::max(size, 0.001f);
    const f32 normalized = std::clamp(coordinate / safeSize, 0.0f, 1.0f);
    const u32 cell = static_cast<u32>(normalized * static_cast<f32>(cellCount));
    return std::min(cell, cellCount - 1u);
}

[[nodiscard]] static const TerrainChunk* ResolveChunkForCell(const TerrainComponent& terrain, u32 cellX, u32 cellZ)
{
    if (terrain.chunks.empty())
    {
        return nullptr;
    }

    const u32 step = GetChunkStep(terrain);
    const u32 chunkAxisCount = (terrain.heightResolution > 1u)
        ? ((terrain.heightResolution - 1u + step - 1u) / step)
        : 0u;
    if (chunkAxisCount > 0u)
    {
        const u32 chunkX = std::min(cellX / step, chunkAxisCount - 1u);
        const u32 chunkZ = std::min(cellZ / step, chunkAxisCount - 1u);
        const usize chunkIndex = static_cast<usize>(chunkZ) * static_cast<usize>(chunkAxisCount) + chunkX;
        if (chunkIndex < terrain.chunks.size())
        {
            const TerrainChunk& chunk = terrain.chunks[chunkIndex];
            const u32 resolutionX = GetChunkResolutionX(terrain, chunk);
            const u32 resolutionZ = GetChunkResolutionZ(terrain, chunk);
            if (resolutionX >= 2u && resolutionZ >= 2u)
            {
                const u32 endX = chunk.startX + resolutionX - 1u;
                const u32 endZ = chunk.startZ + resolutionZ - 1u;
                if (chunk.startX <= cellX && cellX < endX && chunk.startZ <= cellZ && cellZ < endZ)
                {
                    return &chunk;
                }
            }
        }
    }

    for (const TerrainChunk& chunk : terrain.chunks)
    {
        const u32 resolutionX = GetChunkResolutionX(terrain, chunk);
        const u32 resolutionZ = GetChunkResolutionZ(terrain, chunk);
        if (resolutionX < 2u || resolutionZ < 2u)
        {
            continue;
        }

        const u32 endX = chunk.startX + resolutionX - 1u;
        const u32 endZ = chunk.startZ + resolutionZ - 1u;
        if (chunk.startX <= cellX && cellX < endX && chunk.startZ <= cellZ && cellZ < endZ)
        {
            return &chunk;
        }
    }

    return nullptr;
}

[[nodiscard]] static bool RayIntersectsAabb(const Ray& ray, const AABB& bounds, f32& outTMin, f32& outTMax)
{
    f32 tMin = 0.0f;
    f32 tMax = kF32Max;

    const auto testAxis = [&](f32 origin, f32 direction, f32 minValue, f32 maxValue) -> bool
    {
        if (ApproxZero(direction))
        {
            return origin >= minValue && origin <= maxValue;
        }

        f32 nearT = (minValue - origin) / direction;
        f32 farT = (maxValue - origin) / direction;
        if (nearT > farT)
        {
            std::swap(nearT, farT);
        }

        tMin = std::max(tMin, nearT);
        tMax = std::min(tMax, farT);
        return tMin <= tMax;
    };

    if (!testAxis(ray.origin.x, ray.direction.x, bounds.min.x, bounds.max.x)
        || !testAxis(ray.origin.y, ray.direction.y, bounds.min.y, bounds.max.y)
        || !testAxis(ray.origin.z, ray.direction.z, bounds.min.z, bounds.max.z))
    {
        return false;
    }

    outTMin = tMin;
    outTMax = tMax;
    return tMax >= 0.0f;
}

[[nodiscard]] static bool RayTriangleIntersect(const Ray& ray,
                                               const Vec3& a,
                                               const Vec3& b,
                                               const Vec3& c,
                                               f32& outDistance,
                                               Vec3& outNormal)
{
    const Vec3 edge1 = b - a;
    const Vec3 edge2 = c - a;
    const Vec3 pvec = ray.direction.Cross(edge2);
    const f32 det = edge1.Dot(pvec);
    if (std::fabs(det) < kEpsilon)
    {
        return false;
    }

    const f32 invDet = 1.0f / det;
    const Vec3 tvec = ray.origin - a;
    const f32 u = tvec.Dot(pvec) * invDet;
    if (u < 0.0f || u > 1.0f)
    {
        return false;
    }

    const Vec3 qvec = tvec.Cross(edge1);
    const f32 v = ray.direction.Dot(qvec) * invDet;
    if (v < 0.0f || (u + v) > 1.0f)
    {
        return false;
    }

    const f32 t = edge2.Dot(qvec) * invDet;
    if (t < 0.0f)
    {
        return false;
    }

    outDistance = t;
    outNormal = edge1.Cross(edge2).NormalizedSafe();
    return true;
}

[[nodiscard]] static f32 GetWeightChannel(const glm::vec4& weight, u32 channel)
{
    switch (channel)
    {
        case 0u: return weight.x;
        case 1u: return weight.y;
        case 2u: return weight.z;
        case 3u: return weight.w;
        default: return 0.0f;
    }
}

[[nodiscard]] static u32 ResolveDominantTerrainLayerIndex(const TerrainComponent& terrain,
                                                          u32 sampleX,
                                                          u32 sampleZ)
{
    if (terrain.weightmaps.empty()
        || terrain.heightResolution < 2u)
    {
        return 0u;
    }

    const TerrainWeightmap& weightmap = terrain.weightmaps[0];
    if (weightmap.resolution == 0u || weightmap.weights.empty())
    {
        return 0u;
    }

    const f32 u = static_cast<f32>(sampleX) / static_cast<f32>(terrain.heightResolution - 1u);
    const f32 v = static_cast<f32>(sampleZ) / static_cast<f32>(terrain.heightResolution - 1u);
    const u32 splatX = static_cast<u32>(std::lround(
        std::clamp(u, 0.0f, 1.0f) * static_cast<f32>(weightmap.resolution - 1u)));
    const u32 splatZ = static_cast<u32>(std::lround(
        std::clamp(v, 0.0f, 1.0f) * static_cast<f32>(weightmap.resolution - 1u)));
    const usize pixelIndex = static_cast<usize>(splatZ) * static_cast<usize>(weightmap.resolution)
        + static_cast<usize>(splatX);
    if (pixelIndex >= weightmap.weights.size())
    {
        return 0u;
    }

    const glm::vec4 pixel = weightmap.weights[pixelIndex];
    u32 bestLayer = 0u;
    f32 bestWeight = -1.0f;
    for (u32 layerIndex = 0u; layerIndex < static_cast<u32>(TerrainComponent::MaxPaintLayers); ++layerIndex)
    {
        if (!terrain.paintLayerUsed[layerIndex])
        {
            continue;
        }

        const TerrainPaintLayer& layer = terrain.paintLayers[layerIndex];
        if (layer.weightmapIndex != 0u)
        {
            continue;
        }

        const f32 weight = GetWeightChannel(pixel, layer.channelIndex);
        if (weight > bestWeight)
        {
            bestWeight = weight;
            bestLayer = layerIndex;
        }
    }

    return bestLayer;
}

[[nodiscard]] static bool IsStaticMeshSurfaceEntity(ECS::Registry& registry, ECS::Entity entity)
{
    if (!entity.IsValid() || !registry.IsAlive(entity))
    {
        return false;
    }

    const MeshComponent* mesh = registry.TryGetComponent<MeshComponent>(entity);
    if (mesh == nullptr || mesh->geometryType == MeshGeometryType::TerrainPatch)
    {
        return false;
    }

    if (const Physics::PhysicsBodyComponent* body = registry.TryGetComponent<Physics::PhysicsBodyComponent>(entity))
    {
        if (Physics::IsDynamicBody(*body))
        {
            return false;
        }
    }

    return true;
}

[[nodiscard]] static bool RaycastClosestStaticMeshSurface(ECS::Registry& registry,
                                                          const Ray& ray,
                                                          FoliageSurfaceHit& outHit)
{
    Vec3 direction = ray.direction.NormalizedSafe();
    if (direction.LengthSquared() <= kEpsilon * kEpsilon)
    {
        return false;
    }

    Physics::PhysicsQueryFilter filter{};
    filter.includeTriggers = false;

    constexpr u32 kMaxIterations = 64u;
    constexpr f32 kMaxDistance = 1000000.0f;
    constexpr f32 kAdvanceEpsilon = 0.01f;

    f32 traversedDistance = 0.0f;
    f32 remainingDistance = kMaxDistance;
    Ray segmentRay(ray.origin, direction);
    for (u32 iteration = 0u; iteration < kMaxIterations && remainingDistance > 0.0f; ++iteration)
    {
        Physics::RaycastHit segmentHit{};
        if (!Physics::Raycast(registry, segmentRay, remainingDistance, filter, segmentHit))
        {
            break;
        }

        const f32 absoluteDistance = traversedDistance + segmentHit.distance;
        if (IsStaticMeshSurfaceEntity(registry, segmentHit.entity))
        {
            outHit.hit = true;
            outHit.surfaceType = FoliageSurfaceType::StaticMesh;
            outHit.entity = segmentHit.entity;
            outHit.position = segmentHit.point.Glm();
            outHit.normal = segmentHit.normal.Glm();
            outHit.distance = absoluteDistance;
            return true;
        }

        const f32 advance = std::max(segmentHit.distance + kAdvanceEpsilon, kAdvanceEpsilon);
        traversedDistance += advance;
        remainingDistance = std::max(kMaxDistance - traversedDistance, 0.0f);
        segmentRay.origin = ray.origin + direction * traversedDistance;
    }

    return false;
}

[[nodiscard]] static bool TestTerrainCell(const TerrainComponent& terrain,
                                          const Mat4x4& terrainWorldMatrix,
                                          const Ray& worldRay,
                                          const Ray& localRay,
                                          u32 cellX,
                                          u32 cellZ,
                                          f32 minDistance,
                                          f32 maxDistance,
                                          TerrainRaycastHit& outHit)
{
    const Vec3 v0 = BuildTerrainSamplePosition(terrain, cellX, cellZ);
    const Vec3 v1 = BuildTerrainSamplePosition(terrain, cellX + 1u, cellZ);
    const Vec3 v2 = BuildTerrainSamplePosition(terrain, cellX, cellZ + 1u);
    const Vec3 v3 = BuildTerrainSamplePosition(terrain, cellX + 1u, cellZ + 1u);

    f32 bestLocalDistance = kF32Max;
    Vec3 bestLocalNormal = Vec3::Up();

    const auto testTriangle = [&](const Vec3& a, const Vec3& b, const Vec3& c)
    {
        f32 localDistance = 0.0f;
        Vec3 localNormal = Vec3::Up();
        if (!RayTriangleIntersect(localRay, a, b, c, localDistance, localNormal))
        {
            return;
        }

        if (localDistance < (minDistance - kEpsilon)
            || localDistance > (maxDistance + kEpsilon)
            || localDistance >= bestLocalDistance)
        {
            return;
        }

        bestLocalDistance = localDistance;
        bestLocalNormal = localNormal;
    };

    testTriangle(v0, v2, v1);
    testTriangle(v1, v2, v3);
    if (bestLocalDistance == kF32Max)
    {
        return false;
    }

    const Vec3 localHitPoint = localRay.PointAt(bestLocalDistance);
    const Vec3 worldHitPoint = terrainWorldMatrix.TransformPoint(localHitPoint);
    const glm::ivec2 sampleCoords = LocalToTerrainSample(terrain, localHitPoint);

    outHit.hit = true;
    outHit.worldPosition = worldHitPoint;
    outHit.normal = TransformNormalToWorld(terrainWorldMatrix, bestLocalNormal);
    outHit.sampleX = static_cast<u32>(sampleCoords.x);
    outHit.sampleZ = static_cast<u32>(sampleCoords.y);
    outHit.distance = worldHitPoint.Distance(worldRay.origin);
    outHit.chunk = ResolveChunkForCell(terrain, cellX, cellZ);
    return true;
}
} // namespace

AABB ComputeChunkBounds(const TerrainComponent& terrain, const TerrainChunk& chunk)
{
    if (!terrain.IsValid() || terrain.heightResolution < 2u)
    {
        return AABB{};
    }

    const u32 resolutionX = GetChunkResolutionX(terrain, chunk);
    const u32 resolutionZ = GetChunkResolutionZ(terrain, chunk);
    if (resolutionX < 2u || resolutionZ < 2u)
    {
        return AABB{};
    }

    f32 minHeight = std::numeric_limits<f32>::max();
    f32 maxHeight = std::numeric_limits<f32>::lowest();
    for (u32 localZ = 0; localZ < resolutionZ; ++localZ)
    {
        for (u32 localX = 0; localX < resolutionX; ++localX)
        {
            const f32 sampleHeight = terrain.GetWorldHeight(chunk.startX + localX, chunk.startZ + localZ);
            minHeight = std::min(minHeight, sampleHeight);
            maxHeight = std::max(maxHeight, sampleHeight);
        }
    }

    const f32 denom = static_cast<f32>(terrain.heightResolution - 1u);
    const u32 endX = chunk.startX + resolutionX - 1u;
    const u32 endZ = chunk.startZ + resolutionZ - 1u;
    return AABB(
        Vec3(
            (static_cast<f32>(chunk.startX) / denom) * terrain.width,
            minHeight,
            (static_cast<f32>(chunk.startZ) / denom) * terrain.length),
        Vec3(
            (static_cast<f32>(endX) / denom) * terrain.width,
            maxHeight,
            (static_cast<f32>(endZ) / denom) * terrain.length));
}

glm::ivec2 WorldToTerrainSample(const TerrainComponent& terrain, const glm::vec3& worldPosition)
{
    return LocalToTerrainSample(terrain, Vec3(worldPosition));
}

glm::ivec2 WorldToTerrainSample(const TerrainComponent& terrain,
                                const Mat4x4& terrainWorldMatrix,
                                const glm::vec3& worldPosition)
{
    const Mat4x4 inverseWorld = terrainWorldMatrix.Inverse();
    const Vec3 localPosition = inverseWorld.TransformPoint(Vec3(worldPosition));
    return LocalToTerrainSample(terrain, localPosition);
}

TerrainRaycastHit RaycastTerrain(const TerrainComponent& terrain, const Ray& ray)
{
    return RaycastTerrain(terrain, Mat4x4::Identity(), ray);
}

TerrainRaycastHit RaycastTerrain(const TerrainComponent& terrain,
                                 const Mat4x4& terrainWorldMatrix,
                                 const Ray& ray)
{
    TerrainRaycastHit bestHit{};
    if (!terrain.IsValid() || terrain.heightResolution < 2u || terrain.chunks.empty())
    {
        return bestHit;
    }

    const Mat4x4 inverseWorld = terrainWorldMatrix.Inverse();
    const Vec3 localOrigin = inverseWorld.TransformPoint(ray.origin);
    const Vec3 localDirection = inverseWorld.TransformDirection(ray.direction).NormalizedSafe();
    if (localDirection.LengthSquared() <= kEpsilon * kEpsilon)
    {
        return bestHit;
    }

    const Ray localRay(localOrigin, localDirection);

    f32 terrainTMin = 0.0f;
    f32 terrainTMax = 0.0f;
    if (!RayIntersectsAabb(localRay, ComputeTerrainBounds(terrain), terrainTMin, terrainTMax))
    {
        return bestHit;
    }

    const f32 startT = std::max(terrainTMin, 0.0f);
    const f32 endT = terrainTMax;
    if (endT < startT)
    {
        return bestHit;
    }

    const u32 cellCount = terrain.heightResolution - 1u;
    const f32 cellWidth = std::max(terrain.width, 0.001f) / static_cast<f32>(cellCount);
    const f32 cellLength = std::max(terrain.length, 0.001f) / static_cast<f32>(cellCount);
    const Vec3 startPoint = localRay.PointAt(startT);
    i32 cellX = static_cast<i32>(LocalCoordinateToTerrainCell(startPoint.x, terrain.width, cellCount));
    i32 cellZ = static_cast<i32>(LocalCoordinateToTerrainCell(startPoint.z, terrain.length, cellCount));

    const bool movesInX = !ApproxZero(localRay.direction.x);
    const bool movesInZ = !ApproxZero(localRay.direction.z);
    if (!movesInX && !movesInZ)
    {
        static_cast<void>(TestTerrainCell(
            terrain,
            terrainWorldMatrix,
            ray,
            localRay,
            static_cast<u32>(cellX),
            static_cast<u32>(cellZ),
            startT,
            endT,
            bestHit));
        return bestHit;
    }

    const i32 stepX = (localRay.direction.x > 0.0f) ? 1 : -1;
    const i32 stepZ = (localRay.direction.z > 0.0f) ? 1 : -1;
    const f32 inf = kF32Max;
    const f32 deltaTX = movesInX ? (cellWidth / std::fabs(localRay.direction.x)) : inf;
    const f32 deltaTZ = movesInZ ? (cellLength / std::fabs(localRay.direction.z)) : inf;

    f32 nextTX = inf;
    if (movesInX)
    {
        const f32 boundaryX = (stepX > 0)
            ? (static_cast<f32>(cellX + 1) * cellWidth)
            : (static_cast<f32>(cellX) * cellWidth);
        nextTX = (boundaryX - localRay.origin.x) / localRay.direction.x;
        while (nextTX <= startT + kEpsilon)
        {
            nextTX += deltaTX;
        }
    }

    f32 nextTZ = inf;
    if (movesInZ)
    {
        const f32 boundaryZ = (stepZ > 0)
            ? (static_cast<f32>(cellZ + 1) * cellLength)
            : (static_cast<f32>(cellZ) * cellLength);
        nextTZ = (boundaryZ - localRay.origin.z) / localRay.direction.z;
        while (nextTZ <= startT + kEpsilon)
        {
            nextTZ += deltaTZ;
        }
    }

    f32 currentT = startT;
    const i32 maxCell = static_cast<i32>(cellCount) - 1;
    const u32 maxIterations = (cellCount * 2u) + 4u;
    for (u32 iteration = 0u;
         iteration < maxIterations
            && cellX >= 0
            && cellX <= maxCell
            && cellZ >= 0
            && cellZ <= maxCell
            && currentT <= endT + kEpsilon;
         ++iteration)
    {
        const f32 segmentEndT = std::min(endT, std::min(nextTX, nextTZ));
        if (TestTerrainCell(
                terrain,
                terrainWorldMatrix,
                ray,
                localRay,
                static_cast<u32>(cellX),
                static_cast<u32>(cellZ),
                currentT,
                segmentEndT,
                bestHit))
        {
            return bestHit;
        }

        if (nextTX < nextTZ)
        {
            currentT = nextTX;
            cellX += stepX;
            nextTX += deltaTX;
        }
        else if (nextTZ < nextTX)
        {
            currentT = nextTZ;
            cellZ += stepZ;
            nextTZ += deltaTZ;
        }
        else
        {
            currentT = nextTX;
            cellX += stepX;
            cellZ += stepZ;
            nextTX += deltaTX;
            nextTZ += deltaTZ;
        }
    }

    return bestHit;
}

FoliageSurfaceHit RaycastFoliageSurface(ECS::Registry& scene, const Ray& ray)
{
    FoliageSurfaceHit bestHit{};
    f32 closestDistance = std::numeric_limits<f32>::max();

    ECS::Query<ECS::Read<TerrainComponent>, ECS::Read<TransformComponent>> terrainQuery(scene);
    terrainQuery.ForEachWithEntity(
        [&](ECS::Entity entity,
            const TerrainComponent& terrain,
            const TransformComponent& transform)
        {
            const TerrainRaycastHit terrainHit = RaycastTerrain(terrain, transform.worldMatrix, ray);
            if (!terrainHit.hit || terrainHit.distance >= closestDistance)
            {
                return;
            }

            closestDistance = terrainHit.distance;
            bestHit.hit = true;
            bestHit.surfaceType = FoliageSurfaceType::Terrain;
            bestHit.entity = entity;
            bestHit.position = terrainHit.worldPosition.Glm();
            bestHit.normal = terrainHit.normal.Glm();
            bestHit.distance = terrainHit.distance;
            bestHit.terrainSampleX = terrainHit.sampleX;
            bestHit.terrainSampleZ = terrainHit.sampleZ;
            bestHit.terrainLayerIndex = ResolveDominantTerrainLayerIndex(
                terrain,
                terrainHit.sampleX,
                terrainHit.sampleZ);
        });

    FoliageSurfaceHit staticMeshHit{};
    if (RaycastClosestStaticMeshSurface(scene, ray, staticMeshHit)
        && staticMeshHit.distance < closestDistance)
    {
        bestHit = staticMeshHit;
    }

    return bestHit;
}

} // namespace Genesis::Scene
