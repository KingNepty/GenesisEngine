#pragma once

/// @file SubMeshProxy.h
/// @brief Editor-only submesh proxy transforms for viewport manipulation.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/AABB.h>
#include <Genesis/Core/Math/Mat4x4.h>
#include <Genesis/Core/Math/Quat.h>
#include <Genesis/Core/Math/Vec3.h>
#include <Genesis/ECS/Entity.h>
#include <unordered_map>

namespace Genesis::Scene
{
struct MeshComponent;
}

namespace Genesis::Runtime
{
struct EngineContext;
}

namespace Genesis::Editor
{

struct SubMeshProxyKey
{
    ECS::Entity entity = ECS::Entity::Invalid();
    u32         subMeshIndex = 0;

    [[nodiscard]] bool operator==(const SubMeshProxyKey& rhs) const
    {
        return entity == rhs.entity && subMeshIndex == rhs.subMeshIndex;
    }
};

struct SubMeshProxyKeyHash
{
    [[nodiscard]] usize operator()(const SubMeshProxyKey& key) const
    {
        const u64 entityBits = static_cast<u64>(key.entity.index)
            | (static_cast<u64>(key.entity.generation) << 32ull);
        const u64 mixed = entityBits ^ (static_cast<u64>(key.subMeshIndex) * 0x9E3779B97F4A7C15ull);
        return static_cast<usize>(mixed);
    }
};

/// @brief Editor-only local delta transform applied to a submesh proxy.
struct SubMeshProxyTransform
{
    Vec3 localPosition = Vec3::Zero();
    Quat localRotation = Quat::Identity();
    Vec3 localScale    = Vec3::One();

    [[nodiscard]] Mat4x4 ToLocalMatrix() const
    {
        return Mat4x4::TRS(localPosition, localRotation, localScale);
    }

    [[nodiscard]] bool IsIdentity(f32 epsilon = kEpsilon) const
    {
        return localPosition.ApproxEqual(Vec3::Zero(), epsilon)
            && localRotation.ApproxEqual(Quat::Identity(), epsilon)
            && localScale.ApproxEqual(Vec3::One(), epsilon);
    }
};

/// @brief Sparse editor-only store of per-entity submesh proxy transforms.
class SubMeshProxyStore
{
public:
    [[nodiscard]] bool Has(ECS::Entity entity, u32 subMeshIndex) const;
    [[nodiscard]] SubMeshProxyTransform Get(ECS::Entity entity, u32 subMeshIndex) const;
    SubMeshProxyTransform& GetOrCreate(ECS::Entity entity, u32 subMeshIndex);

    void Set(ECS::Entity entity, u32 subMeshIndex, const SubMeshProxyTransform& value);
    void Remove(ECS::Entity entity, u32 subMeshIndex);
    void RemoveEntity(ECS::Entity entity);
    void Clear();

private:
    [[nodiscard]] static SubMeshProxyKey BuildKey(ECS::Entity entity, u32 subMeshIndex);

    std::unordered_map<SubMeshProxyKey, SubMeshProxyTransform, SubMeshProxyKeyHash> m_proxies;
};

/// @brief Returns the local pivot used to manipulate a submesh proxy.
[[nodiscard]] Vec3 GetSubMeshLocalPivot(const AABB& localBounds);

/// @brief Builds the gizmo-space matrix for a submesh proxy pivot.
[[nodiscard]] Mat4x4 ComposeSubMeshProxyGizmoMatrix(const Mat4x4& parentWorld,
                                                   Vec3 localPivot,
                                                   const SubMeshProxyTransform& proxy);

/// @brief Builds the final raster transform for a submesh proxy.
[[nodiscard]] Mat4x4 ComposeSubMeshProxyRenderMatrix(const Mat4x4& parentWorld,
                                                    Vec3 localPivot,
                                                    const SubMeshProxyTransform& proxy);

/// @brief Converts a manipulated gizmo matrix back into a local proxy transform.
[[nodiscard]] bool DecomposeSubMeshProxyFromGizmo(const Mat4x4& parentWorld,
                                                  Vec3 localPivot,
                                                  const Mat4x4& gizmoWorld,
                                                  SubMeshProxyTransform& outProxy);

/// @brief Resolves a submesh local bounds record from mesh asset metadata.
[[nodiscard]] bool TryResolveSubMeshLocalBounds(const Scene::MeshComponent& mesh,
                                                Runtime::EngineContext& ctx,
                                                u32 subMeshIndex,
                                                AABB& outBounds);

} // namespace Genesis::Editor
