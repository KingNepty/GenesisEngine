/// @file ViewportPanel.cpp
/// @brief Editor viewport panel -- displays offscreen render via ImGui::Image.

#include <Genesis/Editor/Panels/ViewportPanel.h>
#include <Genesis/Editor/AssetDragDropPayload.h>
#include <Genesis/Editor/EditorSelectionSystem.h>
#include <Genesis/Editor/EditorState.h>
#include <Genesis/Editor/FontAwesomeIcons.h>
#include <Genesis/Editor/EditorCamera.h>
#include <Genesis/Editor/EditorPreferences.h>
#include <Genesis/Editor/Gizmos.h>
#include <Genesis/Editor/GizmoRenderer.h>
#include <Genesis/Editor/SubMeshProxy.h>
#include <Genesis/Editor/UndoRedo.h>
#include <Genesis/Runtime/EngineContext.h>
#include <Genesis/Runtime/AssetManager.h>
#include <Genesis/Asset/AssetDatabase.h>
#include <Genesis/Asset/AssetDescriptor.h>
#include <Genesis/Asset/AssetRegistry.h>
#include <Genesis/Asset/GenaReader.h>
#include <Genesis/Renderer/Renderer.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/Scene/TransformSystem.h>
#include <Genesis/Scene/MeshComponent.h>
#include <Genesis/Scene/SkeletalAnimationComponent.h>
#include <Genesis/Scene/MaterialComponent.h>
#include <Genesis/Scene/LightComponent.h>
#include <Genesis/Scene/CameraComponent.h>
#include <Genesis/Scene/NameComponent.h>
#include <Genesis/Scene/AnimatorSource.h>
#include <Genesis/Scene/SceneSerializer.h>
#include <Genesis/Scene/VisualScriptComponent.h>
#include <Genesis/Scene/World.h>
#include <Genesis/Physics/PhysicsComponents.h>
#include <Genesis/Gameplay/GameplayComponents.h>
#include <Genesis/Core/Math/AABB.h>
#include <Genesis/Core/Math/GlmConfig.h>
#include <Genesis/Core/Log/Log.h>
#include <Genesis/Core/Memory/SystemAllocator.h>
#include <imgui.h>
#include <ImGuizmo.h>

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <unordered_map>
#include <vector>

namespace
{

[[nodiscard]] static Genesis::AABB GetMeshLocalBounds(Genesis::Scene::MeshGeometryType type)
{
    using Genesis::Vec3;

    switch (type)
    {
        case Genesis::Scene::MeshGeometryType::Plane:
            return Genesis::AABB(Vec3(-0.5f, -0.02f, -0.5f), Vec3(0.5f, 0.02f, 0.5f));
        case Genesis::Scene::MeshGeometryType::TerrainPatch:
            return Genesis::AABB(Vec3(0.0f, -0.02f, 0.0f), Vec3(1.0f, 0.02f, 1.0f));
        case Genesis::Scene::MeshGeometryType::Sphere:
            return Genesis::AABB(Vec3(-0.5f, -0.5f, -0.5f), Vec3(0.5f, 0.5f, 0.5f));
        case Genesis::Scene::MeshGeometryType::Cylinder:
            return Genesis::AABB(Vec3(-0.5f, -0.5f, -0.5f), Vec3(0.5f, 0.5f, 0.5f));
        case Genesis::Scene::MeshGeometryType::Cone:
            return Genesis::AABB(Vec3(-0.5f, -0.5f, -0.5f), Vec3(0.5f, 0.5f, 0.5f));
        case Genesis::Scene::MeshGeometryType::Capsule:
            return Genesis::AABB(Vec3(-0.5f, -0.5f, -0.5f), Vec3(0.5f, 0.5f, 0.5f));
        case Genesis::Scene::MeshGeometryType::Grid:
            return Genesis::AABB(Vec3(-0.5f, -0.02f, -0.5f), Vec3(0.5f, 0.02f, 0.5f));
        case Genesis::Scene::MeshGeometryType::Cube:
        default:
            return Genesis::AABB(Vec3(-0.5f, -0.5f, -0.5f), Vec3(0.5f, 0.5f, 0.5f));
    }
}

[[nodiscard]] static Genesis::AABB TransformBounds(
    const Genesis::AABB& local,
    const Genesis::Mat4x4& world)
{
    using Genesis::Vec3;

    const Vec3 corners[8] = {
        Vec3(local.min.x, local.min.y, local.min.z),
        Vec3(local.max.x, local.min.y, local.min.z),
        Vec3(local.min.x, local.max.y, local.min.z),
        Vec3(local.max.x, local.max.y, local.min.z),
        Vec3(local.min.x, local.min.y, local.max.z),
        Vec3(local.max.x, local.min.y, local.max.z),
        Vec3(local.min.x, local.max.y, local.max.z),
        Vec3(local.max.x, local.max.y, local.max.z),
    };

    Genesis::AABB worldBounds;
    for (Genesis::u32 i = 0; i < 8; ++i)
    {
        worldBounds.Expand(world.TransformPoint(corners[i]));
    }
    return worldBounds;
}

[[nodiscard]] static bool BuildPickRay(const Genesis::Scene::Camera& camera,
                                       Genesis::f32 localMouseX,
                                       Genesis::f32 localMouseY,
                                       Genesis::f32 viewportWidth,
                                       Genesis::f32 viewportHeight,
                                       Genesis::Vec3& outOrigin,
                                       Genesis::Vec3& outDirection)
{
    if (viewportWidth <= 0.0f || viewportHeight <= 0.0f)
    {
        return false;
    }

    const Genesis::f32 ndcX = (localMouseX / viewportWidth) * 2.0f - 1.0f;
    const Genesis::f32 ndcY = 1.0f - (localMouseY / viewportHeight) * 2.0f;

    outOrigin = camera.position;

    const Genesis::f32 tanHalfFov = std::tan(camera.fovY * 0.5f);
    const Genesis::Vec3 dir = Genesis::Vec3(
        camera.Right() * (ndcX * camera.aspectRatio * tanHalfFov) +
        camera.Up() * (ndcY * tanHalfFov) +
        camera.Forward()).NormalizedSafe();

    outDirection = dir;
    if (outDirection.LengthSquared() <= Genesis::kEpsilon)
    {
        return false;
    }

    return true;
}

[[nodiscard]] static std::filesystem::path ResolveRuntimePath(const char* runtimePathStr)
{
    std::filesystem::path runtimePath(runtimePathStr);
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
    for (Genesis::u32 i = 0; i < 8; ++i)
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

struct MeshViewStorage
{
    Genesis::Asset::GenaMeshView view{};
    std::vector<Genesis::u8>      ownedBytes{};
    bool                          valid = false;
};

struct AssetIdKey
{
    Genesis::u64 high = 0;
    Genesis::u64 low = 0;

    [[nodiscard]] bool operator==(const AssetIdKey& rhs) const
    {
        return high == rhs.high && low == rhs.low;
    }
};

struct AssetIdKeyHash
{
    [[nodiscard]] Genesis::usize operator()(const AssetIdKey& key) const
    {
        const Genesis::u64 mixed = key.high ^ (key.low + 0x9E3779B97F4A7C15ull + (key.high << 6ull) + (key.high >> 2ull));
        return static_cast<Genesis::usize>(mixed);
    }
};

struct CachedMeshViewEntry
{
    MeshViewStorage storage{};
    bool hasResolved = false;
};

static std::unordered_map<AssetIdKey, CachedMeshViewEntry, AssetIdKeyHash> g_meshViewCache{};

static void ClearViewportMeshViewCache()
{
    g_meshViewCache.clear();
}

[[nodiscard]] static bool ParseMeshViewFromOwnedBytes(MeshViewStorage& storage)
{
    storage.view = Genesis::Asset::GenaMeshView{};
    storage.valid = false;

    if (storage.ownedBytes.empty())
    {
        return false;
    }

    const auto doc = Genesis::Asset::ParseGenaDocument(
        Genesis::Span<const Genesis::u8>(storage.ownedBytes.data(), storage.ownedBytes.size()));
    if (doc.IsError())
    {
        return false;
    }

    const auto meshViewResult = Genesis::Asset::ParseGenaMesh(doc.Value());
    if (meshViewResult.IsError())
    {
        return false;
    }

    storage.view = meshViewResult.Value();
    storage.valid = true;
    return true;
}

[[nodiscard]] static bool TryReadMeshIndex(const Genesis::Asset::GenaMeshView& view,
                                           Genesis::u32 indexOffset,
                                           Genesis::u32& outVertexIndex)
{
    outVertexIndex = 0;

    if (view.indexElementSize == sizeof(Genesis::u16))
    {
        const Genesis::usize byteOffset = static_cast<Genesis::usize>(indexOffset) * sizeof(Genesis::u16);
        if (byteOffset > view.indexData.Size()
            || (view.indexData.Size() - byteOffset) < sizeof(Genesis::u16))
        {
            return false;
        }

        Genesis::u16 value = 0;
        std::memcpy(&value, view.indexData.Data() + byteOffset, sizeof(Genesis::u16));
        outVertexIndex = static_cast<Genesis::u32>(value);
        return true;
    }

    if (view.indexElementSize == sizeof(Genesis::u32))
    {
        const Genesis::usize byteOffset = static_cast<Genesis::usize>(indexOffset) * sizeof(Genesis::u32);
        if (byteOffset > view.indexData.Size()
            || (view.indexData.Size() - byteOffset) < sizeof(Genesis::u32))
        {
            return false;
        }

        Genesis::u32 value = 0;
        std::memcpy(&value, view.indexData.Data() + byteOffset, sizeof(Genesis::u32));
        outVertexIndex = value;
        return true;
    }

    return false;
}

[[nodiscard]] static bool TryReadMeshPosition(const Genesis::Asset::GenaMeshView& view,
                                              Genesis::u32 vertexIndex,
                                              Genesis::Vec3& outPosition)
{
    outPosition = Genesis::Vec3::Zero();

    if (view.vertexStride < sizeof(float) * 3u)
    {
        return false;
    }

    const Genesis::usize byteOffset = static_cast<Genesis::usize>(vertexIndex)
        * static_cast<Genesis::usize>(view.vertexStride);
    if (byteOffset > view.vertexData.Size()
        || (view.vertexData.Size() - byteOffset) < (sizeof(float) * 3u))
    {
        return false;
    }

    float xyz[3] = {};
    std::memcpy(xyz, view.vertexData.Data() + byteOffset, sizeof(xyz));
    outPosition = Genesis::Vec3(xyz[0], xyz[1], xyz[2]);
    return true;
}

[[nodiscard]] static bool ComputeIndexRangeLocalBounds(const Genesis::Asset::GenaMeshView& view,
                                                       Genesis::u32 indexOffset,
                                                       Genesis::u32 indexCount,
                                                       Genesis::AABB& outBounds)
{
    outBounds = Genesis::AABB{};

    if (indexCount == 0 || view.vertexCount == 0 || view.indexCount == 0)
    {
        return false;
    }

    if (indexOffset > view.indexCount || (view.indexCount - indexOffset) < indexCount)
    {
        return false;
    }

    for (Genesis::u32 i = 0; i < indexCount; ++i)
    {
        Genesis::u32 vertexIndex = 0;
        if (!TryReadMeshIndex(view, indexOffset + i, vertexIndex))
        {
            return false;
        }

        if (vertexIndex >= view.vertexCount)
        {
            return false;
        }

        Genesis::Vec3 position{};
        if (!TryReadMeshPosition(view, vertexIndex, position))
        {
            return false;
        }

        outBounds.Expand(position);
    }

    return outBounds.IsValid();
}

[[nodiscard]] static bool TryResolveMeshView(const Genesis::Scene::MeshComponent& mesh,
                                             Genesis::Runtime::EngineContext& ctx,
                                             MeshViewStorage& outStorage)
{
    outStorage = MeshViewStorage{};

    if (!mesh.meshAssetId.IsValid() || ctx.assetDatabase == nullptr)
    {
        return false;
    }

    const AssetIdKey meshKey{ mesh.meshAssetId.high, mesh.meshAssetId.low };
    const auto cached = g_meshViewCache.find(meshKey);
    if (cached != g_meshViewCache.end() && cached->second.hasResolved && cached->second.storage.valid)
    {
        outStorage = cached->second.storage;
        return true;
    }

    const Genesis::Asset::AssetDescriptor* desc = ctx.assetDatabase->FindByID(mesh.meshAssetId);
    if (desc == nullptr || desc->runtimePath[0] == '\0')
    {
        return false;
    }

    if (ctx.assetRegistry != nullptr)
    {
        const Genesis::Asset::AssetHandleBase handle =
            ctx.assetRegistry->FindHandleByPath(Genesis::StringView(desc->runtimePath, std::strlen(desc->runtimePath)));
        if (handle.IsValid())
        {
            const auto state = ctx.assetRegistry->GetState(handle);
            if (state.IsOk() && state.Value() == Genesis::Asset::AssetLoadState::Loaded)
            {
                const auto dataResult = ctx.assetRegistry->GetBinaryData(handle);
                if (dataResult.IsOk())
                {
                    const Genesis::Span<const Genesis::u8> data = dataResult.Value();
                    if (data.Data() != nullptr && data.Size() > 0)
                    {
                        outStorage.ownedBytes.assign(data.Data(), data.Data() + data.Size());
                        if (ParseMeshViewFromOwnedBytes(outStorage))
                        {
                            g_meshViewCache[meshKey] = CachedMeshViewEntry{ outStorage, true };
                            return true;
                        }
                    }
                }
            }
        }
    }

    std::filesystem::path runtimePath = ResolveRuntimePath(desc->runtimePath);
    if (!std::filesystem::exists(runtimePath))
    {
        return false;
    }

    std::ifstream file(runtimePath, std::ios::binary | std::ios::ate);
    if (!file.is_open())
    {
        return false;
    }

    const std::streamsize size = file.tellg();
    if (size <= 0)
    {
        return false;
    }

    outStorage.ownedBytes.resize(static_cast<Genesis::usize>(size));
    file.seekg(0, std::ios::beg);
    if (!file.read(reinterpret_cast<char*>(outStorage.ownedBytes.data()), size))
    {
        outStorage.ownedBytes.clear();
        return false;
    }

    if (!ParseMeshViewFromOwnedBytes(outStorage))
    {
        outStorage.ownedBytes.clear();
        return false;
    }

    // Only cache successful resolution so we retry when asset loads later (avoids flicker).
    if (outStorage.valid)
    {
        g_meshViewCache[meshKey] = CachedMeshViewEntry{ outStorage, true };
    }
    return outStorage.valid;
}

[[nodiscard]] static bool ProjectWorldPoint(const Genesis::Mat4x4& viewProj,
                                            Genesis::Vec3 worldPoint,
                                            const ImVec2& imageMin,
                                            Genesis::f32 viewportWidth,
                                            Genesis::f32 viewportHeight,
                                            Genesis::f32 uvMinX,
                                            Genesis::f32 uvMinY,
                                            Genesis::f32 uvMaxX,
                                            Genesis::f32 uvMaxY,
                                            ImVec2& outPoint)
{
    const glm::vec4 clip = static_cast<glm::mat4>(viewProj) * glm::vec4(worldPoint.Glm(), 1.0f);
    if (clip.w <= Genesis::kEpsilon)
    {
        return false;
    }

    const glm::vec3 ndc = glm::vec3(clip) / clip.w;
    if (ndc.z < -0.25f || ndc.z > 1.25f)
    {
        return false;
    }

    const Genesis::f32 uvSpanX = uvMaxX - uvMinX;
    const Genesis::f32 uvSpanY = uvMaxY - uvMinY;
    if (uvSpanX <= 0.0f || uvSpanY <= 0.0f)
    {
        return false;
    }

    const Genesis::f32 normalizedX = (((ndc.x * 0.5f) + 0.5f) - uvMinX) / uvSpanX;
    const Genesis::f32 normalizedY = ((1.0f - ((ndc.y * 0.5f) + 0.5f)) - uvMinY) / uvSpanY;

    outPoint.x = imageMin.x + normalizedX * viewportWidth;
    outPoint.y = imageMin.y + normalizedY * viewportHeight;
    return true;
}

[[nodiscard]] static bool ComputeSelectionWorldBounds(Genesis::ECS::Entity entity,
                                                      const Genesis::Editor::EditorState& state,
                                                      Genesis::ECS::Registry& registry,
                                                      Genesis::Runtime::EngineContext& ctx,
                                                      const Genesis::Editor::SubMeshProxyStore& subMeshProxyStore,
                                                      Genesis::AABB& outWorldBounds)
{
    outWorldBounds = Genesis::AABB{};

    const auto* transform = registry.TryGetComponent<Genesis::Scene::TransformComponent>(entity);
    if (transform == nullptr)
    {
        return false;
    }

    const auto* mesh = registry.TryGetComponent<Genesis::Scene::MeshComponent>(entity);
    if (mesh == nullptr)
    {
        return false;
    }

    MeshViewStorage storage{};
    if (TryResolveMeshView(*mesh, ctx, storage))
    {
        if (storage.view.subMeshCount > 0)
        {
            const bool useSelectedSubMesh =
                (state.selectedEntity == entity)
                && state.HasSubMeshSelection()
                && (state.selectedSubMeshIndex < storage.view.subMeshCount);

            const Genesis::u32 firstSubMesh = useSelectedSubMesh ? state.selectedSubMeshIndex : 0u;
            const Genesis::u32 lastSubMeshExclusive =
                useSelectedSubMesh ? (state.selectedSubMeshIndex + 1u) : storage.view.subMeshCount;

            for (Genesis::u32 subMeshIndex = firstSubMesh; subMeshIndex < lastSubMeshExclusive; ++subMeshIndex)
            {
                Genesis::AABB localBounds{};
                if (storage.view.HasSubMeshBounds())
                {
                    localBounds = storage.view.GetSubMeshBounds(subMeshIndex);
                }
                else
                {
                    const Genesis::Asset::GenaMeshSubMesh subMesh = storage.view.GetSubMesh(subMeshIndex);
                    if (!ComputeIndexRangeLocalBounds(
                            storage.view,
                            subMesh.indexOffset,
                            subMesh.indexCount,
                            localBounds))
                    {
                        continue;
                    }
                }

                if (!localBounds.IsValid())
                {
                    continue;
                }

                Genesis::Mat4x4 world = transform->worldMatrix;
                if (state.mode == Genesis::Editor::EditorMode::Edit)
                {
                    const Genesis::Vec3 localPivot = Genesis::Editor::GetSubMeshLocalPivot(localBounds);
                    const Genesis::Editor::SubMeshProxyTransform proxy = subMeshProxyStore.Get(entity, subMeshIndex);
                    world = Genesis::Editor::ComposeSubMeshProxyRenderMatrix(transform->worldMatrix, localPivot, proxy);
                }

                outWorldBounds.Expand(TransformBounds(localBounds, world));
            }
        }
        else
        {
            Genesis::AABB localBounds{};
            if (ComputeIndexRangeLocalBounds(storage.view, 0u, storage.view.indexCount, localBounds))
            {
                outWorldBounds = TransformBounds(localBounds, transform->worldMatrix);
            }
        }

        if (outWorldBounds.IsValid())
        {
            return true;
        }
    }

    // For imported meshes (meshAssetId set), only show bounds from asset data.
    // Do not fall back to procedural geometry box — that caused a wrong "standard box"
    // and flickering when resolution alternated.
    if (mesh->meshAssetId.IsValid())
    {
        return false;
    }

    const Genesis::AABB localBounds = GetMeshLocalBounds(mesh->geometryType);
    if (!localBounds.IsValid())
    {
        return false;
    }

    outWorldBounds = TransformBounds(localBounds, transform->worldMatrix);
    return outWorldBounds.IsValid();
}

[[maybe_unused]] static void DrawSelectionOverlay(const Genesis::Editor::EditorState& state,
                                 const Genesis::Editor::EditorPreferences& preferences,
                                 Genesis::ECS::Registry& registry,
                                 Genesis::Runtime::EngineContext& ctx,
                                 const Genesis::Editor::SubMeshProxyStore& subMeshProxyStore,
                                 const Genesis::Scene::Camera& camera,
                                 const ImVec2& imageMin,
                                 Genesis::f32 viewportWidth,
                                 Genesis::f32 viewportHeight)
{
    if (!state.HasSelection() || !registry.IsAlive(state.selectedEntity))
    {
        return;
    }

    Genesis::AABB worldBounds{};
    if (!ComputeSelectionWorldBounds(state.selectedEntity, state, registry, ctx, subMeshProxyStore, worldBounds))
    {
        return;
    }

    const Genesis::Vec3 corners[8] = {
        Genesis::Vec3(worldBounds.min.x, worldBounds.min.y, worldBounds.min.z),
        Genesis::Vec3(worldBounds.max.x, worldBounds.min.y, worldBounds.min.z),
        Genesis::Vec3(worldBounds.min.x, worldBounds.max.y, worldBounds.min.z),
        Genesis::Vec3(worldBounds.max.x, worldBounds.max.y, worldBounds.min.z),
        Genesis::Vec3(worldBounds.min.x, worldBounds.min.y, worldBounds.max.z),
        Genesis::Vec3(worldBounds.max.x, worldBounds.min.y, worldBounds.max.z),
        Genesis::Vec3(worldBounds.min.x, worldBounds.max.y, worldBounds.max.z),
        Genesis::Vec3(worldBounds.max.x, worldBounds.max.y, worldBounds.max.z),
    };

    ImVec2 screenPoints[8] = {};
    bool projected[8] = {};
    // The camera projection used by the renderer is Vulkan Y-flipped.
    // ImGui draw-list overlays are screen-space and expect non-flipped projection,
    // same as ImGuizmo handling.
    glm::mat4 viewMat = static_cast<glm::mat4>(camera.GetViewMatrix());
    glm::mat4 projMat = static_cast<glm::mat4>(camera.GetProjectionMatrix());
    projMat[1][1] *= -1.0f;
    const Genesis::Mat4x4 viewProj = Genesis::Mat4x4(projMat * viewMat);
    Genesis::u32 projectedCount = 0;
    for (Genesis::u32 i = 0; i < 8; ++i)
    {
        if (ProjectWorldPoint(viewProj,
                              corners[i],
                              imageMin,
                              viewportWidth,
                              viewportHeight,
                              state.viewportUvMinX,
                              state.viewportUvMinY,
                              state.viewportUvMaxX,
                              state.viewportUvMaxY,
                              screenPoints[i]))
        {
            projected[i] = true;
            ++projectedCount;
        }
    }

    if (projectedCount == 0)
    {
        return;
    }

    const ImU32 color = ImGui::ColorConvertFloat4ToU32(
        ImVec4(preferences.selectionColor.x, preferences.selectionColor.y, preferences.selectionColor.z, 1.0f));
    const float thickness = (preferences.selectionLineThickness < 1.0f)
        ? 1.0f
        : preferences.selectionLineThickness;
    ImDrawList* drawList = ImGui::GetWindowDrawList();

    if (preferences.selectionVisualMode == Genesis::Editor::SelectionVisualMode::Outline)
    {
        ImVec2 minPoint(Genesis::kF32Max, Genesis::kF32Max);
        ImVec2 maxPoint(Genesis::kF32Lowest, Genesis::kF32Lowest);
        for (Genesis::u32 i = 0; i < 8; ++i)
        {
            if (!projected[i])
            {
                continue;
            }

            minPoint.x = (screenPoints[i].x < minPoint.x) ? screenPoints[i].x : minPoint.x;
            minPoint.y = (screenPoints[i].y < minPoint.y) ? screenPoints[i].y : minPoint.y;
            maxPoint.x = (screenPoints[i].x > maxPoint.x) ? screenPoints[i].x : maxPoint.x;
            maxPoint.y = (screenPoints[i].y > maxPoint.y) ? screenPoints[i].y : maxPoint.y;
        }

        const float padding = (preferences.selectionOutlinePadding < 0.0f)
            ? 0.0f
            : preferences.selectionOutlinePadding;
        minPoint.x -= padding;
        minPoint.y -= padding;
        maxPoint.x += padding;
        maxPoint.y += padding;
        drawList->AddRect(minPoint, maxPoint, color, 0.0f, 0, thickness);
        return;
    }

    static constexpr Genesis::u32 kBoxEdges[12][2] = {
        {0, 1}, {1, 3}, {3, 2}, {2, 0},
        {4, 5}, {5, 7}, {7, 6}, {6, 4},
        {0, 4}, {1, 5}, {2, 6}, {3, 7},
    };

    for (Genesis::u32 edgeIndex = 0; edgeIndex < 12; ++edgeIndex)
    {
        const Genesis::u32 a = kBoxEdges[edgeIndex][0];
        const Genesis::u32 b = kBoxEdges[edgeIndex][1];
        if (!projected[a] || !projected[b])
        {
            continue;
        }
        drawList->AddLine(screenPoints[a], screenPoints[b], color, thickness);
    }
}

[[maybe_unused]] static void DrawSkeletalDebugOverlay(const Genesis::Editor::EditorState& state,
                                                      const Genesis::Editor::EditorPreferences& preferences,
                                                      Genesis::ECS::Registry& registry,
                                                      const Genesis::Scene::Camera& camera,
                                                      const ImVec2& imageMin,
                                                      Genesis::f32 viewportWidth,
                                                      Genesis::f32 viewportHeight)
{
    if (!state.HasSelection() || !registry.IsAlive(state.selectedEntity))
    {
        return;
    }

    const auto* transform = registry.TryGetComponent<Genesis::Scene::TransformComponent>(state.selectedEntity);
    const auto* skeletalMesh = registry.TryGetComponent<Genesis::Scene::SkeletalMeshComponent>(state.selectedEntity);
    const auto* skeletalPose = registry.TryGetComponent<Genesis::Scene::SkeletalPoseComponent>(state.selectedEntity);
    const auto* animationPlayer = registry.TryGetComponent<Genesis::Scene::AnimationPlayerComponent>(state.selectedEntity);
    if (transform == nullptr
        || skeletalMesh == nullptr
        || skeletalPose == nullptr
        || animationPlayer == nullptr
        || !animationPlayer->debugDrawSkeleton
        || !skeletalMesh->IsValid()
        || !skeletalPose->poseValid)
    {
        return;
    }

    const auto lines = Genesis::Scene::BuildSkeletonDebugLines(
        *skeletalMesh->skeleton,
        skeletalPose->globalPose,
        &transform->worldMatrix);
    if (lines.empty())
    {
        return;
    }

    glm::mat4 viewMat = static_cast<glm::mat4>(camera.GetViewMatrix());
    glm::mat4 projMat = static_cast<glm::mat4>(camera.GetProjectionMatrix());
    projMat[1][1] *= -1.0f;
    const Genesis::Mat4x4 viewProj = Genesis::Mat4x4(projMat * viewMat);

    const ImU32 color = ImGui::ColorConvertFloat4ToU32(
        ImVec4(preferences.selectionColor.x, preferences.selectionColor.y, preferences.selectionColor.z, 1.0f));
    const float thickness = (preferences.selectionLineThickness < 1.0f)
        ? 1.0f
        : preferences.selectionLineThickness;
    ImDrawList* drawList = ImGui::GetWindowDrawList();

    for (const Genesis::Scene::SkeletonDebugLine& line : lines)
    {
        ImVec2 startPoint{};
        ImVec2 endPoint{};
        if (!ProjectWorldPoint(viewProj,
                               line.start,
                               imageMin,
                               viewportWidth,
                               viewportHeight,
                               state.viewportUvMinX,
                               state.viewportUvMinY,
                               state.viewportUvMaxX,
                               state.viewportUvMaxY,
                               startPoint)
            || !ProjectWorldPoint(viewProj,
                                  line.end,
                                  imageMin,
                                  viewportWidth,
                                  viewportHeight,
                                  state.viewportUvMinX,
                                  state.viewportUvMinY,
                                  state.viewportUvMaxX,
                                  state.viewportUvMaxY,
                                  endPoint))
        {
            continue;
        }

        drawList->AddLine(startPoint, endPoint, color, thickness);
    }
}

[[maybe_unused]] [[nodiscard]] static Genesis::ECS::Entity PickEntityAtMouse(const Genesis::Scene::Camera& camera,
                                                            Genesis::ECS::Registry& registry,
                                                            Genesis::Runtime::EngineContext& ctx,
                                                            const Genesis::Editor::SubMeshProxyStore* subMeshProxyStore,
                                                            Genesis::f32 localMouseX,
                                                            Genesis::f32 localMouseY,
                                                            Genesis::f32 viewportWidth,
                                                            Genesis::f32 viewportHeight,
                                                            Genesis::u32& outSubMeshIndex)
{
    using Genesis::Vec3;

    outSubMeshIndex = Genesis::Editor::EditorState::kInvalidSubMeshIndex;

    Vec3 rayOrigin;
    Vec3 rayDir;
    if (!BuildPickRay(camera, localMouseX, localMouseY, viewportWidth, viewportHeight, rayOrigin, rayDir))
    {
        return Genesis::ECS::Entity::Invalid();
    }

    const Genesis::f32 inf = Genesis::kF32Max;
    const Vec3 rayDirInv(
        Genesis::ApproxZero(rayDir.x) ? inf : (1.0f / rayDir.x),
        Genesis::ApproxZero(rayDir.y) ? inf : (1.0f / rayDir.y),
        Genesis::ApproxZero(rayDir.z) ? inf : (1.0f / rayDir.z));

    Genesis::ECS::Entity bestEntity = Genesis::ECS::Entity::Invalid();
    Genesis::u32 bestSubMeshIndex = Genesis::Editor::EditorState::kInvalidSubMeshIndex;
    Genesis::f32 bestT = Genesis::kF32Max;

    const auto& archetypes = registry.GetArchetypes();
    for (Genesis::usize ai = 0; ai < archetypes.Size(); ++ai)
    {
        Genesis::ECS::Archetype* archetype = archetypes[ai];
        const Genesis::u32 chunkCount = archetype->GetChunkCount();
        for (Genesis::u32 ci = 0; ci < chunkCount; ++ci)
        {
            const Genesis::ECS::Archetype::Chunk& chunk = archetype->GetChunk(ci);
            const Genesis::ECS::Entity* entities = archetype->GetEntityArray(ci);

            for (Genesis::u32 row = 0; row < chunk.count; ++row)
            {
                const Genesis::ECS::Entity entity = entities[row];
                const auto* mesh = registry.TryGetComponent<Genesis::Scene::MeshComponent>(entity);
                const auto* transform = registry.TryGetComponent<Genesis::Scene::TransformComponent>(entity);
                if (mesh == nullptr || transform == nullptr || !mesh->visible)
                {
                    continue;
                }

                bool testedSubMeshes = false;

                if (mesh->meshAssetId.IsValid() && ctx.assetDatabase != nullptr)
                {
                    const Genesis::Asset::AssetDescriptor* desc = ctx.assetDatabase->FindByID(mesh->meshAssetId);
                    if (desc != nullptr && desc->runtimePath[0] != '\0')
                    {
                        std::vector<Genesis::u8> meshBytes;
                        bool loaded = false;

                        if (ctx.assetRegistry != nullptr)
                        {
                            const Genesis::Asset::AssetHandleBase handle =
                                ctx.assetRegistry->FindHandleByPath(Genesis::StringView(desc->runtimePath, std::strlen(desc->runtimePath)));
                            if (handle.IsValid())
                            {
                                const auto state = ctx.assetRegistry->GetState(handle);
                                if (state.IsOk() && state.Value() == Genesis::Asset::AssetLoadState::Loaded)
                                {
                                    const auto dataResult = ctx.assetRegistry->GetBinaryData(handle);
                                    if (dataResult.IsOk())
                                    {
                                        const Genesis::Span<const Genesis::u8> data = dataResult.Value();
                                        if (data.Data() != nullptr && data.Size() > 0)
                                        {
                                            meshBytes.assign(data.Data(), data.Data() + data.Size());
                                            loaded = true;
                                        }
                                    }
                                }
                            }
                        }

                        if (loaded)
                        {
                            const auto doc = Genesis::Asset::ParseGenaDocument(Genesis::Span<const Genesis::u8>(meshBytes.data(), meshBytes.size()));
                            if (doc.IsOk())
                            {
                                const auto meshViewResult = Genesis::Asset::ParseGenaMesh(doc.Value());
                                if (meshViewResult.IsOk())
                                {
                                    const Genesis::Asset::GenaMeshView view = meshViewResult.Value();
                                    if (view.subMeshCount > 0 && view.HasSubMeshBounds())
                                    {
                                        testedSubMeshes = true;
                                        for (Genesis::u32 sm = 0; sm < view.subMeshCount; ++sm)
                                        {
                                            const Genesis::AABB localBounds = view.GetSubMeshBounds(sm);
                                            if (!localBounds.IsValid())
                                            {
                                                continue;
                                            }

                                            Genesis::Mat4x4 subMeshWorld = transform->worldMatrix;
                                            if (subMeshProxyStore != nullptr)
                                            {
                                                const Genesis::Vec3 localPivot = Genesis::Editor::GetSubMeshLocalPivot(localBounds);
                                                const Genesis::Editor::SubMeshProxyTransform proxy =
                                                    subMeshProxyStore->Get(entity, sm);
                                                subMeshWorld = Genesis::Editor::ComposeSubMeshProxyRenderMatrix(
                                                    transform->worldMatrix,
                                                    localPivot,
                                                    proxy);
                                            }

                                            const Genesis::AABB worldBounds = TransformBounds(localBounds, subMeshWorld);
                                            Genesis::f32 tMin = 0.0f;
                                            Genesis::f32 tMax = 0.0f;
                                            if (worldBounds.IntersectsRay(rayOrigin, rayDirInv, tMin, tMax))
                                            {
                                                const Genesis::f32 hitT = (tMin >= 0.0f) ? tMin : tMax;
                                                if (hitT >= 0.0f && hitT < bestT)
                                                {
                                                    bestT = hitT;
                                                    bestEntity = entity;
                                                    bestSubMeshIndex = sm;
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        if (!testedSubMeshes)
                        {
                            std::filesystem::path runtimePath = ResolveRuntimePath(desc->runtimePath);
                            if (std::filesystem::exists(runtimePath))
                            {
                                std::ifstream file(runtimePath, std::ios::binary | std::ios::ate);
                                if (file.is_open())
                                {
                                    const std::streamsize size = file.tellg();
                                    if (size > 0)
                                    {
                                        meshBytes.resize(static_cast<Genesis::usize>(size));
                                        file.seekg(0, std::ios::beg);
                                        if (file.read(reinterpret_cast<char*>(meshBytes.data()), size))
                                        {
                                            loaded = true;
                                        }
                                    }
                                }
                            }

                            if (loaded)
                            {
                                const auto doc = Genesis::Asset::ParseGenaDocument(Genesis::Span<const Genesis::u8>(meshBytes.data(), meshBytes.size()));
                                if (doc.IsOk())
                                {
                                    const auto meshViewResult = Genesis::Asset::ParseGenaMesh(doc.Value());
                                    if (meshViewResult.IsOk())
                                    {
                                        const Genesis::Asset::GenaMeshView view = meshViewResult.Value();
                                        if (view.subMeshCount > 0 && view.HasSubMeshBounds())
                                        {
                                            testedSubMeshes = true;
                                            for (Genesis::u32 sm = 0; sm < view.subMeshCount; ++sm)
                                            {
                                                const Genesis::AABB localBounds = view.GetSubMeshBounds(sm);
                                                if (!localBounds.IsValid())
                                                {
                                                    continue;
                                                }

                                                Genesis::Mat4x4 subMeshWorld = transform->worldMatrix;
                                                if (subMeshProxyStore != nullptr)
                                                {
                                                    const Genesis::Vec3 localPivot = Genesis::Editor::GetSubMeshLocalPivot(localBounds);
                                                    const Genesis::Editor::SubMeshProxyTransform proxy =
                                                        subMeshProxyStore->Get(entity, sm);
                                                    subMeshWorld = Genesis::Editor::ComposeSubMeshProxyRenderMatrix(
                                                        transform->worldMatrix,
                                                        localPivot,
                                                        proxy);
                                                }

                                                const Genesis::AABB worldBounds = TransformBounds(localBounds, subMeshWorld);
                                                Genesis::f32 tMin = 0.0f;
                                                Genesis::f32 tMax = 0.0f;
                                                if (worldBounds.IntersectsRay(rayOrigin, rayDirInv, tMin, tMax))
                                                {
                                                    const Genesis::f32 hitT = (tMin >= 0.0f) ? tMin : tMax;
                                                    if (hitT >= 0.0f && hitT < bestT)
                                                    {
                                                        bestT = hitT;
                                                        bestEntity = entity;
                                                        bestSubMeshIndex = sm;
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                if (testedSubMeshes)
                {
                    continue;
                }

                const Genesis::AABB localBounds = GetMeshLocalBounds(mesh->geometryType);
                const Genesis::AABB worldBounds = TransformBounds(localBounds, transform->worldMatrix);

                Genesis::f32 tMin = 0.0f;
                Genesis::f32 tMax = 0.0f;
                if (worldBounds.IntersectsRay(rayOrigin, rayDirInv, tMin, tMax))
                {
                    const Genesis::f32 hitT = (tMin >= 0.0f) ? tMin : tMax;
                    if (hitT >= 0.0f && hitT < bestT)
                    {
                        bestT = hitT;
                        bestEntity = entity;
                        bestSubMeshIndex = Genesis::Editor::EditorState::kInvalidSubMeshIndex;
                    }
                }
            }
        }
    }

    outSubMeshIndex = bestSubMeshIndex;
    return bestEntity;
}

[[nodiscard]] static bool RaycastSceneAtMouse(const Genesis::Scene::Camera& camera,
                                              Genesis::ECS::Registry& registry,
                                              Genesis::f32 localMouseX,
                                              Genesis::f32 localMouseY,
                                              Genesis::f32 viewportWidth,
                                              Genesis::f32 viewportHeight,
                                              Genesis::Vec3& outHitPoint)
{
    using Genesis::Vec3;

    Vec3 rayOrigin;
    Vec3 rayDir;
    if (!BuildPickRay(camera, localMouseX, localMouseY, viewportWidth, viewportHeight, rayOrigin, rayDir))
    {
        return false;
    }

    const Genesis::f32 inf = Genesis::kF32Max;
    const Vec3 rayDirInv(
        Genesis::ApproxZero(rayDir.x) ? inf : (1.0f / rayDir.x),
        Genesis::ApproxZero(rayDir.y) ? inf : (1.0f / rayDir.y),
        Genesis::ApproxZero(rayDir.z) ? inf : (1.0f / rayDir.z));

    Genesis::f32 bestT = Genesis::kF32Max;
    bool hit = false;

    const auto& archetypes = registry.GetArchetypes();
    for (Genesis::usize ai = 0; ai < archetypes.Size(); ++ai)
    {
        Genesis::ECS::Archetype* archetype = archetypes[ai];
        const Genesis::u32 chunkCount = archetype->GetChunkCount();
        for (Genesis::u32 ci = 0; ci < chunkCount; ++ci)
        {
            const Genesis::ECS::Archetype::Chunk& chunk = archetype->GetChunk(ci);
            const Genesis::ECS::Entity* entities = archetype->GetEntityArray(ci);

            for (Genesis::u32 row = 0; row < chunk.count; ++row)
            {
                const Genesis::ECS::Entity entity = entities[row];
                const auto* mesh = registry.TryGetComponent<Genesis::Scene::MeshComponent>(entity);
                const auto* transform = registry.TryGetComponent<Genesis::Scene::TransformComponent>(entity);
                if (mesh == nullptr || transform == nullptr || !mesh->visible)
                {
                    continue;
                }

                const Genesis::AABB localBounds = GetMeshLocalBounds(mesh->geometryType);
                const Genesis::AABB worldBounds = TransformBounds(localBounds, transform->worldMatrix);

                Genesis::f32 tMin = 0.0f;
                Genesis::f32 tMax = 0.0f;
                if (worldBounds.IntersectsRay(rayOrigin, rayDirInv, tMin, tMax))
                {
                    const Genesis::f32 hitT = (tMin >= 0.0f) ? tMin : tMax;
                    if (hitT >= 0.0f && hitT < bestT)
                    {
                        bestT = hitT;
                        hit = true;
                    }
                }
            }
        }
    }

    if (!hit)
    {
        return false;
    }

    outHitPoint = rayOrigin + rayDir * bestT;
    return true;
}

[[nodiscard]] static Genesis::Vec3 ComputeFallbackPlacement(const Genesis::Scene::Camera& camera)
{
    return camera.position + camera.Forward() * 5.0f;
}

[[nodiscard]] static Genesis::u64 BuildEntityKey(Genesis::ECS::Entity entity)
{
    return static_cast<Genesis::u64>(entity.index)
        | (static_cast<Genesis::u64>(entity.generation) << 32ull);
}

[[nodiscard]] static Genesis::ECS::Entity LookupMappedEntity(
    const std::unordered_map<Genesis::u64, Genesis::ECS::Entity>& map,
    Genesis::ECS::Entity sourceEntity)
{
    const auto it = map.find(BuildEntityKey(sourceEntity));
    return (it != map.end()) ? it->second : Genesis::ECS::Entity::Invalid();
}

[[nodiscard]] static bool InstantiatePrefabAtPosition(
    const std::filesystem::path& prefabPath,
    Genesis::Runtime::EngineContext& ctx,
    const Genesis::Vec3& worldPosition,
    Genesis::ECS::Entity& outPrimaryEntity)
{
    outPrimaryEntity = Genesis::ECS::Entity::Invalid();
    if (ctx.registry == nullptr || ctx.systemAllocator == nullptr)
    {
        return false;
    }

    Genesis::Scene::World prefabWorld(ctx.systemAllocator, "ViewportPrefabWorld");
    Genesis::Scene::SceneSerializer serializer(ctx.systemAllocator);
    const std::string prefabPathString = prefabPath.generic_string();
    auto loadResult = serializer.LoadWorld(prefabWorld, Genesis::StringView(prefabPathString.c_str()));
    if (loadResult.IsError())
    {
        return false;
    }

    Genesis::ECS::Registry& src = prefabWorld.GetRegistry();
    Genesis::ECS::Registry& dst = *ctx.registry;

    std::vector<Genesis::ECS::Entity> sourceEntities{};
    std::unordered_map<Genesis::u64, Genesis::ECS::Entity> entityMap{};
    sourceEntities.reserve(128);
    entityMap.reserve(128);

    const auto& archetypes = src.GetArchetypes();
    for (Genesis::usize ai = 0; ai < archetypes.Size(); ++ai)
    {
        Genesis::ECS::Archetype* archetype = archetypes[ai];
        const Genesis::u32 chunkCount = archetype->GetChunkCount();
        for (Genesis::u32 ci = 0; ci < chunkCount; ++ci)
        {
            const Genesis::ECS::Archetype::Chunk& chunk = archetype->GetChunk(ci);
            const Genesis::ECS::Entity* entities = archetype->GetEntityArray(ci);
            for (Genesis::u32 row = 0; row < chunk.count; ++row)
            {
                const Genesis::ECS::Entity srcEntity = entities[row];
                const Genesis::ECS::Entity dstEntity = dst.CreateEntity();
                entityMap.emplace(BuildEntityKey(srcEntity), dstEntity);
                sourceEntities.push_back(srcEntity);
            }
        }
    }

    if (sourceEntities.empty())
    {
        return false;
    }

    for (const Genesis::ECS::Entity srcEntity : sourceEntities)
    {
        const Genesis::ECS::Entity dstEntity = LookupMappedEntity(entityMap, srcEntity);
        if (!dstEntity.IsValid())
        {
            continue;
        }

        if (const auto* tx = src.TryGetComponent<Genesis::Scene::TransformComponent>(srcEntity))
        {
            Genesis::Scene::TransformComponent copy = *tx;
            copy.parent = Genesis::ECS::Entity::Invalid();
            copy.dirty = true;
            dst.AddComponent<Genesis::Scene::TransformComponent>(dstEntity, copy);
        }
        if (const auto* mesh = src.TryGetComponent<Genesis::Scene::MeshComponent>(srcEntity))
        {
            dst.AddComponent<Genesis::Scene::MeshComponent>(dstEntity, *mesh);
        }
        if (const auto* skelMesh = src.TryGetComponent<Genesis::Scene::SkeletalMeshComponent>(srcEntity))
        {
            dst.AddComponent<Genesis::Scene::SkeletalMeshComponent>(dstEntity, *skelMesh);
        }
        if (const auto* animPlayer = src.TryGetComponent<Genesis::Scene::AnimationPlayerComponent>(srcEntity))
        {
            dst.AddComponent<Genesis::Scene::AnimationPlayerComponent>(dstEntity, *animPlayer);
        }
        if (const auto* skelPose = src.TryGetComponent<Genesis::Scene::SkeletalPoseComponent>(srcEntity))
        {
            dst.AddComponent<Genesis::Scene::SkeletalPoseComponent>(dstEntity, *skelPose);
        }
        if (const auto* animator = src.TryGetComponent<Genesis::Scene::AnimatorComponent>(srcEntity))
        {
            Genesis::Scene::AnimatorComponent copy = *animator;
            copy.parameterLookup.clear();
            copy.parameterLookupLayoutHash = 0ull;
            copy.compiledStateMachine.states.clear();
            copy.compiledStateMachine.transitions.clear();
            copy.compiledStateMachine.defaultStateIndex = 0;
            copy.compiledStateMachineLayoutHash = 0ull;
            copy.compiledLayers.clear();
            copy.clipLibrary.clear();
            copy.currentStateIndex = -1;
            copy.sourceStateIndex = -1;
            copy.targetStateIndex = -1;
            copy.stateTime = 0.0f;
            copy.transitionTime = 0.0f;
            copy.transitionDuration = 0.0f;
            copy.transitioning = false;
            copy.initialized = false;
            static_cast<void>(Genesis::Scene::HydrateAnimatorFromControllerAsset(ctx.assetDatabase,
                                                                                 ctx.projectRootPath,
                                                                                 copy,
                                                                                 true));
            dst.AddComponent<Genesis::Scene::AnimatorComponent>(dstEntity, copy);
        }
        if (const auto* material = src.TryGetComponent<Genesis::Scene::MaterialComponent>(srcEntity))
        {
            dst.AddComponent<Genesis::Scene::MaterialComponent>(dstEntity, *material);
        }
        if (const auto* name = src.TryGetComponent<Genesis::Scene::NameComponent>(srcEntity))
        {
            dst.AddComponent<Genesis::Scene::NameComponent>(dstEntity, *name);
        }
        if (const auto* cam = src.TryGetComponent<Genesis::Scene::CameraComponent>(srcEntity))
        {
            dst.AddComponent<Genesis::Scene::CameraComponent>(dstEntity, *cam);
        }
        if (const auto* light = src.TryGetComponent<Genesis::Scene::DirectionalLightComponent>(srcEntity))
        {
            dst.AddComponent<Genesis::Scene::DirectionalLightComponent>(dstEntity, *light);
        }
        if (const auto* skylight = src.TryGetComponent<Genesis::Scene::SkylightComponent>(srcEntity))
        {
            dst.AddComponent<Genesis::Scene::SkylightComponent>(dstEntity, *skylight);
        }
        if (const auto* skybox = src.TryGetComponent<Genesis::Scene::SkyboxComponent>(srcEntity))
        {
            dst.AddComponent<Genesis::Scene::SkyboxComponent>(dstEntity, *skybox);
        }
        if (const auto* point = src.TryGetComponent<Genesis::Scene::PointLightComponent>(srcEntity))
        {
            dst.AddComponent<Genesis::Scene::PointLightComponent>(dstEntity, *point);
        }
        if (const auto* spot = src.TryGetComponent<Genesis::Scene::SpotLightComponent>(srcEntity))
        {
            dst.AddComponent<Genesis::Scene::SpotLightComponent>(dstEntity, *spot);
        }
        if (const auto* collider = src.TryGetComponent<Genesis::Physics::ColliderComponent>(srcEntity))
        {
            dst.AddComponent<Genesis::Physics::ColliderComponent>(dstEntity, *collider);
        }
        if (const auto* body = src.TryGetComponent<Genesis::Physics::PhysicsBodyComponent>(srcEntity))
        {
            dst.AddComponent<Genesis::Physics::PhysicsBodyComponent>(dstEntity, *body);
        }
        if (const auto* controller = src.TryGetComponent<Genesis::Gameplay::CharacterControllerComponent>(srcEntity))
        {
            dst.AddComponent<Genesis::Gameplay::CharacterControllerComponent>(dstEntity, *controller);
        }
        if (const auto* cameraFollow = src.TryGetComponent<Genesis::Gameplay::CameraFollowComponent>(srcEntity))
        {
            dst.AddComponent<Genesis::Gameplay::CameraFollowComponent>(dstEntity, *cameraFollow);
        }
        if (const auto* orbitCamera = src.TryGetComponent<Genesis::Gameplay::OrbitCameraComponent>(srcEntity))
        {
            dst.AddComponent<Genesis::Gameplay::OrbitCameraComponent>(dstEntity, *orbitCamera);
        }
        if (const auto* health = src.TryGetComponent<Genesis::Gameplay::HealthComponent>(srcEntity))
        {
            dst.AddComponent<Genesis::Gameplay::HealthComponent>(dstEntity, *health);
        }
        if (const auto* team = src.TryGetComponent<Genesis::Gameplay::TeamComponent>(srcEntity))
        {
            dst.AddComponent<Genesis::Gameplay::TeamComponent>(dstEntity, *team);
        }
        if (const auto* interactable = src.TryGetComponent<Genesis::Gameplay::InteractableComponent>(srcEntity))
        {
            dst.AddComponent<Genesis::Gameplay::InteractableComponent>(dstEntity, *interactable);
        }
        if (const auto* damageOnContact = src.TryGetComponent<Genesis::Gameplay::DamageOnContactComponent>(srcEntity))
        {
            dst.AddComponent<Genesis::Gameplay::DamageOnContactComponent>(dstEntity, *damageOnContact);
        }
        if (const auto* lifetime = src.TryGetComponent<Genesis::Gameplay::LifetimeComponent>(srcEntity))
        {
            dst.AddComponent<Genesis::Gameplay::LifetimeComponent>(dstEntity, *lifetime);
        }
        if (const auto* gameplayTags = src.TryGetComponent<Genesis::Gameplay::GameplayTagSetComponent>(srcEntity))
        {
            dst.AddComponent<Genesis::Gameplay::GameplayTagSetComponent>(dstEntity, *gameplayTags);
        }
        if (const auto* ability = src.TryGetComponent<Genesis::Gameplay::AbilityComponent>(srcEntity))
        {
            dst.AddComponent<Genesis::Gameplay::AbilityComponent>(dstEntity, *ability);
        }
        if (const auto* script = src.TryGetComponent<Genesis::Gameplay::ScriptComponent>(srcEntity))
        {
            Genesis::Gameplay::ScriptComponent copy = *script;
            for (auto& scriptSlot : copy.scripts)
            {
                scriptSlot.chunkRef = Genesis::Gameplay::ScriptComponent::kLuaNoRef;
                scriptSlot.onCreateRef = Genesis::Gameplay::ScriptComponent::kLuaNoRef;
                scriptSlot.onUpdateRef = Genesis::Gameplay::ScriptComponent::kLuaNoRef;
                scriptSlot.onEventRef = Genesis::Gameplay::ScriptComponent::kLuaNoRef;
                scriptSlot.stateRef = Genesis::Gameplay::ScriptComponent::kLuaNoRef;
                scriptSlot.loaded = false;
                scriptSlot.createdCalled = false;
                scriptSlot.lastWriteTimeToken = 0;
            }
            dst.AddComponent<Genesis::Gameplay::ScriptComponent>(dstEntity, copy);
        }
        if (const auto* visualScript = src.TryGetComponent<Genesis::Scene::VisualScriptComponent>(srcEntity))
        {
            Genesis::Scene::VisualScriptComponent copy = *visualScript;
            copy.graph = Genesis::Scene::FlowScriptGraph{};
            dst.AddComponent<Genesis::Scene::VisualScriptComponent>(dstEntity, copy);
        }
    }

    std::vector<Genesis::ECS::Entity> rootEntities{};
    rootEntities.reserve(sourceEntities.size());
    Genesis::Vec3 sourcePrimaryRootPos = Genesis::Vec3::Zero();
    bool havePrimaryRoot = false;

    for (const Genesis::ECS::Entity srcEntity : sourceEntities)
    {
        const Genesis::ECS::Entity dstEntity = LookupMappedEntity(entityMap, srcEntity);
        if (!dstEntity.IsValid())
        {
            continue;
        }

        auto* srcTx = src.TryGetComponent<Genesis::Scene::TransformComponent>(srcEntity);
        auto* dstTx = dst.TryGetComponent<Genesis::Scene::TransformComponent>(dstEntity);
        if (srcTx == nullptr || dstTx == nullptr)
        {
            continue;
        }

        const Genesis::ECS::Entity mappedParent = LookupMappedEntity(entityMap, srcTx->parent);
        if (mappedParent.IsValid())
        {
            dstTx->parent = mappedParent;
        }
        else
        {
            dstTx->parent = Genesis::ECS::Entity::Invalid();
            rootEntities.push_back(dstEntity);
            if (!havePrimaryRoot)
            {
                sourcePrimaryRootPos = srcTx->localPosition;
                havePrimaryRoot = true;
                outPrimaryEntity = dstEntity;
            }
        }
        dstTx->dirty = true;
    }

    if (!outPrimaryEntity.IsValid())
    {
        outPrimaryEntity = LookupMappedEntity(entityMap, sourceEntities.front());
    }

    const Genesis::Vec3 offset = worldPosition - sourcePrimaryRootPos;
    for (const Genesis::ECS::Entity root : rootEntities)
    {
        auto* rootTx = dst.TryGetComponent<Genesis::Scene::TransformComponent>(root);
        if (rootTx == nullptr)
        {
            continue;
        }
        rootTx->localPosition.x += offset.x;
        rootTx->localPosition.y += offset.y;
        rootTx->localPosition.z += offset.z;
        rootTx->dirty = true;
    }

    return outPrimaryEntity.IsValid();
}

} // anonymous namespace

namespace Genesis::Editor
{

bool ViewportPanel::Draw(PanelDrawContext& ctx,
                         bool* pOpen,
                         Render::Renderer& renderer,
                         [[maybe_unused]] Runtime::AssetManager* assetManager,
                         EditorCamera& camera,
                         Render::EditorViewportDebugView viewportDebugView,
                         bool allowEntitySelection,
                         EditorSelectionSystem& selectionSystem,
                         EditorPreferences& preferences,
                         GizmoRenderer& gizmoRenderer,
                         const Mat4x4& iconViewProjection,
                         Gizmos& gizmos,
                         SubMeshProxyStore& subMeshProxyStore)
{
    ECS::Registry* registry = ctx.registry;
    EditorState& state = ctx.editorState;
    UndoRedoSystem& undoRedo = ctx.undoRedo;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    if (!ImGui::Begin("Viewport", pOpen))
    {
        ImGui::End();
        ImGui::PopStyleVar();
        return false;
    }

    // Track focus here; mouse ownership is sourced from the rendered viewport image item below.
    state.viewportHovered = false;
    state.viewportMouseOwned = false;
    state.viewportFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);

    const ImVec4 toolbarBg(0.105f, 0.112f, 0.122f, 1.0f);
    const ImVec4 buttonBg(0.145f, 0.155f, 0.170f, 1.0f);
    const ImVec4 buttonHover(0.205f, 0.225f, 0.250f, 1.0f);
    const ImVec4 buttonActive(0.18f, 0.39f, 0.68f, 1.0f);
    const ImVec4 buttonActiveHover(0.22f, 0.47f, 0.78f, 1.0f);
    const ImVec4 toolbarBorder(0.20f, 0.22f, 0.25f, 1.0f);
    const f32 toolbarButtonHeight = 28.0f;

    const auto drawToolbarButton = [&](const char* label,
                                       bool active,
                                       ImVec2 size = ImVec2(0.0f, 0.0f)) -> bool
    {
        if (size.y <= 0.0f)
        {
            size.y = toolbarButtonHeight;
        }
        ImGui::PushStyleColor(ImGuiCol_Button, active ? buttonActive : buttonBg);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, active ? buttonActiveHover : buttonHover);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, buttonActive);
        const bool pressed = ImGui::Button(label, size);
        ImGui::PopStyleColor(3);
        return pressed;
    };

    const auto drawToolbarGroupGap = [&]()
    {
        ImGui::SameLine(0.0f, 10.0f);
        const ImVec2 cursor = ImGui::GetCursorScreenPos();
        ImGui::GetWindowDrawList()->AddLine(
            ImVec2(cursor.x, cursor.y + 4.0f),
            ImVec2(cursor.x, cursor.y + toolbarButtonHeight - 4.0f),
            ImGui::GetColorU32(ImVec4(0.30f, 0.32f, 0.35f, 0.55f)),
            1.0f);
        ImGui::Dummy(ImVec2(1.0f, toolbarButtonHeight));
        ImGui::SameLine(0.0f, 10.0f);
    };

    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 5.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(5.0f, 0.0f));
    ImGui::PushStyleColor(ImGuiCol_Border, toolbarBorder);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, toolbarBg);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 6.0f));
    const f32 toolbarHeight = toolbarButtonHeight + 12.0f;
    ImGui::BeginChild("##ViewportToolbar",
                      ImVec2(0.0f, toolbarHeight),
                      true,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();

    const char* pivotLabel = (state.gizmoPivotMode == GizmoPivotMode::Pivot)
        ? ICON_TEXT(ICON_FA_BULLSEYE, "Pivot") " " ICON_FA_CHEVRON_DOWN
        : ICON_TEXT(ICON_FA_CIRCLE, "Center") " " ICON_FA_CHEVRON_DOWN;
    if (drawToolbarButton(pivotLabel, false, ImVec2(85.0f, 0.0f)))
    {
        ImGui::OpenPopup("##ViewportPivotPopup");
    }
    if (ImGui::BeginPopup("##ViewportPivotPopup"))
    {
        if (ImGui::Selectable(ICON_TEXT(ICON_FA_BULLSEYE, "Pivot"), state.gizmoPivotMode == GizmoPivotMode::Pivot))
        {
            state.gizmoPivotMode = GizmoPivotMode::Pivot;
        }
        if (ImGui::Selectable(ICON_TEXT(ICON_FA_CIRCLE, "Center"), state.gizmoPivotMode == GizmoPivotMode::Center))
        {
            state.gizmoPivotMode = GizmoPivotMode::Center;
        }
        ImGui::EndPopup();
    }

    ImGui::SameLine(0.0f, 5.0f);

    const char* spaceLabel = (state.gizmoSpace == GizmoSpace::World)
        ? ICON_TEXT(ICON_FA_GLOBE, "Global") " " ICON_FA_CHEVRON_DOWN
        : ICON_TEXT(ICON_FA_CROSSHAIRS, "Local") " " ICON_FA_CHEVRON_DOWN;
    if (drawToolbarButton(spaceLabel, false, ImVec2(90.0f, 0.0f)))
    {
        ImGui::OpenPopup("##ViewportSpacePopup");
    }
    if (ImGui::BeginPopup("##ViewportSpacePopup"))
    {
        if (ImGui::Selectable(ICON_TEXT(ICON_FA_GLOBE, "Global"), state.gizmoSpace == GizmoSpace::World))
        {
            state.gizmoSpace = GizmoSpace::World;
        }
        if (ImGui::Selectable(ICON_TEXT(ICON_FA_CROSSHAIRS, "Local"), state.gizmoSpace == GizmoSpace::Local))
        {
            state.gizmoSpace = GizmoSpace::Local;
        }
        ImGui::EndPopup();
    }

    drawToolbarGroupGap();

    if (drawToolbarButton(ICON_TEXT(ICON_FA_ARROWS, "Move"), state.gizmoOp == GizmoOperation::Translate, ImVec2(62.0f, 0.0f)))
    {
        state.gizmoOp = GizmoOperation::Translate;
    }
    ImGui::SameLine(0.0f, 5.0f);
    if (drawToolbarButton(ICON_TEXT(ICON_FA_ROTATE_RIGHT, "Rotate"), state.gizmoOp == GizmoOperation::Rotate, ImVec2(70.0f, 0.0f)))
    {
        state.gizmoOp = GizmoOperation::Rotate;
    }
    ImGui::SameLine(0.0f, 5.0f);
    if (drawToolbarButton(ICON_TEXT(ICON_FA_EXPAND, "Scale"), state.gizmoOp == GizmoOperation::Scale, ImVec2(62.0f, 0.0f)))
    {
        state.gizmoOp = GizmoOperation::Scale;
    }

    drawToolbarGroupGap();

    if (drawToolbarButton(ICON_TEXT(ICON_FA_GRID, "Grid"), preferences.showGrid, ImVec2(55.0f, 0.0f)))
    {
        preferences.showGrid = !preferences.showGrid;
    }
    ImGui::SameLine(0.0f, 5.0f);
    if (drawToolbarButton(ICON_TEXT(ICON_FA_MAGNET, "Snap"), state.gizmoSnapEnabled, ImVec2(58.0f, 0.0f)))
    {
        state.gizmoSnapEnabled = !state.gizmoSnapEnabled;
    }
    ImGui::SameLine(0.0f, 5.0f);
    if (drawToolbarButton(ICON_TEXT(ICON_FA_FORWARD_STEP, "Step") " " ICON_FA_CHEVRON_DOWN, false, ImVec2(74.0f, 0.0f)))
    {
        ImGui::OpenPopup("##ViewportSnapPopup");
    }
    if (ImGui::BeginPopup("##ViewportSnapPopup"))
    {
        if (ImGui::DragFloat("Translate", &state.translateSnapIncrement, 0.05f, 0.001f, 1024.0f, "%.3f"))
        {
            if (state.translateSnapIncrement < 0.001f)
            {
                state.translateSnapIncrement = 0.001f;
            }
        }
        if (ImGui::DragFloat("Rotate (Deg)", &state.rotateSnapIncrementDegrees, 0.5f, 0.1f, 360.0f, "%.1f"))
        {
            if (state.rotateSnapIncrementDegrees < 0.1f)
            {
                state.rotateSnapIncrementDegrees = 0.1f;
            }
        }
        if (ImGui::DragFloat("Scale", &state.scaleSnapIncrement, 0.01f, 0.001f, 128.0f, "%.3f"))
        {
            if (state.scaleSnapIncrement < 0.001f)
            {
                state.scaleSnapIncrement = 0.001f;
            }
        }
        ImGui::EndPopup();
    }

    drawToolbarGroupGap();
    if (drawToolbarButton(ICON_TEXT(ICON_FA_GEAR, "Settings") " " ICON_FA_CHEVRON_DOWN, false, ImVec2(98.0f, 0.0f)))
    {
        ImGui::OpenPopup("##ViewportSettingsPopup");
    }
    if (ImGui::BeginPopup("##ViewportSettingsPopup"))
    {
        if (ImGui::CollapsingHeader(ICON_TEXT(ICON_FA_GEAR, "Viewport Scaling"), ImGuiTreeNodeFlags_DefaultOpen))
        {
            if (ImGui::Selectable("Stretch to Fit", m_scalingMode == ViewportScalingMode::StretchToFit))
            {
                m_scalingMode = ViewportScalingMode::StretchToFit;
            }
            if (ImGui::Selectable("Max Aspect Fit", m_scalingMode == ViewportScalingMode::MaxAspectFit))
            {
                m_scalingMode = ViewportScalingMode::MaxAspectFit;
            }
            if (ImGui::Selectable("Original Centered", m_scalingMode == ViewportScalingMode::OriginalCentered))
            {
                m_scalingMode = ViewportScalingMode::OriginalCentered;
            }
        }
        ImGui::EndPopup();
    }

    ImGui::EndChild();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);

    const ImVec2 viewportRegionMin = ImGui::GetCursorScreenPos();

    // Content region size determines available viewport panel area.
    ImVec2 regionAvail = ImGui::GetContentRegionAvail();
    f32 availableWidth = regionAvail.x;
    f32 availableHeight = regionAvail.y;

    if (availableWidth < 1.0f) { availableWidth = 1.0f; }
    if (availableHeight < 1.0f) { availableHeight = 1.0f; }

    const u32 rendererViewportWidth = renderer.GetViewportWidth();
    const u32 rendererViewportHeight = renderer.GetViewportHeight();
    if (m_nativeWidth == 0 || m_nativeHeight == 0)
    {
        if (rendererViewportWidth > 0 && rendererViewportHeight > 0)
        {
            m_nativeWidth = rendererViewportWidth;
            m_nativeHeight = rendererViewportHeight;
        }
        else
        {
            m_nativeWidth = static_cast<u32>(std::round(availableWidth));
            m_nativeHeight = static_cast<u32>(std::round(availableHeight));
            if (m_nativeWidth == 0)
            {
                m_nativeWidth = 1;
            }
            if (m_nativeHeight == 0)
            {
                m_nativeHeight = 1;
            }
        }
    }

    f32 sourceWidth = static_cast<f32>(m_nativeWidth);
    f32 sourceHeight = static_cast<f32>(m_nativeHeight);
    if (sourceWidth < 1.0f)
    {
        sourceWidth = 1.0f;
    }
    if (sourceHeight < 1.0f)
    {
        sourceHeight = 1.0f;
    }
    const f32 sourceAspect = sourceWidth / sourceHeight;

    f32 desiredRenderWidth = sourceWidth;
    f32 desiredRenderHeight = sourceHeight;
    f32 desiredViewportWidth = availableWidth;
    f32 desiredViewportHeight = availableHeight;
    f32 uvMinX = 0.0f;
    f32 uvMinY = 0.0f;
    f32 uvMaxX = 1.0f;
    f32 uvMaxY = 1.0f;

    switch (m_scalingMode)
    {
        case ViewportScalingMode::StretchToFit:
        {
            desiredRenderWidth = sourceWidth;
            desiredRenderHeight = sourceHeight;
            desiredViewportWidth = availableWidth;
            desiredViewportHeight = availableHeight;
            break;
        }

        case ViewportScalingMode::MaxAspectFit:
        {
            desiredViewportWidth = availableWidth;
            desiredViewportHeight = desiredViewportWidth / sourceAspect;
            if (desiredViewportHeight > availableHeight)
            {
                desiredViewportHeight = availableHeight;
                desiredViewportWidth = desiredViewportHeight * sourceAspect;
            }
            desiredRenderWidth = desiredViewportWidth;
            desiredRenderHeight = desiredViewportHeight;
            break;
        }

        case ViewportScalingMode::OriginalCentered:
        {
            desiredRenderWidth = sourceWidth;
            desiredRenderHeight = sourceHeight;
            desiredViewportWidth = (sourceWidth < availableWidth) ? sourceWidth : availableWidth;
            desiredViewportHeight = (sourceHeight < availableHeight) ? sourceHeight : availableHeight;

            const f32 cropPixelsX = (sourceWidth - desiredViewportWidth) * 0.5f;
            const f32 cropPixelsY = (sourceHeight - desiredViewportHeight) * 0.5f;
            uvMinX = cropPixelsX / sourceWidth;
            uvMinY = cropPixelsY / sourceHeight;
            uvMaxX = 1.0f - uvMinX;
            uvMaxY = 1.0f - uvMinY;
            break;
        }
    }

    u32 renderPixelWidth = static_cast<u32>(std::round(desiredRenderWidth));
    u32 renderPixelHeight = static_cast<u32>(std::round(desiredRenderHeight));
    if (renderPixelWidth == 0)
    {
        renderPixelWidth = 1;
    }
    if (renderPixelHeight == 0)
    {
        renderPixelHeight = 1;
    }

    u32 viewportPixelWidth = static_cast<u32>(std::round(desiredViewportWidth));
    u32 viewportPixelHeight = static_cast<u32>(std::round(desiredViewportHeight));
    if (viewportPixelWidth == 0)
    {
        viewportPixelWidth = 1;
    }
    if (viewportPixelHeight == 0)
    {
        viewportPixelHeight = 1;
    }

    const f32 viewportWidth = static_cast<f32>(viewportPixelWidth);
    const f32 viewportHeight = static_cast<f32>(viewportPixelHeight);

    state.viewportWidth = viewportWidth;
    state.viewportHeight = viewportHeight;
    state.viewportUvMinX = uvMinX;
    state.viewportUvMinY = uvMinY;
    state.viewportUvMaxX = uvMaxX;
    state.viewportUvMaxY = uvMaxY;

    if (renderPixelWidth > 0 && renderPixelHeight > 0)
    {
        camera.GetCamera().SetAspectRatio(renderPixelWidth, renderPixelHeight);
    }

    // Resize the offscreen render target when the chosen render size changes.
    if (renderPixelWidth != m_lastRenderWidth || renderPixelHeight != m_lastRenderHeight)
    {
        renderer.ResizeOffscreenViewport(renderPixelWidth, renderPixelHeight);
        m_lastRenderWidth = renderPixelWidth;
        m_lastRenderHeight = renderPixelHeight;
    }

    if (registry != nullptr)
    {
        selectionSystem.ConsumeRendererPick(renderer, *registry, state);
    }

    // Selection ID/mask debug views use dedicated selection-system routing.
    // Otherwise use the menu-selected viewport debug buffer.
    void* textureId = nullptr;
    const Render::EditorSelectionDebugView selectionDebugView = selectionSystem.DebugView();
    if (selectionDebugView != Render::EditorSelectionDebugView::None)
    {
        textureId = renderer.GetViewportTextureId(selectionDebugView);
    }
    else
    {
        textureId = renderer.GetViewportTextureId(viewportDebugView);
    }
    if (textureId == nullptr)
    {
        textureId = renderer.GetViewportTextureId();
    }

    ImVec2 imagePos = viewportRegionMin;
    const f32 horizontalPadding = (availableWidth - viewportWidth) * 0.5f;
    const f32 verticalPadding = (availableHeight - viewportHeight) * 0.5f;
    imagePos.x += horizontalPadding;
    imagePos.y += verticalPadding;
    ImGui::SetCursorScreenPos(imagePos);

    if (textureId != nullptr)
    {
        ImGui::Image(
            reinterpret_cast<ImTextureID>(textureId),
            ImVec2(viewportWidth, viewportHeight),
            ImVec2(uvMinX, uvMinY),
            ImVec2(uvMaxX, uvMaxY));
    }
    else
    {
        ImGui::Dummy(ImVec2(viewportWidth, viewportHeight));
    }

    const ImVec2 imageMin = ImGui::GetItemRectMin();
    const ImVec2 imageMax = ImGui::GetItemRectMax();

    ImGui::SetCursorScreenPos(imageMin);
    ImGui::InvisibleButton("##ViewportMouseOwner", ImVec2(viewportWidth, viewportHeight));
    const bool viewportItemHovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    state.viewportHovered = viewportItemHovered;
    state.viewportMouseOwned = viewportItemHovered;
    if (viewportItemHovered)
    {
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelX);
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
    }

    state.viewportScreenX = imageMin.x;
    state.viewportScreenY = imageMin.y;

    // Drag-drop target: accept mesh assets and prefab (.gfab) scene assets.
    bool drawDropHighlight = false;
    if (ImGui::BeginDragDropTarget())
    {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(
                kAssetDragDropPayloadType,
                ImGuiDragDropFlags_AcceptBeforeDelivery))
        {
            if (payload->DataSize == sizeof(AssetDragDropPayload))
            {
                const auto* dropped = static_cast<const AssetDragDropPayload*>(payload->Data);
                const bool isDroppedMesh = dropped->assetId.IsValid()
                    && dropped->assetType == Asset::GenaAssetType::Mesh;
                const bool isDroppedPrefab = dropped->assetType == Asset::GenaAssetType::Scene
                    && dropped->runtimePath[0] != '\0';

                if (isDroppedMesh || isDroppedPrefab)
                {
                    drawDropHighlight = true;

                    if (payload->IsDelivery())
                    {
                        if (registry == nullptr)
                        {
                            GEN_LOG_WARN(Genesis::Core::Log::Category::Editor,
                                         "[Viewport] Rejected dropped asset: registry unavailable");
                        }
                        else
                        {
                            const ImVec2 mousePos = ImGui::GetMousePos();
                            f32 localX = mousePos.x - imageMin.x;
                            f32 localY = mousePos.y - imageMin.y;
                            if (viewportWidth > 0.0f)
                            {
                                localX = (uvMinX + (localX / viewportWidth) * (uvMaxX - uvMinX)) * static_cast<f32>(renderPixelWidth);
                            }
                            if (viewportHeight > 0.0f)
                            {
                                localY = (uvMinY + (localY / viewportHeight) * (uvMaxY - uvMinY)) * static_cast<f32>(renderPixelHeight);
                            }

                            Vec3 spawnPosition = ComputeFallbackPlacement(camera.GetCamera());
                            if (!RaycastSceneAtMouse(
                                    camera.GetCamera(),
                                    *registry,
                                    localX,
                                    localY,
                                    static_cast<f32>(renderPixelWidth),
                                    static_cast<f32>(renderPixelHeight),
                                    spawnPosition))
                            {
                                spawnPosition = ComputeFallbackPlacement(camera.GetCamera());
                            }

                            if (isDroppedMesh)
                            {
                                const Asset::AssetDescriptor* descriptor = nullptr;
                                if (ctx.assetDatabase != nullptr)
                                {
                                    descriptor = ctx.assetDatabase->FindByID(dropped->assetId);
                                }
                                if (descriptor == nullptr ||
                                    descriptor->assetType != Asset::GenaAssetType::Mesh ||
                                    descriptor->runtimePath[0] == '\0')
                                {
                                    GEN_LOG_WARN(Genesis::Core::Log::Category::Editor,
                                                 "[Viewport] Rejected dropped mesh asset: unresolved AssetID");
                                }
                                else
                                {
                                    auto* cmd = new SpawnMeshEntityCommand();
                                    cmd->registry = registry;
                                    cmd->assetDatabase = ctx.assetDatabase;
                                    cmd->meshAssetId = dropped->assetId;
                                    cmd->worldPosition = spawnPosition;
                                    cmd->worldRotation = Quat::Identity();
                                    cmd->worldScale = Vec3::One();
                                    undoRedo.Execute(cmd);

                                    if (cmd->createdEntity.IsValid())
                                    {
                                        state.selectedEntity = cmd->createdEntity;
                                        state.selectedSubMeshIndex = EditorState::kInvalidSubMeshIndex;
                                        state.sceneDirty = true;

                                        GEN_LOG_INFO(Genesis::Core::Log::Category::Editor,
                                                     "[Viewport] Spawned mesh entity from AssetID");
                                    }
                                }
                            }
                            else if (isDroppedPrefab)
                            {
                                const std::filesystem::path prefabPath = ResolveRuntimePath(dropped->runtimePath);
                                ECS::Entity createdPrimary = ECS::Entity::Invalid();
                                if (!InstantiatePrefabAtPosition(prefabPath, ctx.engineContext, spawnPosition, createdPrimary))
                                {
                                    GEN_LOG_WARN(Genesis::Core::Log::Category::Editor,
                                                 "[Viewport] Failed to instantiate prefab from '%s'",
                                                 dropped->runtimePath);
                                }
                                else
                                {
                                    state.selectedEntity = createdPrimary;
                                    state.selectedSubMeshIndex = EditorState::kInvalidSubMeshIndex;
                                    state.sceneDirty = true;

                                    GEN_LOG_INFO(Genesis::Core::Log::Category::Editor,
                                                 "[Viewport] Instantiated prefab: %s",
                                                 prefabPath.generic_string().c_str());
                                }
                            }
                        }
                    }
                }
            }
        }
        ImGui::EndDragDropTarget();
    }

    if (drawDropHighlight)
    {
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        drawList->AddRect(imageMin, imageMax, IM_COL32(100, 180, 255, 220), 0.0f, 0, 2.0f);
        drawList->AddRectFilled(imageMin, imageMax, IM_COL32(100, 180, 255, 30));
    }

    const bool iconSelectionAllowed = allowEntitySelection && !ImGuizmo::IsOver() && !ImGuizmo::IsUsing();
    bool iconClickConsumed = false;
    if (registry != nullptr && allowEntitySelection)
    {
        iconClickConsumed = gizmoRenderer.HandleViewportInput(
            *registry,
            iconViewProjection,
            state,
            iconSelectionAllowed);
    }

    if (!allowEntitySelection && selectionSystem.IsPointerDragActive())
    {
        selectionSystem.CancelPointerDrag();
    }

    if (viewportItemHovered && (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right)))
    {
        ImGui::SetWindowFocus();
        state.viewportFocused = true;

        if (allowEntitySelection && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !iconClickConsumed && iconSelectionAllowed)
        {
            const ImVec2 mousePos = ImGui::GetMousePos();
            const f32 localX = mousePos.x - imageMin.x;
            const f32 localY = mousePos.y - imageMin.y;

            const bool insideImage = mousePos.x >= imageMin.x && mousePos.x <= imageMax.x
                                  && mousePos.y >= imageMin.y && mousePos.y <= imageMax.y;

            if (insideImage)
            {
                selectionSystem.BeginPointerDrag(localX, localY);
            }
        }
    }

    if (allowEntitySelection && selectionSystem.IsPointerDragActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left))
    {
        const ImVec2 mousePos = ImGui::GetMousePos();
        selectionSystem.UpdatePointerDrag(mousePos.x - imageMin.x, mousePos.y - imageMin.y);
    }

    if (allowEntitySelection && selectionSystem.IsPointerDragActive() && ImGui::IsMouseReleased(ImGuiMouseButton_Left))
    {
        if (!selectionSystem.FinishPointerDrag(camera.GetCamera(), state))
        {
            const ImVec2 mousePos = ImGui::GetMousePos();
            const bool insideImage = mousePos.x >= imageMin.x && mousePos.x <= imageMax.x
                                  && mousePos.y >= imageMin.y && mousePos.y <= imageMax.y;
            if (insideImage)
            {
                u32 pickX = static_cast<u32>(mousePos.x - imageMin.x);
                u32 pickY = static_cast<u32>(mousePos.y - imageMin.y);
                if (viewportWidth > 0.0f)
                {
                    pickX = static_cast<u32>(std::floor((uvMinX + ((mousePos.x - imageMin.x) / viewportWidth) * (uvMaxX - uvMinX)) * static_cast<f32>(renderPixelWidth)));
                }
                if (viewportHeight > 0.0f)
                {
                    pickY = static_cast<u32>(std::floor((uvMinY + ((mousePos.y - imageMin.y) / viewportHeight) * (uvMaxY - uvMinY)) * static_cast<f32>(renderPixelHeight)));
                }
                if (pickX >= renderPixelWidth)
                {
                    pickX = renderPixelWidth - 1;
                }
                if (pickY >= renderPixelHeight)
                {
                    pickY = renderPixelHeight - 1;
                }

                selectionSystem.RequestPick(
                    pickX,
                    pickY);
            }
            else
            {
                state.ClearSelection();
            }
        }
    }

    // ImGuizmo must project against the camera's full render rectangle, not just
    // the visible cropped UV window used by Original Centered viewport scaling.
    const f32 uvSpanX = uvMaxX - uvMinX;
    const f32 uvSpanY = uvMaxY - uvMinY;
    f32 gizmoRectWidth = viewportWidth;
    f32 gizmoRectHeight = viewportHeight;
    if (uvSpanX > kEpsilon)
    {
        gizmoRectWidth = viewportWidth / uvSpanX;
    }
    if (uvSpanY > kEpsilon)
    {
        gizmoRectHeight = viewportHeight / uvSpanY;
    }

    const f32 vpX = imageMin.x - (uvMinX * gizmoRectWidth);
    const f32 vpY = imageMin.y - (uvMinY * gizmoRectHeight);

    const Scene::Camera& cam = camera.GetCamera();
    Mat4x4 view = cam.GetViewMatrix();
    Mat4x4 proj = cam.GetProjectionMatrix();

    ImDrawList* overlayDrawList = ImGui::GetWindowDrawList();
    overlayDrawList->PushClipRect(imageMin, imageMax, true);

    selectionSystem.DrawViewportOverlay(
        cam,
        preferences,
        state);

    if (registry != nullptr)
    {
        DrawSkeletalDebugOverlay(
            state,
            preferences,
            *registry,
            cam,
            imageMin,
            viewportWidth,
            viewportHeight);
    }

    if (registry != nullptr)
    {
        gizmos.Draw(state,
                    *registry,
                    ctx.engineContext,
                    preferences,
                    subMeshProxyStore,
                    undoRedo,
                    view,
                    proj,
                    vpX,
                    vpY,
                    gizmoRectWidth,
                    gizmoRectHeight);
    }

    overlayDrawList->PopClipRect();

    ImGui::End();
    ImGui::PopStyleVar();
    return false;
}

void ViewportPanel::ClearMeshViewCache()
{
    ClearViewportMeshViewCache();
}

} // namespace Genesis::Editor
