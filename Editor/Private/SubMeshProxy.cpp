/// @file SubMeshProxy.cpp
/// @brief Editor-only submesh proxy transforms and metadata helpers.

#include <Genesis/Editor/SubMeshProxy.h>
#include <Genesis/Runtime/EngineContext.h>
#include <Genesis/Asset/AssetDatabase.h>
#include <Genesis/Asset/AssetDescriptor.h>
#include <Genesis/Asset/AssetRegistry.h>
#include <Genesis/Asset/GenaReader.h>
#include <Genesis/Scene/MeshComponent.h>
#include <Genesis/Core/String/StringView.h>
#include <Genesis/Core/Math/GlmConfig.h>

#include <glm/gtx/matrix_decompose.hpp>

#include <cstring>
#include <filesystem>
#include <fstream>
#include <unordered_map>
#include <vector>

namespace Genesis::Editor
{

namespace
{
[[nodiscard]] u64 BuildAssetKey(Asset::AssetID assetId)
{
    return assetId.high ^ (assetId.low + 0x9e3779b97f4a7c15ull + (assetId.high << 6ull) + (assetId.high >> 2ull));
}

struct CachedSubMeshBoundsEntry
{
    i64 lastImportTime = 0;
    std::vector<AABB> bounds{};
};

[[nodiscard]] std::filesystem::path ResolveRuntimePath(const char* runtimePathStr)
{
    std::filesystem::path runtimePath(runtimePathStr != nullptr ? runtimePathStr : "");
    if (runtimePathStr == nullptr || runtimePathStr[0] == '\0')
    {
        return runtimePath;
    }

    if (runtimePath.is_absolute() && std::filesystem::exists(runtimePath))
    {
        return runtimePath;
    }

    if (std::filesystem::exists(runtimePath))
    {
        return runtimePath;
    }

    std::filesystem::path probe = std::filesystem::current_path();
    for (u32 i = 0; i < 8; ++i)
    {
        const std::filesystem::path candidate = probe / runtimePath;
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

    return runtimePath;
}
} // namespace

bool SubMeshProxyStore::Has(ECS::Entity entity, u32 subMeshIndex) const
{
    return m_proxies.find(BuildKey(entity, subMeshIndex)) != m_proxies.end();
}

SubMeshProxyTransform SubMeshProxyStore::Get(ECS::Entity entity, u32 subMeshIndex) const
{
    const auto it = m_proxies.find(BuildKey(entity, subMeshIndex));
    return (it != m_proxies.end()) ? it->second : SubMeshProxyTransform{};
}

SubMeshProxyTransform& SubMeshProxyStore::GetOrCreate(ECS::Entity entity, u32 subMeshIndex)
{
    return m_proxies[BuildKey(entity, subMeshIndex)];
}

void SubMeshProxyStore::Set(ECS::Entity entity, u32 subMeshIndex, const SubMeshProxyTransform& value)
{
    const SubMeshProxyKey key = BuildKey(entity, subMeshIndex);
    if (value.IsIdentity())
    {
        m_proxies.erase(key);
        return;
    }

    m_proxies[key] = value;
}

void SubMeshProxyStore::Remove(ECS::Entity entity, u32 subMeshIndex)
{
    m_proxies.erase(BuildKey(entity, subMeshIndex));
}

void SubMeshProxyStore::RemoveEntity(ECS::Entity entity)
{
    for (auto it = m_proxies.begin(); it != m_proxies.end(); )
    {
        if (it->first.entity == entity)
        {
            it = m_proxies.erase(it);
            continue;
        }
        ++it;
    }
}

void SubMeshProxyStore::Clear()
{
    m_proxies.clear();
}

SubMeshProxyKey SubMeshProxyStore::BuildKey(ECS::Entity entity, u32 subMeshIndex)
{
    return SubMeshProxyKey{entity, subMeshIndex};
}

Vec3 GetSubMeshLocalPivot(const AABB& localBounds)
{
    if (!localBounds.IsValid())
    {
        return Vec3::Zero();
    }

    return (localBounds.min + localBounds.max) * 0.5f;
}

Mat4x4 ComposeSubMeshProxyGizmoMatrix(const Mat4x4& parentWorld,
                                      Vec3 localPivot,
                                      const SubMeshProxyTransform& proxy)
{
    return parentWorld
        * Mat4x4::Translation(localPivot)
        * proxy.ToLocalMatrix();
}

Mat4x4 ComposeSubMeshProxyRenderMatrix(const Mat4x4& parentWorld,
                                       Vec3 localPivot,
                                       const SubMeshProxyTransform& proxy)
{
    return ComposeSubMeshProxyGizmoMatrix(parentWorld, localPivot, proxy)
        * Mat4x4::Translation(-localPivot);
}

bool DecomposeSubMeshProxyFromGizmo(const Mat4x4& parentWorld,
                                    Vec3 localPivot,
                                    const Mat4x4& gizmoWorld,
                                    SubMeshProxyTransform& outProxy)
{
    const glm::mat4 localMat =
        glm::inverse(static_cast<glm::mat4>(parentWorld * Mat4x4::Translation(localPivot)))
        * static_cast<glm::mat4>(gizmoWorld);

    glm::vec3 scale{};
    glm::quat rotation{};
    glm::vec3 translation{};
    glm::vec3 skew{};
    glm::vec4 perspective{};
    if (!glm::decompose(localMat, scale, rotation, translation, skew, perspective))
    {
        return false;
    }

    outProxy.localPosition = Vec3(translation.x, translation.y, translation.z);
    outProxy.localRotation = Quat(rotation);
    outProxy.localScale = Vec3(scale.x, scale.y, scale.z);
    return true;
}

bool TryResolveSubMeshLocalBounds(const Scene::MeshComponent& mesh,
                                  Runtime::EngineContext& ctx,
                                  u32 subMeshIndex,
                                  AABB& outBounds)
{
    outBounds = AABB{};

    if (!mesh.meshAssetId.IsValid() || ctx.assetDatabase == nullptr)
    {
        return false;
    }

    const Asset::AssetDescriptor* desc = ctx.assetDatabase->FindByID(mesh.meshAssetId);
    if (desc == nullptr || desc->runtimePath[0] == '\0')
    {
        return false;
    }

    const u64 cacheKey = BuildAssetKey(desc->assetId);
    static std::unordered_map<u64, CachedSubMeshBoundsEntry> s_subMeshBoundsCache;

    const auto cached = s_subMeshBoundsCache.find(cacheKey);
    if (cached != s_subMeshBoundsCache.end() && cached->second.lastImportTime == desc->lastImportTime)
    {
        if (subMeshIndex >= cached->second.bounds.size())
        {
            return false;
        }

        outBounds = cached->second.bounds[subMeshIndex];
        return outBounds.IsValid();
    }

    auto cacheFromView = [&](const Asset::GenaMeshView& view) -> bool
    {
        CachedSubMeshBoundsEntry entry{};
        entry.lastImportTime = desc->lastImportTime;

        if (view.subMeshCount > 0 && view.HasSubMeshBounds())
        {
            entry.bounds.assign(view.subMeshCount, AABB{});
            for (u32 i = 0; i < view.subMeshCount; ++i)
            {
                entry.bounds[i] = view.GetSubMeshBounds(i);
            }
        }

        s_subMeshBoundsCache[cacheKey] = static_cast<CachedSubMeshBoundsEntry&&>(entry);
        const auto fresh = s_subMeshBoundsCache.find(cacheKey);
        if (fresh == s_subMeshBoundsCache.end() || subMeshIndex >= fresh->second.bounds.size())
        {
            return false;
        }

        outBounds = fresh->second.bounds[subMeshIndex];
        return outBounds.IsValid();
    };

    if (ctx.assetRegistry != nullptr)
    {
        const usize runtimePathLen = std::strlen(desc->runtimePath);
        const Asset::AssetHandleBase handle =
            ctx.assetRegistry->FindHandleByPath(StringView(desc->runtimePath, runtimePathLen));
        if (handle.IsValid())
        {
            const auto stateResult = ctx.assetRegistry->GetState(handle);
            if (stateResult.IsOk() && stateResult.Value() == Asset::AssetLoadState::Loaded)
            {
                const auto dataResult = ctx.assetRegistry->GetBinaryData(handle);
                if (dataResult.IsOk())
                {
                    const Span<const u8> data = dataResult.Value();
                    if (data.Data() != nullptr && data.Size() > 0)
                    {
                        const auto docResult = Asset::ParseGenaDocument(data);
                        if (docResult.IsOk())
                        {
                            const auto meshResult = Asset::ParseGenaMesh(docResult.Value());
                            if (meshResult.IsOk() && cacheFromView(meshResult.Value()))
                            {
                                return true;
                            }
                        }
                    }
                }
            }
        }
    }

    const std::filesystem::path runtimePath = ResolveRuntimePath(desc->runtimePath);
    std::ifstream file(runtimePath, std::ios::binary | std::ios::ate);
    if (!file.is_open())
    {
        return false;
    }

    const std::streamsize fileSize = file.tellg();
    if (fileSize <= 0)
    {
        return false;
    }

    std::vector<u8> bytes(static_cast<usize>(fileSize));
    file.seekg(0, std::ios::beg);
    if (!file.read(reinterpret_cast<char*>(bytes.data()), fileSize))
    {
        return false;
    }

    const auto docResult = Asset::ParseGenaDocument(Span<const u8>(bytes.data(), bytes.size()));
    if (docResult.IsError())
    {
        return false;
    }

    const auto meshResult = Asset::ParseGenaMesh(docResult.Value());
    return meshResult.IsOk() && cacheFromView(meshResult.Value());
}

} // namespace Genesis::Editor
