#include <Genesis/Physics/PhysicsQueries.h>

#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/Scene/ActiveComponent.h>
#include <Genesis/Scene/TransformSystem.h>
#include <Genesis/Scene/MeshComponent.h>
#include <Genesis/Physics/PhysicsComponents.h>
#include <Genesis/Physics/PhysicsBroadphase.h>
#include <Genesis/Physics/PhysicsNarrowphase.h>
#include <Genesis/Asset/GenaReader.h>
#include <Genesis/Core/Log/Log.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <unordered_map>
#include <vector>

namespace Genesis::Physics
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Physics;
static constexpr i32 kSweepAdaptiveMinStepsNear = 2;
static constexpr i32 kSweepAdaptiveMinStepsMid = 4;
static constexpr i32 kSweepAdaptiveMinStepsFar = 8;
static constexpr i32 kSweepMaxSteps = 64;
static constexpr f32 kSweepStepDistanceFactor = 0.5f;
static constexpr i32 kSweepRefinementIterations = 3;
static constexpr u32 kDebugLogInterval = 60u;
static constexpr f32 kStartOverlapPenetrationEpsilon = 0.0005f;
static constexpr f32 kSweepSupportNormalDotThreshold = 0.5f;
static constexpr f32 kSweepHorizontalDirectionYThreshold = 0.25f;
static constexpr f32 kSweepSupportStartOverlapApproachThreshold = 0.2f;
static constexpr f32 kMeshContactApproachEpsilon = 0.01f;
static constexpr f32 kTriangleGridMinCellSize = 0.25f;
static constexpr f32 kTriangleGridTargetCellsPerAxis = 24.0f;
static constexpr i32 kTriangleGridMaxCellsPerTriangle = 64;

struct TriangleMeshData
{
    std::vector<Vec3> positions{};
    std::vector<u32> indices{};
    std::vector<u32> triangleMaterialSlots{};
    bool valid = false;
};

static constexpr u32 kInvalidMaterialSlot = std::numeric_limits<u32>::max();

struct WorldTriangleMeshData
{
    struct GridCellKey
    {
        i32 x = 0;
        i32 y = 0;
        i32 z = 0;

        [[nodiscard]] bool operator==(const GridCellKey& other) const
        {
            return x == other.x && y == other.y && z == other.z;
        }
    };

    struct GridCellKeyHash
    {
        [[nodiscard]] usize operator()(const GridCellKey& key) const
        {
            const usize hx = static_cast<usize>(static_cast<u32>(key.x) * 73856093u);
            const usize hy = static_cast<usize>(static_cast<u32>(key.y) * 19349663u);
            const usize hz = static_cast<usize>(static_cast<u32>(key.z) * 83492791u);
            return hx ^ hy ^ hz;
        }
    };

    u32 transformVersion = std::numeric_limits<u32>::max();
    std::vector<Vec3> worldPositions{};
    std::vector<AABB> triangleBounds{};
    std::unordered_map<GridCellKey, std::vector<u32>, GridCellKeyHash> triangleGrid{};
    std::vector<u32> spillTriangles{};
    std::vector<u32> queryVisitedStamps{};
    u32 queryStamp = 1u;
    Vec3 gridOrigin = Vec3::Zero();
    f32 gridCellSize = 1.0f;
    f32 gridInvCellSize = 1.0f;
};

static std::unordered_map<std::string, TriangleMeshData> s_triangleMeshCache;
static std::unordered_map<u64, WorldTriangleMeshData> s_worldTriangleMeshCache;
static const UniformGridBroadphase* s_activeQueryBroadphase = nullptr;
static std::vector<ECS::Entity> s_broadphaseQueryCandidates;
static std::vector<u32> s_triangleQueryCandidates;

template<typename Func>
static void ForEachPotentialCollider(ECS::Registry& registry, const AABB* broadphaseBounds, Func&& func)
{
    if (s_activeQueryBroadphase != nullptr && broadphaseBounds != nullptr)
    {
        s_activeQueryBroadphase->CollectEntitiesOverlappingAABB(*broadphaseBounds, s_broadphaseQueryCandidates);
        for (ECS::Entity entity : s_broadphaseQueryCandidates)
        {
            if (!registry.IsAlive(entity))
            {
                continue;
            }

            const Scene::TransformComponent* tx = registry.TryGetComponent<Scene::TransformComponent>(entity);
            PhysicsColliderComponent* collider = registry.TryGetComponent<PhysicsColliderComponent>(entity);
            if (tx == nullptr || collider == nullptr)
            {
                continue;
            }

            if (!Scene::IsEntityActiveInHierarchy(entity, registry))
            {
                continue;
            }

            func(entity, *tx, *collider);
        }
        return;
    }

    ECS::Query<ECS::Read<Scene::TransformComponent>, ECS::Write<PhysicsColliderComponent>> query(registry);
    query.ForEachWithEntity([&](ECS::Entity entity,
                                const Scene::TransformComponent& tx,
                                PhysicsColliderComponent& collider)
    {
        if (!Scene::IsEntityActiveInHierarchy(entity, registry))
        {
            return;
        }

        func(entity, tx, collider);
    });
}

[[nodiscard]] static u64 MakeEntityKey(ECS::Entity entity)
{
    return (static_cast<u64>(entity.generation) << 32u) | static_cast<u64>(entity.index);
}

[[nodiscard]] static u32 ColliderTypeToIndex(ColliderType type)
{
    switch (type)
    {
        case ColliderType::Box: return 0u;
        case ColliderType::Sphere: return 1u;
        case ColliderType::Capsule: return 2u;
        case ColliderType::Plane: return 3u;
        case ColliderType::Mesh: return 4u;
        default: return 0u;
    }
}

[[nodiscard]] static bool PassesFilter(ECS::Entity entity,
                                       const PhysicsColliderComponent& collider,
                                       const PhysicsQueryFilter& filter)
{
    if ((filter.excludeEntity.IsValid() && entity == filter.excludeEntity)
        || (filter.excludeEntitySecondary.IsValid() && entity == filter.excludeEntitySecondary))
    {
        return false;
    }
    if ((filter.mask & NormalizeLayerBit(collider.layers.layer)) == 0u)
    {
        return false;
    }
    if (!filter.includeTriggers && collider.isTrigger)
    {
        return false;
    }
    return true;
}

[[nodiscard]] static Mat4x4 EffectiveWorldMatrix(const Scene::TransformComponent& tx)
{
    if (!tx.parent.IsValid())
    {
        return Mat4x4::TRS(tx.localPosition, tx.localRotation, tx.localScale);
    }
    return tx.worldMatrix;
}

[[nodiscard]] static std::filesystem::path ResolveRuntimePath(const char* runtimePath)
{
    if (runtimePath == nullptr || runtimePath[0] == '\0')
    {
        return {};
    }

    std::filesystem::path direct(runtimePath);
    if (direct.is_absolute() && std::filesystem::exists(direct))
    {
        return direct;
    }

    std::filesystem::path probe = std::filesystem::current_path();
    for (u32 i = 0; i < 8; ++i)
    {
        const std::filesystem::path candidate = probe / direct;
        if (std::filesystem::exists(candidate))
        {
            return candidate;
        }

        if (!probe.has_parent_path())
        {
            break;
        }
        probe = probe.parent_path();
    }

    return direct;
}

[[nodiscard]] static bool LoadTriangleMeshFromRuntimePath(const char* runtimePath, TriangleMeshData& outData)
{
    outData = TriangleMeshData{};
    std::filesystem::path resolved = ResolveRuntimePath(runtimePath);
    if (resolved.empty() || !std::filesystem::exists(resolved))
    {
        return false;
    }

    std::ifstream file(resolved, std::ios::binary | std::ios::ate);
    if (!file.is_open())
    {
        return false;
    }

    const std::streamsize size = file.tellg();
    if (size <= 0)
    {
        return false;
    }

    std::vector<u8> bytes(static_cast<usize>(size));
    file.seekg(0, std::ios::beg);
    if (!file.read(reinterpret_cast<char*>(bytes.data()), size))
    {
        return false;
    }

    const auto docResult = Asset::ParseGenaDocument(Span<const u8>(bytes.data(), bytes.size()));
    if (docResult.IsError())
    {
        return false;
    }

    const auto meshResult = Asset::ParseGenaMesh(docResult.Value());
    if (meshResult.IsError())
    {
        return false;
    }

    const Asset::GenaMeshView meshView = meshResult.Value();
    if (meshView.vertexCount == 0 || meshView.indexCount < 3 || meshView.vertexStride < (sizeof(f32) * 3u))
    {
        return false;
    }

    outData.positions.resize(meshView.vertexCount);
    for (u32 i = 0; i < meshView.vertexCount; ++i)
    {
        const u8* vtx = meshView.vertexData.Data() + static_cast<usize>(i) * static_cast<usize>(meshView.vertexStride);
        f32 px = 0.0f;
        f32 py = 0.0f;
        f32 pz = 0.0f;
        std::memcpy(&px, vtx + 0, sizeof(f32));
        std::memcpy(&py, vtx + sizeof(f32), sizeof(f32));
        std::memcpy(&pz, vtx + sizeof(f32) * 2u, sizeof(f32));
        outData.positions[i] = Vec3(px, py, pz);
    }

    outData.indices.resize(meshView.indexCount);
    if (meshView.indexElementSize == 2u)
    {
        for (u32 i = 0; i < meshView.indexCount; ++i)
        {
            u16 value = 0u;
            std::memcpy(&value,
                        meshView.indexData.Data() + static_cast<usize>(i) * sizeof(u16),
                        sizeof(u16));
            outData.indices[i] = static_cast<u32>(value);
        }
    }
    else if (meshView.indexElementSize == 4u)
    {
        for (u32 i = 0; i < meshView.indexCount; ++i)
        {
            u32 value = 0u;
            std::memcpy(&value,
                        meshView.indexData.Data() + static_cast<usize>(i) * sizeof(u32),
                        sizeof(u32));
            outData.indices[i] = value;
        }
    }
    else
    {
        return false;
    }

    const usize triangleCount = outData.indices.size() / 3u;
    outData.triangleMaterialSlots.assign(triangleCount, kInvalidMaterialSlot);
    if (meshView.subMeshCount > 0)
    {
        for (u32 subMeshIndex = 0; subMeshIndex < meshView.subMeshCount; ++subMeshIndex)
        {
            const Asset::GenaMeshSubMesh subMesh = meshView.GetSubMesh(subMeshIndex);
            const u32 subMeshStart = std::min(subMesh.indexOffset, meshView.indexCount);
            const u32 subMeshEnd = std::min(subMesh.indexOffset + subMesh.indexCount, meshView.indexCount);
            if (subMeshStart >= subMeshEnd)
            {
                continue;
            }

            const usize startTriangle = static_cast<usize>(subMeshStart / 3u);
            const usize endTriangle = static_cast<usize>(subMeshEnd / 3u);
            if (startTriangle >= outData.triangleMaterialSlots.size())
            {
                continue;
            }

            const usize clampedEnd = std::min(endTriangle, outData.triangleMaterialSlots.size());
            for (usize triangleIndex = startTriangle; triangleIndex < clampedEnd; ++triangleIndex)
            {
                outData.triangleMaterialSlots[triangleIndex] = subMesh.materialIndex;
            }
        }
    }

    outData.valid = (outData.indices.size() >= 3u && outData.positions.size() >= 3u);
    return outData.valid;
}

[[nodiscard]] static const TriangleMeshData* GetTriangleMeshData(const PhysicsColliderComponent& collider)
{
    if (collider.meshRuntimePath[0] == '\0')
    {
        return nullptr;
    }

    const std::string key(collider.meshRuntimePath);
    auto it = s_triangleMeshCache.find(key);
    if (it != s_triangleMeshCache.end())
    {
        return it->second.valid ? &it->second : nullptr;
    }

    TriangleMeshData loaded{};
    static_cast<void>(LoadTriangleMeshFromRuntimePath(collider.meshRuntimePath, loaded));
    const auto [insertedIt, _] = s_triangleMeshCache.emplace(key, std::move(loaded));
    return insertedIt->second.valid ? &insertedIt->second : nullptr;
}

[[nodiscard]] static WorldTriangleMeshData::GridCellKey ToTriangleGridCell(
    const WorldTriangleMeshData& worldMesh,
    const Vec3& point)
{
    const Vec3 relative = point - worldMesh.gridOrigin;
    return WorldTriangleMeshData::GridCellKey{
        static_cast<i32>(std::floor(relative.x * worldMesh.gridInvCellSize)),
        static_cast<i32>(std::floor(relative.y * worldMesh.gridInvCellSize)),
        static_cast<i32>(std::floor(relative.z * worldMesh.gridInvCellSize)),
    };
}

[[nodiscard]] static WorldTriangleMeshData* GetWorldTriangleMeshData(ECS::Entity entity,
                                                                     const Scene::TransformComponent& tx,
                                                                     const TriangleMeshData& mesh)
{
    const u64 key = MakeEntityKey(entity);
    auto [it, inserted] = s_worldTriangleMeshCache.emplace(key, WorldTriangleMeshData{});
    WorldTriangleMeshData& cached = it->second;

    const usize triangleCount = mesh.indices.size() / 3u;
    const bool requiresRebuild = inserted
        || cached.transformVersion != tx.version
        || cached.worldPositions.size() != mesh.positions.size()
        || cached.triangleBounds.size() != triangleCount;
    if (!requiresRebuild)
    {
        return &cached;
    }

    const Mat4x4 world = EffectiveWorldMatrix(tx);
    cached.worldPositions.resize(mesh.positions.size());
    AABB worldBounds{};
    for (usize i = 0; i < mesh.positions.size(); ++i)
    {
        cached.worldPositions[i] = world.TransformPoint(mesh.positions[i]);
        worldBounds.Expand(cached.worldPositions[i]);
    }

    cached.triangleBounds.assign(triangleCount, AABB{});
    cached.triangleGrid.clear();
    cached.spillTriangles.clear();
    cached.queryVisitedStamps.assign(triangleCount, 0u);
    cached.queryStamp = 1u;

    cached.gridOrigin = worldBounds.IsValid() ? worldBounds.min : Vec3::Zero();
    const Vec3 worldSize = worldBounds.IsValid() ? worldBounds.Size() : Vec3::Zero();
    const f32 worldMaxExtent = std::max(worldSize.x, std::max(worldSize.y, worldSize.z));
    cached.gridCellSize = std::max(worldMaxExtent / kTriangleGridTargetCellsPerAxis, kTriangleGridMinCellSize);
    if (cached.gridCellSize <= kEpsilon)
    {
        cached.gridCellSize = 1.0f;
    }
    cached.gridInvCellSize = 1.0f / cached.gridCellSize;

    for (usize triIndex = 0; triIndex < triangleCount; ++triIndex)
    {
        const usize triBase = triIndex * 3u;
        const u32 ia = mesh.indices[triBase + 0u];
        const u32 ib = mesh.indices[triBase + 1u];
        const u32 ic = mesh.indices[triBase + 2u];
        if (ia >= cached.worldPositions.size() || ib >= cached.worldPositions.size() || ic >= cached.worldPositions.size())
        {
            continue;
        }

        const Vec3 a = cached.worldPositions[ia];
        const Vec3 b = cached.worldPositions[ib];
        const Vec3 c = cached.worldPositions[ic];
        const Vec3 triMin(
            std::min(a.x, std::min(b.x, c.x)),
            std::min(a.y, std::min(b.y, c.y)),
            std::min(a.z, std::min(b.z, c.z)));
        const Vec3 triMax(
            std::max(a.x, std::max(b.x, c.x)),
            std::max(a.y, std::max(b.y, c.y)),
            std::max(a.z, std::max(b.z, c.z)));

        const AABB triBounds(triMin, triMax);
        cached.triangleBounds[triIndex] = triBounds;

        const WorldTriangleMeshData::GridCellKey minCell = ToTriangleGridCell(cached, triBounds.min);
        const WorldTriangleMeshData::GridCellKey maxCell = ToTriangleGridCell(cached, triBounds.max);
        const i64 dx = static_cast<i64>(maxCell.x) - static_cast<i64>(minCell.x) + 1ll;
        const i64 dy = static_cast<i64>(maxCell.y) - static_cast<i64>(minCell.y) + 1ll;
        const i64 dz = static_cast<i64>(maxCell.z) - static_cast<i64>(minCell.z) + 1ll;
        const i64 cellVolume = dx * dy * dz;
        if (dx <= 0 || dy <= 0 || dz <= 0 || cellVolume > kTriangleGridMaxCellsPerTriangle)
        {
            cached.spillTriangles.push_back(static_cast<u32>(triIndex));
            continue;
        }

        for (i32 z = minCell.z; z <= maxCell.z; ++z)
        {
            for (i32 y = minCell.y; y <= maxCell.y; ++y)
            {
                for (i32 x = minCell.x; x <= maxCell.x; ++x)
                {
                    cached.triangleGrid[WorldTriangleMeshData::GridCellKey{x, y, z}].push_back(static_cast<u32>(triIndex));
                }
            }
        }
    }

    cached.transformVersion = tx.version;
    return &cached;
}

static void CollectTriangleCandidates(WorldTriangleMeshData& worldMesh,
                                      const AABB& queryBounds,
                                      std::vector<u32>& outTriangleIndices)
{
    outTriangleIndices.clear();
    if (!queryBounds.IsValid() || worldMesh.triangleBounds.empty())
    {
        return;
    }

    ++worldMesh.queryStamp;
    if (worldMesh.queryStamp == 0u)
    {
        std::fill(worldMesh.queryVisitedStamps.begin(), worldMesh.queryVisitedStamps.end(), 0u);
        worldMesh.queryStamp = 1u;
    }

    auto appendTriangle = [&](u32 triangleIndex)
    {
        if (triangleIndex >= worldMesh.triangleBounds.size())
        {
            return;
        }

        if (worldMesh.queryVisitedStamps[triangleIndex] == worldMesh.queryStamp)
        {
            return;
        }

        const AABB& triBounds = worldMesh.triangleBounds[triangleIndex];
        if (!triBounds.IsValid() || !triBounds.Intersects(queryBounds))
        {
            return;
        }

        worldMesh.queryVisitedStamps[triangleIndex] = worldMesh.queryStamp;
        outTriangleIndices.push_back(triangleIndex);
    };

    if (worldMesh.triangleGrid.empty())
    {
        for (u32 triangleIndex = 0u; triangleIndex < static_cast<u32>(worldMesh.triangleBounds.size()); ++triangleIndex)
        {
            appendTriangle(triangleIndex);
        }
    }
    else
    {
        const WorldTriangleMeshData::GridCellKey minCell = ToTriangleGridCell(worldMesh, queryBounds.min);
        const WorldTriangleMeshData::GridCellKey maxCell = ToTriangleGridCell(worldMesh, queryBounds.max);

        for (i32 z = minCell.z; z <= maxCell.z; ++z)
        {
            for (i32 y = minCell.y; y <= maxCell.y; ++y)
            {
                for (i32 x = minCell.x; x <= maxCell.x; ++x)
                {
                    const auto it = worldMesh.triangleGrid.find(WorldTriangleMeshData::GridCellKey{x, y, z});
                    if (it == worldMesh.triangleGrid.end())
                    {
                        continue;
                    }

                    for (u32 triangleIndex : it->second)
                    {
                        appendTriangle(triangleIndex);
                    }
                }
            }
        }
    }

    for (u32 triangleIndex : worldMesh.spillTriangles)
    {
        appendTriangle(triangleIndex);
    }
}

[[nodiscard]] static Vec3 ClosestPointOnTriangle(const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& c)
{
    const Vec3 ab = b - a;
    const Vec3 ac = c - a;
    const Vec3 ap = p - a;

    const f32 d1 = ab.Dot(ap);
    const f32 d2 = ac.Dot(ap);
    if (d1 <= 0.0f && d2 <= 0.0f)
    {
        return a;
    }

    const Vec3 bp = p - b;
    const f32 d3 = ab.Dot(bp);
    const f32 d4 = ac.Dot(bp);
    if (d3 >= 0.0f && d4 <= d3)
    {
        return b;
    }

    const f32 vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f)
    {
        const f32 v = d1 / (d1 - d3);
        return a + ab * v;
    }

    const Vec3 cp = p - c;
    const f32 d5 = ab.Dot(cp);
    const f32 d6 = ac.Dot(cp);
    if (d6 >= 0.0f && d5 <= d6)
    {
        return c;
    }

    const f32 vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f)
    {
        const f32 w = d2 / (d2 - d6);
        return a + ac * w;
    }

    const f32 va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f)
    {
        const Vec3 bc = c - b;
        const f32 w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        return b + bc * w;
    }

    const f32 denom = 1.0f / (va + vb + vc);
    const f32 v = vb * denom;
    const f32 w = vc * denom;
    return a + ab * v + ac * w;
}

[[nodiscard]] static bool RayTriangleIntersect(const Ray& ray,
                                               const Vec3& a,
                                               const Vec3& b,
                                               const Vec3& c,
                                               f32& outDistance,
                                               Vec3& outNormal)
{
    const Vec3 rayDir = Vec3(ray.direction);
    const Vec3 edge1 = b - a;
    const Vec3 edge2 = c - a;
    const Vec3 pvec = rayDir.Cross(edge2);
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
    const f32 v = rayDir.Dot(qvec) * invDet;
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

[[nodiscard]] static bool SphereTriangleContact(const Vec3& center,
                                                f32 radius,
                                                const Vec3& a,
                                                const Vec3& b,
                                                const Vec3& c,
                                                Vec3& outNormal,
                                                f32& outPenetration)
{
    const Vec3 closest = ClosestPointOnTriangle(center, a, b, c);
    const Vec3 delta = center - closest;
    const f32 distSq = delta.LengthSquared();
    const f32 radiusSq = radius * radius;
    if (distSq >= radiusSq)
    {
        return false;
    }

    if (distSq > kEpsilon)
    {
        const f32 dist = std::sqrt(distSq);
        outNormal = delta / dist;
        outPenetration = radius - dist;
        return true;
    }

    outNormal = Vec3(b - a).Cross(Vec3(c - a)).NormalizedSafe();
    if (outNormal.LengthSquared() <= kEpsilon)
    {
        outNormal = Vec3::Up();
    }
    outPenetration = radius;
    return true;
}

[[nodiscard]] static bool RaycastTriangleMesh(const Ray& ray,
                                              f32 maxDistance,
                                              const TriangleMeshData& mesh,
                                              WorldTriangleMeshData& worldMesh,
                                              const Scene::MeshComponent* meshComponent,
                                              f32& outDistance,
                                              Vec3& outNormal)
{
    bool hit = false;
    f32 bestDistance = maxDistance;
    Vec3 bestNormal = Vec3::Up();

    const Vec3 rayDirection = Vec3(ray.direction).NormalizedSafe();
    const Vec3 rayEnd = ray.origin + rayDirection * std::max(maxDistance, 0.0f);
    const AABB rayBounds = AABB(Vec3::Min(ray.origin, rayEnd), Vec3::Max(ray.origin, rayEnd)).Padded(0.01f);
    CollectTriangleCandidates(worldMesh, rayBounds, s_triangleQueryCandidates);
    if (s_triangleQueryCandidates.empty())
    {
        return false;
    }

    for (u32 triangleIndex : s_triangleQueryCandidates)
    {
        if (meshComponent != nullptr
            && triangleIndex < mesh.triangleMaterialSlots.size())
        {
            const u32 materialSlot = mesh.triangleMaterialSlots[triangleIndex];
            if (materialSlot != kInvalidMaterialSlot
                && !meshComponent->GetSubMeshEnableCollisions(materialSlot))
            {
                continue;
            }
        }

        const usize triBase = static_cast<usize>(triangleIndex) * 3u;
        if (triBase + 2u >= mesh.indices.size())
        {
            continue;
        }

        const u32 ia = mesh.indices[triBase + 0u];
        const u32 ib = mesh.indices[triBase + 1u];
        const u32 ic = mesh.indices[triBase + 2u];
        if (ia >= worldMesh.worldPositions.size()
            || ib >= worldMesh.worldPositions.size()
            || ic >= worldMesh.worldPositions.size())
        {
            continue;
        }

        const Vec3 a = worldMesh.worldPositions[ia];
        const Vec3 b = worldMesh.worldPositions[ib];
        const Vec3 c = worldMesh.worldPositions[ic];

        f32 t = 0.0f;
        Vec3 n = Vec3::Up();
        if (!RayTriangleIntersect(ray, a, b, c, t, n))
        {
            continue;
        }

        if (t <= bestDistance)
        {
            bestDistance = t;
            bestNormal = n;
            hit = true;
        }
    }

    if (!hit)
    {
        return false;
    }

    outDistance = bestDistance;
    outNormal = bestNormal;
    return true;
}

[[nodiscard]] static bool CapsuleTriangleMeshContact(const Vec3& center,
                                                     f32 halfHeight,
                                                     f32 radius,
                                                     const Vec3& sweepDirection,
                                                     const TriangleMeshData& mesh,
                                                     WorldTriangleMeshData& worldMesh,
                                                     const Scene::MeshComponent* meshComponent,
                                                     Vec3& outNormal,
                                                     f32& outPenetration)
{
    const Vec3 upAxis = Vec3::Up();
    const Vec3 segA = center - upAxis * std::max(halfHeight, 0.0f);
    const Vec3 segB = center + upAxis * std::max(halfHeight, 0.0f);
    const Vec3 capsuleMin(
        std::min(segA.x, segB.x) - radius,
        std::min(segA.y, segB.y) - radius,
        std::min(segA.z, segB.z) - radius);
    const Vec3 capsuleMax(
        std::max(segA.x, segB.x) + radius,
        std::max(segA.y, segB.y) + radius,
        std::max(segA.z, segB.z) + radius);

    bool hit = false;
    f32 bestApproach = -kF32Max;
    f32 bestPenetration = 0.0f;
    Vec3 bestNormal = Vec3::Up();
    const Vec3 normalizedSweepDirection = sweepDirection.NormalizedSafe();

    const AABB queryBounds(capsuleMin, capsuleMax);
    CollectTriangleCandidates(worldMesh, queryBounds, s_triangleQueryCandidates);
    if (s_triangleQueryCandidates.empty())
    {
        return false;
    }

    for (u32 triangleIndex : s_triangleQueryCandidates)
    {
        if (meshComponent != nullptr
            && triangleIndex < mesh.triangleMaterialSlots.size())
        {
            const u32 materialSlot = mesh.triangleMaterialSlots[triangleIndex];
            if (materialSlot != kInvalidMaterialSlot
                && !meshComponent->GetSubMeshEnableCollisions(materialSlot))
            {
                continue;
            }
        }

        const usize triBase = static_cast<usize>(triangleIndex) * 3u;
        if (triBase + 2u >= mesh.indices.size())
        {
            continue;
        }

        const u32 ia = mesh.indices[triBase + 0u];
        const u32 ib = mesh.indices[triBase + 1u];
        const u32 ic = mesh.indices[triBase + 2u];
        if (ia >= worldMesh.worldPositions.size()
            || ib >= worldMesh.worldPositions.size()
            || ic >= worldMesh.worldPositions.size())
        {
            continue;
        }

        const Vec3 a = worldMesh.worldPositions[ia];
        const Vec3 b = worldMesh.worldPositions[ib];
        const Vec3 c = worldMesh.worldPositions[ic];

        for (u32 sample = 0; sample < 5u; ++sample)
        {
            const f32 t = static_cast<f32>(sample) / 4.0f;
            const Vec3 sphereCenter = Vec3::Lerp(segA, segB, t);

            Vec3 n = Vec3::Up();
            f32 penetration = 0.0f;
            if (!SphereTriangleContact(sphereCenter, radius, a, b, c, n, penetration))
            {
                continue;
            }

            // SphereTriangleContact returns triangle->capsule normal. Queries and
            // character response expect capsule->triangle for consistency with
            // primitive narrowphase manifold orientation.
            n = n * -1.0f;

            const f32 approach = n.Dot(normalizedSweepDirection);
            if (!hit
                || approach > (bestApproach + kMeshContactApproachEpsilon)
                || (std::fabs(approach - bestApproach) <= kMeshContactApproachEpsilon
                    && penetration > bestPenetration))
            {
                hit = true;
                bestApproach = approach;
                bestPenetration = penetration;
                bestNormal = n;
            }
        }
    }

    if (!hit)
    {
        return false;
    }

    outNormal = bestNormal;
    outPenetration = bestPenetration;
    return true;
}
} // namespace

void BeginQueryBroadphaseContext(const UniformGridBroadphase* broadphase)
{
    s_activeQueryBroadphase = broadphase;
}

void EndQueryBroadphaseContext()
{
    s_activeQueryBroadphase = nullptr;
    s_broadphaseQueryCandidates.clear();
}

bool Raycast(
    ECS::Registry& registry,
    const Ray& ray,
    f32 maxDistance,
    const PhysicsQueryFilter& filter,
    RaycastHit& outHit)
{
    const auto startTime = std::chrono::high_resolution_clock::now();
    bool found = false;
    f32 bestDistance = maxDistance;
    u32 testedColliders = 0;
    u32 passedFilter = 0;
    u32 excludedSelf = 0;
    u32 typeCounts[5]{};

    const Vec3 rayDir = Vec3(ray.direction).NormalizedSafe();
    const Vec3 rayInv(
        rayDir.x != 0.0f ? (1.0f / rayDir.x) : kF32Max,
        rayDir.y != 0.0f ? (1.0f / rayDir.y) : kF32Max,
        rayDir.z != 0.0f ? (1.0f / rayDir.z) : kF32Max);

    const Vec3 rayEnd = ray.origin + rayDir * std::max(maxDistance, 0.0f);
    const AABB rayBounds(Vec3::Min(ray.origin, rayEnd), Vec3::Max(ray.origin, rayEnd));

    ForEachPotentialCollider(registry, &rayBounds, [&](ECS::Entity entity,
                                                       const Scene::TransformComponent& tx,
                                                       PhysicsColliderComponent& collider)
    {
        ++testedColliders;
        ++typeCounts[ColliderTypeToIndex(collider.type)];

        if ((filter.excludeEntity.IsValid() && entity == filter.excludeEntity)
            || (filter.excludeEntitySecondary.IsValid() && entity == filter.excludeEntitySecondary))
        {
            ++excludedSelf;
        }
        if (!PassesFilter(entity, collider, filter))
        {
            return;
        }
        ++passedFilter;

        SyncColliderWorldData(tx, collider);

        const AABB bounds = ComputeWorldAABB(tx, collider);
        f32 tMin = 0.0f;
        f32 tMax = 0.0f;
        if (!bounds.IntersectsRay(ray.origin, rayInv, tMin, tMax))
        {
            return;
        }

        if (tMin < 0.0f)
        {
            tMin = tMax;
        }
        if (tMin < 0.0f || tMin > bestDistance)
        {
            return;
        }

        if (collider.type == ColliderType::Mesh)
        {
            const TriangleMeshData* mesh = GetTriangleMeshData(collider);
            if (mesh != nullptr)
            {
                const Scene::MeshComponent* meshComponent = registry.TryGetComponent<Scene::MeshComponent>(entity);
                WorldTriangleMeshData* worldMeshData = GetWorldTriangleMeshData(entity, tx, *mesh);
                if (worldMeshData == nullptr || worldMeshData->worldPositions.size() != mesh->positions.size())
                {
                    return;
                }

                f32 hitDistance = 0.0f;
                Vec3 hitNormal = Vec3::Up();
                if (!RaycastTriangleMesh(
                        ray,
                        bestDistance,
                        *mesh,
                        *worldMeshData,
                        meshComponent,
                        hitDistance,
                        hitNormal))
                {
                    return;
                }

                bestDistance = hitDistance;
                outHit.entity = entity;
                outHit.distance = hitDistance;
                outHit.point = ray.PointAt(hitDistance);
                outHit.normal = hitNormal;
                found = true;
                return;
            }
        }

        bestDistance = tMin;
        outHit.entity = entity;
        outHit.distance = tMin;
        outHit.point = ray.PointAt(tMin);
        outHit.normal = Vec3(outHit.point - bounds.Center()).NormalizedSafe();
        found = true;
    });

    static u32 s_raycastFrames = 0;
    static f64 s_raycastMs = 0.0;
    ++s_raycastFrames;
    s_raycastMs += std::chrono::duration<f64, std::milli>(std::chrono::high_resolution_clock::now() - startTime).count();
    if (s_raycastFrames >= kDebugLogInterval)
    {
        GEN_LOG_INFO(
            kLogCategory,
            "[PhysicsQueries::Raycast] avg=%.4fms tested=%u passed=%u excludedSelf=%u types(B/S/C/P/M)=(%u/%u/%u/%u/%u) found=%d closest=%.4f origin=(%.3f,%.3f,%.3f) dir=(%.3f,%.3f,%.3f) maxDist=%.3f",
            s_raycastMs / static_cast<f64>(s_raycastFrames),
            testedColliders,
            passedFilter,
            excludedSelf,
            typeCounts[0],
            typeCounts[1],
            typeCounts[2],
            typeCounts[3],
            typeCounts[4],
            found ? 1 : 0,
            found ? bestDistance : -1.0f,
            ray.origin.x,
            ray.origin.y,
            ray.origin.z,
            rayDir.x,
            rayDir.y,
            rayDir.z,
            maxDistance);
        s_raycastFrames = 0;
        s_raycastMs = 0.0;
    }

    return found;
}

bool OverlapSphere(
    ECS::Registry& registry,
    Vec3 center,
    f32 radius,
    const PhysicsQueryFilter& filter,
    ECS::Entity& outEntity)
{
    const auto startTime = std::chrono::high_resolution_clock::now();
    const f32 radiusSq = radius * radius;
    const AABB overlapBounds = AABB::FromCenterExtents(center, Vec3(radius));

    ForEachPotentialCollider(registry, &overlapBounds, [&](ECS::Entity entity,
                                                            const Scene::TransformComponent& tx,
                                                            PhysicsColliderComponent& collider)
    {
        if (outEntity.IsValid())
        {
            return;
        }
        if (!PassesFilter(entity, collider, filter))
        {
            return;
        }

        SyncColliderWorldData(tx, collider);

        const AABB bounds = ComputeWorldAABB(tx, collider);
        if (bounds.DistanceSquared(center) <= radiusSq)
        {
            outEntity = entity;
        }
    });

    static u32 s_overlapFrames = 0;
    static f64 s_overlapMs = 0.0;
    ++s_overlapFrames;
    s_overlapMs += std::chrono::duration<f64, std::milli>(std::chrono::high_resolution_clock::now() - startTime).count();
    if (s_overlapFrames >= 240u)
    {
        GEN_LOG_INFO(kLogCategory, "[PhysicsQueries::OverlapSphere] avg=%.4f ms", s_overlapMs / static_cast<f64>(s_overlapFrames));
        s_overlapFrames = 0;
        s_overlapMs = 0.0;
    }

    return outEntity.IsValid();
}

bool SweepCapsule(
    ECS::Registry& registry,
    Vec3 capsuleCenter,
    f32 capsuleHalfHeight,
    f32 capsuleRadius,
    Vec3 direction,
    f32 distance,
    const PhysicsQueryFilter& filter,
    SweepHit& outHit)
{
    const auto startTime = std::chrono::high_resolution_clock::now();
    const Vec3 rawDirection = direction;
    direction = direction.NormalizedSafe();
    if (distance <= 0.0f || direction.LengthSquared() <= kEpsilon)
    {
        GEN_LOG_WARN(
            kLogCategory,
            "[PhysicsQueries::SweepCapsule] rejected invalid input center=(%.3f,%.3f,%.3f) dir=(%.3f,%.3f,%.3f) dist=%.6f",
            capsuleCenter.x,
            capsuleCenter.y,
            capsuleCenter.z,
            rawDirection.x,
            rawDirection.y,
            rawDirection.z,
            distance);
        return false;
    }

    bool found = false;
    f32 bestFraction = 1.0f;
    u32 testedColliders = 0;
    u32 passedFilter = 0;
    u32 excludedSelf = 0;
    u32 typeCounts[5]{};
    const f32 stepDistance = std::max(capsuleRadius * kSweepStepDistanceFactor, 0.01f);
    const i32 adaptiveMinSteps = (distance <= capsuleRadius * 0.75f)
        ? kSweepAdaptiveMinStepsNear
        : ((distance <= capsuleRadius * 2.0f) ? kSweepAdaptiveMinStepsMid : kSweepAdaptiveMinStepsFar);
    const i32 sweepSteps = std::clamp(
        static_cast<i32>(std::ceil(distance / stepDistance)),
        adaptiveMinSteps,
        kSweepMaxSteps);
    const Vec3 capsuleExtents(capsuleRadius,
                              capsuleHalfHeight + capsuleRadius,
                              capsuleRadius);
    const Vec3 sweepEndCenter = capsuleCenter + direction * distance;
    const AABB sweepBounds(
        Vec3::Min(capsuleCenter, sweepEndCenter) - capsuleExtents,
        Vec3::Max(capsuleCenter, sweepEndCenter) + capsuleExtents);

    ForEachPotentialCollider(registry, &sweepBounds, [&](ECS::Entity entity,
                                                          const Scene::TransformComponent& tx,
                                                          PhysicsColliderComponent& collider)
    {
        ++testedColliders;
        ++typeCounts[ColliderTypeToIndex(collider.type)];

        if ((filter.excludeEntity.IsValid() && entity == filter.excludeEntity)
            || (filter.excludeEntitySecondary.IsValid() && entity == filter.excludeEntitySecondary))
        {
            ++excludedSelf;
        }
        if (!PassesFilter(entity, collider, filter))
        {
            return;
        }
        ++passedFilter;

        SyncColliderWorldData(tx, collider);

        if (!collider.worldBounds.Intersects(sweepBounds))
        {
            return;
        }

        const TriangleMeshData* meshTriangleData = nullptr;
        const bool useMeshTriangles = (collider.type == ColliderType::Mesh)
            && ((meshTriangleData = GetTriangleMeshData(collider)) != nullptr);
        const Scene::MeshComponent* meshComponent =
            useMeshTriangles ? registry.TryGetComponent<Scene::MeshComponent>(entity) : nullptr;
        WorldTriangleMeshData* worldTriangleMeshData = nullptr;
        if (useMeshTriangles)
        {
            worldTriangleMeshData = GetWorldTriangleMeshData(entity, tx, *meshTriangleData);
            if (worldTriangleMeshData == nullptr
                || worldTriangleMeshData->worldPositions.size() != meshTriangleData->positions.size())
            {
                return;
            }
        }

        auto testContactAtFraction = [&](f32 fraction, Vec3& outNormal, f32& outPenetration) -> bool
        {
            const Vec3 sweepCenter = capsuleCenter + direction * (distance * fraction);
            if (useMeshTriangles)
            {
                return CapsuleTriangleMeshContact(
                    sweepCenter,
                    capsuleHalfHeight,
                    capsuleRadius,
                    direction,
                    *meshTriangleData,
                    *worldTriangleMeshData,
                    meshComponent,
                    outNormal,
                    outPenetration);
            }

            Scene::TransformComponent tempTx{};
            tempTx.localPosition = sweepCenter;

            PhysicsColliderComponent tempCollider{};
            tempCollider.type = ColliderType::Capsule;
            tempCollider.radius = capsuleRadius;
            tempCollider.height = (capsuleHalfHeight + capsuleRadius) * 2.0f;
            tempCollider.layers.layer = FirstLayerBitFromMask(collider.layers.mask);
            if (tempCollider.layers.layer == 0u)
            {
                return false;
            }
            tempCollider.layers.mask = 0xFFFFFFFFu;
            SyncColliderWorldData(tempTx, tempCollider);

            ContactManifold manifold{};
            if (!ComputeContact(ECS::Entity::Invalid(), tempTx, tempCollider, entity, tx, collider, manifold))
            {
                return false;
            }

            outNormal = manifold.normal;
            outPenetration = manifold.penetration;
            return true;
        };

        // Handle start-overlap explicitly so callers don't miss grounded contacts
        // when the capsule begins touching/penetrating due to integration drift.
        {
            Vec3 startNormal = Vec3::Up();
            f32 startPenetration = 0.0f;
            if (testContactAtFraction(0.0f, startNormal, startPenetration))
            {
                if (startPenetration <= kStartOverlapPenetrationEpsilon)
                {
                    return;
                }

                const f32 startNormalDotUpAbs = std::fabs(startNormal.Dot(Vec3::Up()));
                const bool horizontalSweep = std::fabs(direction.y) < kSweepHorizontalDirectionYThreshold;
                const bool supportLikeNormal = startNormalDotUpAbs >= kSweepSupportNormalDotThreshold;
                const f32 startApproach = startNormal.Dot(direction);
                const bool nonBlockingSupportTouch = horizontalSweep
                    && supportLikeNormal
                    && startApproach < kSweepSupportStartOverlapApproachThreshold;
                if (nonBlockingSupportTouch)
                {
                    // Horizontal movement frequently starts in floor support touch.
                    // Keep sweeping for forward blockers instead of terminating at
                    // fraction 0 with a non-blocking support contact.
                }
                else
                {
                    found = true;
                    bestFraction = 0.0f;
                    outHit.entity = entity;
                    outHit.fraction = 0.0f;
                    outHit.penetration = startPenetration;
                    outHit.startOverlap = true;
                    outHit.normal = startNormal;
                    outHit.point = capsuleCenter;
                    return;
                }
            }
        }

        f32 previousFraction = 0.0f;
        for (i32 step = 1; step <= sweepSteps; ++step)
        {
            const f32 fraction = static_cast<f32>(step) / static_cast<f32>(sweepSteps);
            if (fraction >= bestFraction)
            {
                break;
            }

            Vec3 contactNormal = Vec3::Up();
            f32 contactPenetration = 0.0f;
            if (testContactAtFraction(fraction, contactNormal, contactPenetration))
            {
                f32 resolvedFraction = fraction;
                Vec3 resolvedNormal = contactNormal;
                f32 resolvedPenetration = contactPenetration;

                if (step > 1 && kSweepRefinementIterations > 0)
                {
                    f32 lowerFraction = previousFraction;
                    f32 upperFraction = fraction;
                    for (i32 refine = 0; refine < kSweepRefinementIterations; ++refine)
                    {
                        const f32 midFraction = (lowerFraction + upperFraction) * 0.5f;
                        Vec3 midNormal = Vec3::Up();
                        f32 midPenetration = 0.0f;
                        if (testContactAtFraction(midFraction, midNormal, midPenetration))
                        {
                            upperFraction = midFraction;
                            resolvedFraction = midFraction;
                            resolvedNormal = midNormal;
                            resolvedPenetration = midPenetration;
                        }
                        else
                        {
                            lowerFraction = midFraction;
                        }
                    }
                }

                const Vec3 hitPoint = capsuleCenter + direction * (distance * resolvedFraction);
                found = true;
                bestFraction = resolvedFraction;
                outHit.entity = entity;
                outHit.fraction = resolvedFraction;
                outHit.penetration = resolvedPenetration;
                outHit.startOverlap = false;
                outHit.normal = resolvedNormal;
                outHit.point = hitPoint;
                break;
            }

            previousFraction = fraction;
        }
    });

    static u32 s_sweepFrames = 0;
    static f64 s_sweepMs = 0.0;
    ++s_sweepFrames;
    s_sweepMs += std::chrono::duration<f64, std::milli>(std::chrono::high_resolution_clock::now() - startTime).count();
    if (s_sweepFrames >= kDebugLogInterval)
    {
      //  GEN_LOG_INFO(
      //      kLogCategory,
      //      "[PhysicsQueries::SweepCapsule] avg=%.4fms tested=%u passed=%u excludedSelf=%u types(B/S/C/P)=(%u/%u/%u/%u) found=%d closest=%.4f center=(%.3f,%.3f,%.3f) dir=(%.3f,%.3f,%.3f) dist=%.3f",
      //      s_sweepMs / static_cast<f64>(s_sweepFrames),
      //      testedColliders,
      //      passedFilter,
      //      excludedSelf,
      //      typeCounts[0],
      //      typeCounts[1],
      //      typeCounts[2],
      //      typeCounts[3],
      //      found ? 1 : 0,
      //      closestHitDistance,
      //      capsuleCenter.x,
      //      capsuleCenter.y,
      //      capsuleCenter.z,
      //      direction.x,
      //      direction.y,
      //      direction.z,
      //      distance);
        s_sweepFrames = 0;
        s_sweepMs = 0.0;
    }

    return found;
}

} // namespace Genesis::Physics
