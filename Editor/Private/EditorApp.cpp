/// @file EditorApp.cpp
/// @brief Main editor application implementation.
/// @details Owns ModuleManager, runs the editor loop with ImGui docking layout,
///          handles play/stop mode via scene snapshot/restore, and draws all
///          editor panels (hierarchy, inspector, viewport, console).

#include <Genesis/Editor/EditorApp.h>
#include <Genesis/Editor/EntityNaming.h>
#include <Genesis/Editor/EditorAssets.h>
#include <Genesis/Editor/EditorSelectionSystem.h>
#include <Genesis/Editor/MaterialFile.h>
#include <Genesis/Runtime/ModuleManager.h>
#include <Genesis/Runtime/EngineContext.h>
#include <Genesis/Runtime/EngineConfig.h>
#include <Genesis/Runtime/AssetManager.h>
#include <Genesis/Runtime/RenderPrepSystem.h>
#include <Genesis/Runtime/LuaScriptSystem.h>
#include <Genesis/Runtime/Profiling/CPUTimer.h>
#include <Genesis/Runtime/Profiling/ProfilerManager.h>
#include <Genesis/Gameplay/GameplayWorld.h>
#include <Genesis/Gameplay/InputActionMap.h>
#include <Genesis/Gameplay/GameplayComponents.h>
#include <Genesis/Gameplay/AbilitySystem.h>
#include <Genesis/Physics/PhysicsComponents.h>
#include <Genesis/Physics/PhysicsSystem.h>
#include <Genesis/Physics/CharacterControllerSystem.h>
#include <Genesis/Physics/PhysicsNarrowphase.h>
#include <Genesis/Core/Types.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Math/Frustum.h>
#include <Genesis/Core/Log/Log.h>
#include <Genesis/Core/Memory/FrameAllocator.h>
#include <Genesis/Platform/Platform.h>
#include <Genesis/Platform/Window.h>
#include <Genesis/Platform/Input.h>
#include <Genesis/Platform/Timer.h>
#include <Genesis/Renderer/Renderer.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/ECS/CommandBuffer.h>
#include <Genesis/ECS/SystemScheduler.h>
#include <Genesis/JobSystem/JobSystem.h>
#include <Genesis/Asset/AssetDatabase.h>
#include <Genesis/Asset/AssetRegistry.h>
#include <Genesis/Asset/AssetLoader.h>
#include <Genesis/Asset/AssetImporter.h>
#include <Genesis/Asset/GenaReader.h>
#include <Genesis/Platform/FileWatcher.h>
#include <Genesis/Platform/FileSystem.h>
#include <Genesis/Scene/TransformSystem.h>
#include <Genesis/Scene/AnimationSystem.h>
#include <Genesis/Scene/MeshComponent.h>
#include <Genesis/Scene/SkeletalAnimationComponent.h>
#include <Genesis/Scene/MaterialComponent.h>
#include <Genesis/Scene/RenderSettingsComponent.h>
#include <Genesis/Scene/PostProcessSettingsComponent.h>
#include <Genesis/Scene/LightComponent.h>
#include <Genesis/Scene/CameraComponent.h>
#include <Genesis/Scene/NameComponent.h>
#include <Genesis/Scene/SceneSerializer.h>
#include <Genesis/Scene/World.h>

#include <imgui.h>
#include <imgui_internal.h>
#include <ImGuizmo.h>

#include <filesystem>
#include <optional>
#include <string>
#include <array>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <commdlg.h>
#endif

namespace Genesis::Editor
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Editor;
static constexpr const char* kSnapshotPath = ".editor_snapshot.gscene";
static constexpr const char* kProjectAssetsFolderName = "ProjectAssets";
static constexpr const char* kImporterRelativePath = "build/bin/Debug/GenesisImporter.exe";
static constexpr const char* kPanelLayoutFileName = ".editor_panels.cfg";
static constexpr const char* kRecentScenesFileName = ".editor_recent_scenes.cfg";
static constexpr const char* kEditorSettingsFileName = ".editor_settings.cfg";
static constexpr const char* kSceneCameraStateFileSuffix = ".editorcam.cfg";
static constexpr usize kMaxRecentScenes = 10;

static constexpr const char* kHierarchyWindowName    = "Hierarchy";
static constexpr const char* kInspectorWindowName    = "Inspector";
static constexpr const char* kViewportWindowName     = "Viewport";
static constexpr const char* kConsoleWindowName      = "Console";
static constexpr const char* kAssetBrowserWindowName = "Asset Browser";
static constexpr const char* kMaterialEditorWindowName = "Material Editor";
static constexpr const char* kRenderSettingsWindowName = "Render Settings";
static constexpr const char* kPostProcessSettingsWindowName = "Post Process Settings";
static constexpr const char* kImportSettingsWindowName = "Import Settings";
static constexpr const char* kProfilerWindowName = "Profiler";

static bool s_showPreferences = false;

// Runtime cache: parsed mesh views keyed by runtime mesh handle key.
// Invalidated on completed reimports and editor shutdown.
struct CachedMeshView
{
    std::vector<u8>    ownedBytes{};
    Asset::GenaMeshView mesh{};
    Scene::Skeleton    skeleton{};
    std::vector<Scene::AnimationClip> clips{};
    bool               hasSkeletalData = false;
    bool               valid = false;
};

static std::unordered_map<u64, CachedMeshView> s_meshViewCache;

[[nodiscard]] ECS::Entity FindFirstRenderSettingsEntity(ECS::Registry& registry)
{
    ECS::Entity entity = ECS::Entity::Invalid();
    ECS::Query<ECS::Read<Scene::RenderSettingsComponent>> query(registry);
    query.ForEachWithEntity([&](ECS::Entity e, const Scene::RenderSettingsComponent&)
    {
        if (!entity.IsValid())
        {
            entity = e;
        }
    });
    return entity;
}

[[nodiscard]] ECS::Entity FindFirstPostProcessSettingsEntity(ECS::Registry& registry)
{
    ECS::Entity entity = ECS::Entity::Invalid();
    ECS::Query<ECS::Read<Scene::PostProcessSettingsComponent>> query(registry);
    query.ForEachWithEntity([&](ECS::Entity e, const Scene::PostProcessSettingsComponent&)
    {
        if (!entity.IsValid())
        {
            entity = e;
        }
    });
    return entity;
}

[[nodiscard]] static Physics::ColliderComponent BuildDefaultPrimitiveCollider(Scene::MeshGeometryType type)
{
    Physics::ColliderComponent collider{};
    switch (type)
    {
        case Scene::MeshGeometryType::Cube:
            collider.type = Physics::ColliderType::Box;
            collider.halfExtents = Vec3(0.5f);
            break;
        case Scene::MeshGeometryType::Sphere:
            collider.type = Physics::ColliderType::Sphere;
            collider.radius = 0.5f;
            break;
        case Scene::MeshGeometryType::Capsule:
            collider.type = Physics::ColliderType::Capsule;
            collider.radius = 0.5f;
            collider.height = 2.0f;
            break;
        case Scene::MeshGeometryType::Plane:
            collider.type = Physics::ColliderType::Plane;
            collider.planeExtents = Vec3(0.5f, 0.05f, 0.5f);
            break;
        default:
            collider.type = Physics::ColliderType::Box;
            collider.halfExtents = Vec3(0.5f);
            break;
    }

    return collider;
}

[[nodiscard]] bool TryParseMeshViewFromOwnedBytes(std::vector<u8>& ownedBytes,
                                                  Asset::GenaMeshView& outMesh,
                                                  bool& outValid)
{
    outMesh = Asset::GenaMeshView{};
    outValid = false;

    if (ownedBytes.empty())
    {
        return false;
    }

    const auto docResult = Asset::ParseGenaDocument(
        Span<const u8>(ownedBytes.data(), ownedBytes.size()));
    if (docResult.IsError())
    {
        return false;
    }

    const auto meshResult = Asset::ParseGenaMesh(docResult.Value());
    if (meshResult.IsError())
    {
        return false;
    }

    outMesh = meshResult.Value();
    outValid = true;
    return true;
}

[[nodiscard]] Mat4x4 BuildMat4FromArray(const float* values)
{
    if (values == nullptr)
    {
        return Mat4x4::Identity();
    }

    return Mat4x4(
        values[0], values[1], values[2], values[3],
        values[4], values[5], values[6], values[7],
        values[8], values[9], values[10], values[11],
        values[12], values[13], values[14], values[15]);
}

[[nodiscard]] bool ReadCStringAtOffset(
    Span<const u8> table,
    u32 offset,
    std::string& outText)
{
    outText.clear();
    if (table.Data() == nullptr || offset >= table.Size())
    {
        return false;
    }

    const char* start = reinterpret_cast<const char*>(table.Data() + offset);
    const usize maxLen = table.Size() - static_cast<usize>(offset);
    usize len = 0;
    while (len < maxLen && start[len] != '\0')
    {
        ++len;
    }

    if (len == maxLen)
    {
        return false;
    }

    outText.assign(start, len);
    return true;
}

[[nodiscard]] bool TryParseSkeletalDataFromMeshView(
    const Asset::GenaMeshView& mesh,
    Scene::Skeleton& outSkeleton,
    std::vector<Scene::AnimationClip>& outClips)
{
    outSkeleton = Scene::Skeleton{};
    outClips.clear();

    if (!mesh.HasSkeleton())
    {
        return false;
    }

    const usize boneTableBytes = static_cast<usize>(mesh.skeletonBoneCount) * sizeof(Asset::GenaSkeletonBone);
    if (mesh.skeletonData.Size() < boneTableBytes)
    {
        return false;
    }

    const Span<const u8> skeletonStrings(
        mesh.skeletonData.Data() + boneTableBytes,
        mesh.skeletonData.Size() - boneTableBytes);

    outSkeleton.bones.resize(mesh.skeletonBoneCount);
    for (u32 i = 0; i < mesh.skeletonBoneCount; ++i)
    {
        Asset::GenaSkeletonBone packed{};
        std::memcpy(
            &packed,
            mesh.skeletonData.Data() + (static_cast<usize>(i) * sizeof(Asset::GenaSkeletonBone)),
            sizeof(Asset::GenaSkeletonBone));

        std::string boneName;
        if (!ReadCStringAtOffset(skeletonStrings, packed.nameOffset, boneName))
        {
            boneName = std::string("Bone_") + std::to_string(i);
        }

        Scene::SkeletonBone bone{};
        bone.name = boneName;
        bone.parentIndex = packed.parentIndex;
        bone.inverseBindPose = BuildMat4FromArray(packed.inverseBindPose);
        outSkeleton.bones[i] = std::move(bone);
    }

    if (!mesh.HasAnimations())
    {
        return true;
    }

    const usize clipTableBytes = static_cast<usize>(mesh.animationClipCount) * sizeof(Asset::GenaAnimationClip);
    if (mesh.animationData.Size() < clipTableBytes)
    {
        return true;
    }

    std::vector<Asset::GenaAnimationClip> clipMetas(mesh.animationClipCount);
    std::memcpy(clipMetas.data(), mesh.animationData.Data(), clipTableBytes);

    u32 maxChannelByte = 0;
    for (const Asset::GenaAnimationClip& clipMeta : clipMetas)
    {
        const u64 clipEnd = static_cast<u64>(clipMeta.channelOffset)
            + static_cast<u64>(clipMeta.channelCount) * sizeof(Asset::GenaAnimationChannel);
        if (clipEnd > maxChannelByte)
        {
            maxChannelByte = static_cast<u32>(clipEnd);
        }
    }

    if (maxChannelByte > mesh.animationData.Size())
    {
        return true;
    }

    const Span<const u8> animationStrings(
        mesh.animationData.Data() + maxChannelByte,
        mesh.animationData.Size() - maxChannelByte);

    outClips.reserve(mesh.animationClipCount);
    for (const Asset::GenaAnimationClip& clipMeta : clipMetas)
    {
        if (clipMeta.channelOffset > mesh.animationData.Size())
        {
            continue;
        }

        const usize channelTableSize = static_cast<usize>(clipMeta.channelCount) * sizeof(Asset::GenaAnimationChannel);
        if ((mesh.animationData.Size() - clipMeta.channelOffset) < channelTableSize)
        {
            continue;
        }

        std::vector<Asset::GenaAnimationChannel> channels(clipMeta.channelCount);
        if (!channels.empty())
        {
            std::memcpy(
                channels.data(),
                mesh.animationData.Data() + clipMeta.channelOffset,
                channelTableSize);
        }

        std::string clipName;
        if (!ReadCStringAtOffset(animationStrings, clipMeta.nameOffset, clipName))
        {
            clipName = "Clip";
        }

        Scene::AnimationClip clip{};
        clip.name = clipName;
        clip.duration = clipMeta.durationSeconds;
        clip.loop = true;
        clip.perBone.resize(outSkeleton.BoneCount());

        for (const Asset::GenaAnimationChannel& channel : channels)
        {
            if (channel.boneIndex >= clip.perBone.size())
            {
                continue;
            }

            Scene::BoneAnimation& dstBone = clip.perBone[channel.boneIndex];

            if (channel.translationOffset <= mesh.animationData.Size())
            {
                const usize bytes = static_cast<usize>(channel.translationCount) * sizeof(Asset::GenaVec3Keyframe);
                if ((mesh.animationData.Size() - channel.translationOffset) >= bytes)
                {
                    dstBone.translations.reserve(channel.translationCount);
                    for (u32 i = 0; i < channel.translationCount; ++i)
                    {
                        Asset::GenaVec3Keyframe packed{};
                        std::memcpy(
                            &packed,
                            mesh.animationData.Data() + channel.translationOffset
                                + (static_cast<usize>(i) * sizeof(Asset::GenaVec3Keyframe)),
                            sizeof(Asset::GenaVec3Keyframe));

                        Scene::Vec3Keyframe key{};
                        key.time = packed.timeSeconds;
                        key.value = Vec3(packed.x, packed.y, packed.z);
                        dstBone.translations.push_back(key);
                    }
                }
            }

            if (channel.rotationOffset <= mesh.animationData.Size())
            {
                const usize bytes = static_cast<usize>(channel.rotationCount) * sizeof(Asset::GenaQuatKeyframe);
                if ((mesh.animationData.Size() - channel.rotationOffset) >= bytes)
                {
                    dstBone.rotations.reserve(channel.rotationCount);
                    for (u32 i = 0; i < channel.rotationCount; ++i)
                    {
                        Asset::GenaQuatKeyframe packed{};
                        std::memcpy(
                            &packed,
                            mesh.animationData.Data() + channel.rotationOffset
                                + (static_cast<usize>(i) * sizeof(Asset::GenaQuatKeyframe)),
                            sizeof(Asset::GenaQuatKeyframe));

                        Scene::QuatKeyframe key{};
                        key.time = packed.timeSeconds;
                        key.value = Quat(packed.x, packed.y, packed.z, packed.w).Normalized();
                        dstBone.rotations.push_back(key);
                    }
                }
            }

            if (channel.scaleOffset <= mesh.animationData.Size())
            {
                const usize bytes = static_cast<usize>(channel.scaleCount) * sizeof(Asset::GenaVec3Keyframe);
                if ((mesh.animationData.Size() - channel.scaleOffset) >= bytes)
                {
                    dstBone.scales.reserve(channel.scaleCount);
                    for (u32 i = 0; i < channel.scaleCount; ++i)
                    {
                        Asset::GenaVec3Keyframe packed{};
                        std::memcpy(
                            &packed,
                            mesh.animationData.Data() + channel.scaleOffset
                                + (static_cast<usize>(i) * sizeof(Asset::GenaVec3Keyframe)),
                            sizeof(Asset::GenaVec3Keyframe));

                        Scene::Vec3Keyframe key{};
                        key.time = packed.timeSeconds;
                        key.value = Vec3(packed.x, packed.y, packed.z);
                        dstBone.scales.push_back(key);
                    }
                }
            }
        }

        outClips.push_back(std::move(clip));
    }

    return true;
}

struct EditorRuntimeMeshAssetTag {};
struct EditorRuntimeTextureAssetTag {};

[[nodiscard]] bool IsGenesisSourceRoot(const std::filesystem::path& candidate)
{
    std::error_code ec;
    const bool hasCMake = std::filesystem::exists(candidate / "CMakeLists.txt", ec);
    if (!hasCMake)
    {
        return false;
    }

    const bool hasEngine = std::filesystem::is_directory(candidate / "Engine", ec);
    const bool hasEditor = std::filesystem::is_directory(candidate / "Editor", ec);
    return hasEngine && hasEditor;
}

[[nodiscard]] std::optional<std::filesystem::path> FindSourceRootFrom(const std::filesystem::path& start)
{
    if (start.empty())
    {
        return std::nullopt;
    }

    std::filesystem::path current = start;
    while (!current.empty())
    {
        if (IsGenesisSourceRoot(current))
        {
            return current;
        }

        const std::filesystem::path parent = current.parent_path();
        if (parent == current)
        {
            break;
        }
        current = parent;
    }

    return std::nullopt;
}

[[nodiscard]] std::optional<std::filesystem::path> GetExecutableDirectory()
{
#if defined(_WIN32)
    char pathBuffer[MAX_PATH]{};
    const DWORD length = ::GetModuleFileNameA(nullptr, pathBuffer, MAX_PATH);
    if (length == 0 || length == MAX_PATH)
    {
        return std::nullopt;
    }
    return std::filesystem::path(pathBuffer).parent_path();
#else
    return std::nullopt;
#endif
}

[[nodiscard]] std::filesystem::path ResolveProjectRoot()
{
#if defined(GENESIS_SOURCE_DIR)
    const std::filesystem::path configuredRoot(GENESIS_SOURCE_DIR);
    if (IsGenesisSourceRoot(configuredRoot))
    {
        return configuredRoot;
    }
#endif

    std::error_code ec;
    const std::filesystem::path cwd = std::filesystem::current_path(ec);
    if (!ec)
    {
        if (const auto fromCwd = FindSourceRootFrom(cwd); fromCwd.has_value())
        {
            return *fromCwd;
        }
    }

    if (const auto exeDir = GetExecutableDirectory(); exeDir.has_value())
    {
        if (const auto fromExe = FindSourceRootFrom(*exeDir); fromExe.has_value())
        {
            return *fromExe;
        }
    }

    // Compile-time source file location fallback (robust for build/bin launches).
    if (const auto fromSourceFile =
            FindSourceRootFrom(std::filesystem::path(__FILE__).parent_path());
        fromSourceFile.has_value())
    {
        return *fromSourceFile;
    }

    if (!cwd.empty())
    {
        return cwd;
    }
    return std::filesystem::path(".");
}

[[nodiscard]] std::filesystem::path BuildSceneCameraStatePath(const char* scenePath)
{
    if (scenePath == nullptr)
    {
        return std::filesystem::path();
    }

    std::filesystem::path path(scenePath);
    path += kSceneCameraStateFileSuffix;
    return path;
}

[[nodiscard]] static Asset::AssetHandleBase GetPrimitiveMeshHandle(
    const Runtime::EngineContext& ctx,
    Scene::MeshGeometryType primitiveType)
{
    switch (primitiveType)
    {
        case Scene::MeshGeometryType::Cube:     return ctx.cubeMeshHandle;
        case Scene::MeshGeometryType::Plane:    return ctx.planeMeshHandle;
        case Scene::MeshGeometryType::Sphere:   return ctx.sphereMeshHandle;
        case Scene::MeshGeometryType::Cylinder: return ctx.cylinderMeshHandle;
        case Scene::MeshGeometryType::Cone:     return ctx.coneMeshHandle;
        case Scene::MeshGeometryType::Capsule:  return ctx.capsuleMeshHandle;
        case Scene::MeshGeometryType::Grid:     return ctx.gridMeshHandle;
        default:                             return Asset::AssetHandleBase::Invalid();
    }
}

[[nodiscard]] static u64 BuildMeshKey(Asset::AssetHandleBase handle)
{
    return (static_cast<u64>(handle.generation + 1) << 32ull) | static_cast<u64>(handle.index + 1);
}
[[nodiscard]] static u64 BuildAssetKey(Asset::AssetID assetId)
{
    return assetId.high ^ (assetId.low + 0x9e3779b97f4a7c15ull + (assetId.high << 6ull) + (assetId.high >> 2ull));
}

[[nodiscard]] static AABB GetMeshLocalBounds(Scene::MeshGeometryType type)
{
    switch (type)
    {
        case Scene::MeshGeometryType::Plane:
            return AABB(Vec3(-0.5f, -0.02f, -0.5f), Vec3(0.5f, 0.02f, 0.5f));
        case Scene::MeshGeometryType::Sphere:
        case Scene::MeshGeometryType::Cylinder:
        case Scene::MeshGeometryType::Cone:
        case Scene::MeshGeometryType::Capsule:
        case Scene::MeshGeometryType::Cube:
            return AABB(Vec3(-0.5f, -0.5f, -0.5f), Vec3(0.5f, 0.5f, 0.5f));
        case Scene::MeshGeometryType::Grid:
            return AABB(Vec3(-0.5f, -0.02f, -0.5f), Vec3(0.5f, 0.02f, 0.5f));
        default:
            return AABB(Vec3(-0.5f, -0.5f, -0.5f), Vec3(0.5f, 0.5f, 0.5f));
    }
}

[[nodiscard]] static AABB TransformBounds(const AABB& local, const Mat4x4& world)
{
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

    AABB worldBounds{};
    for (u32 i = 0; i < 8; ++i)
    {
        worldBounds.Expand(world.TransformPoint(corners[i]));
    }
    return worldBounds;
}

[[nodiscard]] static bool TryReadMeshIndex(const Asset::GenaMeshView& view,
                                           u32 indexOffset,
                                           u32& outVertexIndex)
{
    outVertexIndex = 0;

    if (view.indexElementSize == sizeof(u16))
    {
        const usize byteOffset = static_cast<usize>(indexOffset) * sizeof(u16);
        if (byteOffset > view.indexData.Size() || (view.indexData.Size() - byteOffset) < sizeof(u16))
        {
            return false;
        }

        u16 value = 0;
        std::memcpy(&value, view.indexData.Data() + byteOffset, sizeof(u16));
        outVertexIndex = static_cast<u32>(value);
        return true;
    }

    if (view.indexElementSize == sizeof(u32))
    {
        const usize byteOffset = static_cast<usize>(indexOffset) * sizeof(u32);
        if (byteOffset > view.indexData.Size() || (view.indexData.Size() - byteOffset) < sizeof(u32))
        {
            return false;
        }

        u32 value = 0;
        std::memcpy(&value, view.indexData.Data() + byteOffset, sizeof(u32));
        outVertexIndex = value;
        return true;
    }

    return false;
}

[[nodiscard]] static bool TryReadMeshPosition(const Asset::GenaMeshView& view,
                                              u32 vertexIndex,
                                              Vec3& outPosition)
{
    outPosition = Vec3::Zero();

    if (view.vertexStride < sizeof(float) * 3u)
    {
        return false;
    }

    const usize byteOffset = static_cast<usize>(vertexIndex) * static_cast<usize>(view.vertexStride);
    if (byteOffset > view.vertexData.Size() || (view.vertexData.Size() - byteOffset) < (sizeof(float) * 3u))
    {
        return false;
    }

    float xyz[3] = {};
    std::memcpy(xyz, view.vertexData.Data() + byteOffset, sizeof(xyz));
    outPosition = Vec3(xyz[0], xyz[1], xyz[2]);
    return true;
}

[[nodiscard]] static bool ComputeIndexRangeLocalBounds(const Asset::GenaMeshView& view,
                                                       u32 indexOffset,
                                                       u32 indexCount,
                                                       AABB& outBounds)
{
    outBounds = AABB{};

    if (indexCount == 0 || view.vertexCount == 0 || view.indexCount == 0)
    {
        return false;
    }

    if (indexOffset > view.indexCount || (view.indexCount - indexOffset) < indexCount)
    {
        return false;
    }

    for (u32 i = 0; i < indexCount; ++i)
    {
        u32 vertexIndex = 0;
        if (!TryReadMeshIndex(view, indexOffset + i, vertexIndex) || vertexIndex >= view.vertexCount)
        {
            return false;
        }

        Vec3 position{};
        if (!TryReadMeshPosition(view, vertexIndex, position))
        {
            return false;
        }

        outBounds.Expand(position);
    }

    return outBounds.IsValid();
}

[[nodiscard]] static bool IsSubMeshVisibleInFrustum(
    const Frustum& cameraFrustum,
    bool hasCameraFrustum,
    bool enableFrustumCulling,
    const AABB& localBounds,
    const Mat4x4& model)
{
    if (!enableFrustumCulling || !hasCameraFrustum || !localBounds.IsValid())
    {
        return true;
    }

    const Vec3 centerWs = model.TransformPoint(localBounds.Center());
    const Vec3 extentsLs = localBounds.Extents();
    const Vec3 scaleWs = model.GetScale();
    const f32 maxScale = std::max(std::max(std::fabs(scaleWs.x), std::fabs(scaleWs.y)), std::fabs(scaleWs.z));

    // Conservative expansion avoids near-plane popping for rotated/non-uniform scaled meshes.
    const f32 radiusWs = std::max(extentsLs.Length() * maxScale, 0.01f) + 0.05f;
    return cameraFrustum.TestSphere(centerWs, radiusWs) != FrustumResult::Outside;
}

[[nodiscard]] static u64 BuildMeshSlotKey(Asset::AssetID meshAssetId, u32 slotIndex)
{
    const u64 hi = BuildAssetKey(meshAssetId);
    return hi ^ (static_cast<u64>(slotIndex) + 0x517cc1b727220a95ull + (hi << 7ull) + (hi >> 3ull));
}

[[nodiscard]] static u64 BuildStressMapSubmissionLogKey(
    u32 entityIndex,
    u64 meshKey,
    u32 subMeshIndex,
    u32 materialIndex,
    u32 indexOffset,
    u32 indexCount)
{
    u64 key = static_cast<u64>(entityIndex);
    key ^= meshKey + 0x9e3779b97f4a7c15ull + (key << 6ull) + (key >> 2ull);
    key ^= static_cast<u64>(subMeshIndex) + 0x9e3779b97f4a7c15ull + (key << 6ull) + (key >> 2ull);
    key ^= static_cast<u64>(materialIndex) + 0x9e3779b97f4a7c15ull + (key << 6ull) + (key >> 2ull);
    key ^= static_cast<u64>(indexOffset) + 0x9e3779b97f4a7c15ull + (key << 6ull) + (key >> 2ull);
    key ^= static_cast<u64>(indexCount) + 0x9e3779b97f4a7c15ull + (key << 6ull) + (key >> 2ull);
    return key;
}

static void LogStressMapSubmissionOnce(
    ECS::Entity entity,
    u64 meshKey,
    u32 subMeshIndex,
    u32 materialIndex,
    u32 indexOffset,
    u32 indexCount)
{
    static std::unordered_set<u64> s_loggedSubmissions;

    const u64 logKey = BuildStressMapSubmissionLogKey(
        entity.index,
        meshKey,
        subMeshIndex,
        materialIndex,
        indexOffset,
        indexCount);
    if (!s_loggedSubmissions.emplace(logKey).second)
    {
        return;
    }

    GEN_LOG_INFO(
        kLogCategory,
        "[StressMapDebug] Entity %u -> mesh %llu -> submesh %u -> material %u -> indexOffset %u -> indexCount %u",
        static_cast<unsigned int>(entity.index),
        static_cast<unsigned long long>(meshKey),
        static_cast<unsigned int>(subMeshIndex),
        static_cast<unsigned int>(materialIndex),
        static_cast<unsigned int>(indexOffset),
        static_cast<unsigned int>(indexCount));
}

[[nodiscard]] bool TryRegisterTextureFromSourceAsset(
    const Asset::AssetDatabase* assetDatabase,
    const char* projectRoot,
    Asset::AssetID textureAssetId,
    Render::Renderer& renderer,
    u32& outTextureIndex)
{
    outTextureIndex = 0;

    if (assetDatabase == nullptr || projectRoot == nullptr || projectRoot[0] == '\0' || !textureAssetId.IsValid())
    {
        return false;
    }

    const Asset::AssetDescriptor* descriptor = assetDatabase->FindByID(textureAssetId);
    if (descriptor == nullptr || descriptor->sourcePath[0] == '\0')
    {
        return false;
    }

    std::filesystem::path sourcePath(descriptor->sourcePath);
    if (!sourcePath.is_absolute())
    {
        sourcePath = std::filesystem::path(projectRoot) / sourcePath;
    }

    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_uc* pixels = stbi_load(sourcePath.string().c_str(), &width, &height, &channels, 4);
    if (pixels == nullptr || width <= 0 || height <= 0)
    {
        if (pixels != nullptr)
        {
            stbi_image_free(pixels);
        }
        return false;
    }

    const usize pixelBytes = static_cast<usize>(width) * static_cast<usize>(height) * 4u;
    const bool uploaded = renderer.RegisterRuntimeTextureRgba8(
        Span<const u8>(reinterpret_cast<const u8*>(pixels), pixelBytes),
        static_cast<u32>(width),
        static_cast<u32>(height),
        outTextureIndex);

    stbi_image_free(pixels);
    return uploaded;
}

[[nodiscard]] bool ParseSlotIndexFromMaterialFileName(const std::string& fileName,
                                                      const std::string& prefix,
                                                      u32& outSlotIndex)
{
    if (fileName.size() <= prefix.size())
    {
        return false;
    }

    if (fileName.compare(0, prefix.size(), prefix) != 0)
    {
        return false;
    }

    usize pos = prefix.size();
    if (pos >= fileName.size() || fileName[pos] < '0' || fileName[pos] > '9')
    {
        return false;
    }

    u32 value = 0;
    while (pos < fileName.size() && fileName[pos] >= '0' && fileName[pos] <= '9')
    {
        value = static_cast<u32>(value * 10u + static_cast<u32>(fileName[pos] - '0'));
        ++pos;
    }

    outSlotIndex = value;
    return true;
}

[[nodiscard]] std::string SanitizeToken(const std::string& value)
{
    std::string sanitized;
    sanitized.reserve(value.size());
    for (char c : value)
    {
        const bool alphaNum = (c >= 'a' && c <= 'z')
                            || (c >= 'A' && c <= 'Z')
                            || (c >= '0' && c <= '9');
        if (alphaNum || c == '_' || c == '-')
        {
            sanitized.push_back(c);
        }
        else
        {
            sanitized.push_back('_');
        }
    }

    if (sanitized.empty())
    {
        return std::string("asset");
    }

    return sanitized;
}

[[nodiscard]] bool TryResolveImportedSlotMaterialFromMeshSource(
    const Asset::AssetDatabase* assetDatabase,
    const char* projectRoot,
    Asset::AssetID meshAssetId,
    u32 slotIndex,
    Scene::MaterialComponent& outMaterial)
{
    if (assetDatabase == nullptr || projectRoot == nullptr || projectRoot[0] == '\0' || !meshAssetId.IsValid())
    {
        return false;
    }

    const Asset::AssetDescriptor* meshDesc = assetDatabase->FindByID(meshAssetId);
    if (meshDesc == nullptr || meshDesc->sourcePath[0] == '\0')
    {
        return false;
    }

    std::filesystem::path sourcePath(meshDesc->sourcePath);
    if (!sourcePath.is_absolute())
    {
        sourcePath = std::filesystem::path(projectRoot) / sourcePath;
    }

    const std::string meshStem = SanitizeToken(sourcePath.stem().string());
    if (meshStem.empty())
    {
        return false;
    }

    const std::filesystem::path extractedDir = sourcePath.parent_path() / (meshStem + "_extracted");
    std::error_code ec;
    if (!std::filesystem::exists(extractedDir, ec) || ec)
    {
        return false;
    }

    const std::string prefix = meshStem + "_mat";
    for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(extractedDir, ec))
    {
        if (ec || !entry.is_regular_file())
        {
            continue;
        }

        const std::filesystem::path filePath = entry.path();
        if (filePath.extension() != ".gmat")
        {
            continue;
        }

        u32 parsedSlotIndex = 0;
        if (!ParseSlotIndexFromMaterialFileName(filePath.filename().string(), prefix, parsedSlotIndex)
            || parsedSlotIndex != slotIndex)
        {
            continue;
        }

        const std::string materialPath = filePath.string();
        if (!LoadMaterialFromGmat(materialPath.c_str(), outMaterial))
        {
            return false;
        }

        static_cast<void>(ResolveMaterialTextureAssetsFromGmat(
            materialPath.c_str(),
            assetDatabase,
            projectRoot,
            outMaterial));
        return true;
    }

    return false;
}

[[nodiscard]] static u32 CountEntities(ECS::Registry& registry)
{
    u32 count = 0;
    const auto& archetypes = registry.GetArchetypes();
    for (usize ai = 0; ai < archetypes.Size(); ++ai)
    {
        ECS::Archetype* archetype = archetypes[ai];
        const u32 chunkCount = archetype->GetChunkCount();
        for (u32 ci = 0; ci < chunkCount; ++ci)
        {
            count += archetype->GetChunk(ci).count;
        }
    }
    return count;
}

void NormalizeSlashes(std::string& path)
{
    for (char& c : path)
    {
        if (c == '\\')
        {
            c = '/';
        }
    }
}

[[nodiscard]] std::string MakePrefabSafeName(const char* rawName)
{
    std::string safe;
    if (rawName == nullptr)
    {
        return std::string("Prefab");
    }

    const usize len = std::strlen(rawName);
    safe.reserve(len);
    for (usize i = 0; i < len; ++i)
    {
        const char c = rawName[i];
        const bool isAlphaNum = (c >= 'a' && c <= 'z')
                             || (c >= 'A' && c <= 'Z')
                             || (c >= '0' && c <= '9');
        if (isAlphaNum || c == '_' || c == '-')
        {
            safe.push_back(c);
        }
        else if (c == ' ')
        {
            safe.push_back('_');
        }
    }

    if (safe.empty())
    {
        safe = "Prefab";
    }
    return safe;
}

[[nodiscard]] std::filesystem::path BuildUniquePrefabPath(
    const std::filesystem::path& directory,
    const char* baseName)
{
    const std::string safeBase = MakePrefabSafeName(baseName);
    std::filesystem::path candidate = directory / (safeBase + ".gfab");
    std::error_code ec;
    if (!std::filesystem::exists(candidate, ec))
    {
        return candidate;
    }

    for (u32 i = 1; i < 1000; ++i)
    {
        char suffix[16] = {};
        std::snprintf(suffix, sizeof(suffix), "_%03u", i);
        candidate = directory / (safeBase + suffix + ".gfab");
        ec.clear();
        if (!std::filesystem::exists(candidate, ec))
        {
            return candidate;
        }
    }

    return std::filesystem::path();
}

[[nodiscard]] bool IsEntityInSubtree(
    ECS::Registry& registry,
    ECS::Entity rootEntity,
    ECS::Entity candidate)
{
    if (!registry.IsAlive(candidate))
    {
        return false;
    }
    if (candidate == rootEntity)
    {
        return true;
    }

    const Scene::TransformComponent* transform = registry.TryGetComponent<Scene::TransformComponent>(candidate);
    while (transform != nullptr && transform->parent.IsValid() && registry.IsAlive(transform->parent))
    {
        if (transform->parent == rootEntity)
        {
            return true;
        }
        transform = registry.TryGetComponent<Scene::TransformComponent>(transform->parent);
    }

    return false;
}

[[nodiscard]] std::array<char, 65536> BuildDialogFilterBuffer(const char* filter)
{
    std::array<char, 65536> out{};
    if (filter == nullptr)
    {
        return out;
    }

    usize wi = 0;
    for (usize i = 0; filter[i] != '\0' && wi + 1 < out.size(); ++i)
    {
        out[wi++] = (filter[i] == '|') ? '\0' : filter[i];
    }
    if (wi < out.size())
    {
        out[wi++] = '\0';
    }
    if (wi < out.size())
    {
        out[wi] = '\0';
    }
    return out;
}

[[nodiscard]] bool OpenNativeOpenFileDialog(const char* title,
                                            const char* filter,
                                            bool allowMultiSelect,
                                            std::vector<std::string>& outPaths)
{
#if defined(_WIN32)
    outPaths.clear();

    std::array<char, 65536> fileBuffer{};
    std::array<char, 65536> filterBuffer = BuildDialogFilterBuffer(filter);

    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = nullptr;
    ofn.lpstrFilter = filterBuffer.data();
    ofn.lpstrFile = fileBuffer.data();
    ofn.nMaxFile = static_cast<DWORD>(fileBuffer.size());
    ofn.lpstrTitle = title;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_EXPLORER;
    if (allowMultiSelect)
    {
        ofn.Flags |= OFN_ALLOWMULTISELECT;
    }

    if (!::GetOpenFileNameA(&ofn))
    {
        return false;
    }

    if (!allowMultiSelect)
    {
        std::string selected(fileBuffer.data());
        NormalizeSlashes(selected);
        outPaths.push_back(selected);
        return true;
    }

    const char* first = fileBuffer.data();
    const char* second = first + std::strlen(first) + 1;
    if (*second == '\0')
    {
        std::string selected(first);
        NormalizeSlashes(selected);
        outPaths.push_back(selected);
        return true;
    }

    const std::string directory(first);
    const char* it = second;
    while (*it != '\0')
    {
        std::string fullPath = directory;
        if (!fullPath.empty() && fullPath.back() != '/' && fullPath.back() != '\\')
        {
            fullPath.push_back('/');
        }
        fullPath += it;
        NormalizeSlashes(fullPath);
        outPaths.push_back(fullPath);
        it += std::strlen(it) + 1;
    }

    return !outPaths.empty();
#else
    (void)title;
    (void)filter;
    (void)allowMultiSelect;
    (void)outPaths;
    return false;
#endif
}

[[nodiscard]] bool OpenNativeSaveFileDialog(const char* title,
                                            const char* filter,
                                            const char* defaultExtension,
                                            std::string& outPath)
{
#if defined(_WIN32)
    outPath.clear();

    std::array<char, 4096> fileBuffer{};
    std::array<char, 65536> filterBuffer = BuildDialogFilterBuffer(filter);

    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = nullptr;
    ofn.lpstrFilter = filterBuffer.data();
    ofn.lpstrFile = fileBuffer.data();
    ofn.nMaxFile = static_cast<DWORD>(fileBuffer.size());
    ofn.lpstrTitle = title;
    ofn.lpstrDefExt = defaultExtension;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_OVERWRITEPROMPT | OFN_EXPLORER;

    if (!::GetSaveFileNameA(&ofn))
    {
        return false;
    }

    outPath = fileBuffer.data();
    NormalizeSlashes(outPath);
    return !outPath.empty();
#else
    (void)title;
    (void)filter;
    (void)defaultExtension;
    (void)outPath;
    return false;
#endif
}

void ClearRegistryEntities(ECS::Registry& registry, Core::Memory::Allocator* allocator)
{
    if (allocator == nullptr)
    {
        return;
    }

    Array<ECS::Entity> toDestroy(allocator);
    const auto& archetypes = registry.GetArchetypes();
    for (usize ai = 0; ai < archetypes.Size(); ++ai)
    {
        ECS::Archetype* archetype = archetypes[ai];
        const u32 chunkCount = archetype->GetChunkCount();
        for (u32 ci = 0; ci < chunkCount; ++ci)
        {
            const ECS::Archetype::Chunk& chunk = archetype->GetChunk(ci);
            const ECS::Entity* entities = archetype->GetEntityArray(ci);
            for (u32 row = 0; row < chunk.count; ++row)
            {
                toDestroy.PushBack(entities[row]);
            }
        }
    }

    for (usize i = 0; i < toDestroy.Size(); ++i)
    {
        registry.DestroyEntity(toDestroy[i]);
    }
}

void CopyRegistryToRegistry(ECS::Registry& src,
                            ECS::Registry& dst,
                            Core::Memory::Allocator* allocator)
{
    if (allocator == nullptr)
    {
        return;
    }

    HashMap<ECS::Entity, ECS::Entity, ECS::EntityHash> entityMap(allocator);
    Array<ECS::Entity> sourceEntities(allocator);

    const auto& archetypes = src.GetArchetypes();
    for (usize ai = 0; ai < archetypes.Size(); ++ai)
    {
        ECS::Archetype* archetype = archetypes[ai];
        const u32 chunkCount = archetype->GetChunkCount();
        for (u32 ci = 0; ci < chunkCount; ++ci)
        {
            const ECS::Archetype::Chunk& chunk = archetype->GetChunk(ci);
            const ECS::Entity* entities = archetype->GetEntityArray(ci);
            for (u32 row = 0; row < chunk.count; ++row)
            {
                ECS::Entity srcEntity = entities[row];
                if (entityMap.Find(srcEntity) != nullptr)
                {
                    continue;
                }

                ECS::Entity dstEntity = dst.CreateEntity();
                entityMap.Insert(srcEntity, dstEntity);
                sourceEntities.PushBack(srcEntity);
            }
        }
    }

    for (usize i = 0; i < sourceEntities.Size(); ++i)
    {
        ECS::Entity srcEntity = sourceEntities[i];
        ECS::Entity* dstEntity = entityMap.Find(srcEntity);
        if (dstEntity == nullptr)
        {
            continue;
        }

        if (const auto* tx = src.TryGetComponent<Scene::TransformComponent>(srcEntity))
        {
            Scene::TransformComponent out = *tx;
            out.parent = ECS::Entity::Invalid();
            out.dirty  = true;
            dst.AddComponent<Scene::TransformComponent>(*dstEntity, out);
        }
        if (const auto* mesh = src.TryGetComponent<Scene::MeshComponent>(srcEntity))
        {
            dst.AddComponent<Scene::MeshComponent>(*dstEntity, *mesh);
        }
        if (const auto* skelMesh = src.TryGetComponent<Scene::SkeletalMeshComponent>(srcEntity))
        {
            dst.AddComponent<Scene::SkeletalMeshComponent>(*dstEntity, *skelMesh);
        }
        if (const auto* animPlayer = src.TryGetComponent<Scene::AnimationPlayerComponent>(srcEntity))
        {
            dst.AddComponent<Scene::AnimationPlayerComponent>(*dstEntity, *animPlayer);
        }
        if (const auto* skelPose = src.TryGetComponent<Scene::SkeletalPoseComponent>(srcEntity))
        {
            dst.AddComponent<Scene::SkeletalPoseComponent>(*dstEntity, *skelPose);
        }
        if (const auto* material = src.TryGetComponent<Scene::MaterialComponent>(srcEntity))
        {
            dst.AddComponent<Scene::MaterialComponent>(*dstEntity, *material);
        }
        if (const auto* name = src.TryGetComponent<Scene::NameComponent>(srcEntity))
        {
            dst.AddComponent<Scene::NameComponent>(*dstEntity, *name);
        }
        if (const auto* cam = src.TryGetComponent<Scene::CameraComponent>(srcEntity))
        {
            dst.AddComponent<Scene::CameraComponent>(*dstEntity, *cam);
        }
        if (const auto* light = src.TryGetComponent<Scene::DirectionalLightComponent>(srcEntity))
        {
            dst.AddComponent<Scene::DirectionalLightComponent>(*dstEntity, *light);
        }
        if (const auto* skylight = src.TryGetComponent<Scene::SkylightComponent>(srcEntity))
        {
            dst.AddComponent<Scene::SkylightComponent>(*dstEntity, *skylight);
        }
        if (const auto* skybox = src.TryGetComponent<Scene::SkyboxComponent>(srcEntity))
        {
            dst.AddComponent<Scene::SkyboxComponent>(*dstEntity, *skybox);
        }
        if (const auto* point = src.TryGetComponent<Scene::PointLightComponent>(srcEntity))
        {
            dst.AddComponent<Scene::PointLightComponent>(*dstEntity, *point);
        }
        if (const auto* spot = src.TryGetComponent<Scene::SpotLightComponent>(srcEntity))
        {
            dst.AddComponent<Scene::SpotLightComponent>(*dstEntity, *spot);
        }
        if (const auto* renderSettings = src.TryGetComponent<Scene::RenderSettingsComponent>(srcEntity))
        {
            dst.AddComponent<Scene::RenderSettingsComponent>(*dstEntity, *renderSettings);
        }
        if (const auto* post = src.TryGetComponent<Scene::PostProcessSettingsComponent>(srcEntity))
        {
            dst.AddComponent<Scene::PostProcessSettingsComponent>(*dstEntity, *post);
        }
        if (const auto* collider = src.TryGetComponent<Physics::ColliderComponent>(srcEntity))
        {
            dst.AddComponent<Physics::ColliderComponent>(*dstEntity, *collider);
        }
        if (const auto* body = src.TryGetComponent<Physics::PhysicsBodyComponent>(srcEntity))
        {
            dst.AddComponent<Physics::PhysicsBodyComponent>(*dstEntity, *body);
        }
        if (const auto* controller = src.TryGetComponent<Gameplay::CharacterControllerComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::CharacterControllerComponent>(*dstEntity, *controller);
        }
        if (const auto* cameraFollow = src.TryGetComponent<Gameplay::CameraFollowComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::CameraFollowComponent>(*dstEntity, *cameraFollow);
        }
        if (const auto* health = src.TryGetComponent<Gameplay::HealthComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::HealthComponent>(*dstEntity, *health);
        }
        if (const auto* team = src.TryGetComponent<Gameplay::TeamComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::TeamComponent>(*dstEntity, *team);
        }
        if (const auto* interactable = src.TryGetComponent<Gameplay::InteractableComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::InteractableComponent>(*dstEntity, *interactable);
        }
        if (const auto* damageOnContact = src.TryGetComponent<Gameplay::DamageOnContactComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::DamageOnContactComponent>(*dstEntity, *damageOnContact);
        }
        if (const auto* lifetime = src.TryGetComponent<Gameplay::LifetimeComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::LifetimeComponent>(*dstEntity, *lifetime);
        }
        if (const auto* gameplayTags = src.TryGetComponent<Gameplay::GameplayTagSetComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::GameplayTagSetComponent>(*dstEntity, *gameplayTags);
        }
        if (const auto* ability = src.TryGetComponent<Gameplay::AbilityComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::AbilityComponent>(*dstEntity, *ability);
        }
        if (const auto* script = src.TryGetComponent<Gameplay::ScriptComponent>(srcEntity))
        {
            Gameplay::ScriptComponent copy = *script;
            copy.chunkRef = Gameplay::ScriptComponent::kLuaNoRef;
            copy.onCreateRef = Gameplay::ScriptComponent::kLuaNoRef;
            copy.onUpdateRef = Gameplay::ScriptComponent::kLuaNoRef;
            copy.onEventRef = Gameplay::ScriptComponent::kLuaNoRef;
            copy.stateRef = Gameplay::ScriptComponent::kLuaNoRef;
            copy.loaded = false;
            copy.createdCalled = false;
            copy.lastWriteTimeToken = 0;
            dst.AddComponent<Gameplay::ScriptComponent>(*dstEntity, copy);
        }
    }

    for (usize i = 0; i < sourceEntities.Size(); ++i)
    {
        ECS::Entity srcEntity = sourceEntities[i];
        ECS::Entity* mappedChild = entityMap.Find(srcEntity);
        if (mappedChild == nullptr)
        {
            continue;
        }

        auto* srcTx = src.TryGetComponent<Scene::TransformComponent>(srcEntity);
        auto* dstTx = dst.TryGetComponent<Scene::TransformComponent>(*mappedChild);
        if (srcTx == nullptr || dstTx == nullptr)
        {
            continue;
        }

        if (!srcTx->parent.IsValid())
        {
            dstTx->parent = ECS::Entity::Invalid();
            continue;
        }

        if (ECS::Entity* mappedParent = entityMap.Find(srcTx->parent); mappedParent != nullptr)
        {
            dstTx->parent = *mappedParent;
        }
        else
        {
            dstTx->parent = ECS::Entity::Invalid();
        }
    }
}

void CopyEntitySubtreeToRegistry(
    ECS::Registry& src,
    ECS::Entity rootEntity,
    ECS::Registry& dst,
    Core::Memory::Allocator* allocator)
{
    if (allocator == nullptr || !src.IsAlive(rootEntity))
    {
        return;
    }

    HashMap<ECS::Entity, ECS::Entity, ECS::EntityHash> entityMap(allocator);
    Array<ECS::Entity> sourceEntities(allocator);

    const auto& archetypes = src.GetArchetypes();
    for (usize ai = 0; ai < archetypes.Size(); ++ai)
    {
        ECS::Archetype* archetype = archetypes[ai];
        const u32 chunkCount = archetype->GetChunkCount();
        for (u32 ci = 0; ci < chunkCount; ++ci)
        {
            const ECS::Archetype::Chunk& chunk = archetype->GetChunk(ci);
            const ECS::Entity* entities = archetype->GetEntityArray(ci);
            for (u32 row = 0; row < chunk.count; ++row)
            {
                const ECS::Entity srcEntity = entities[row];
                if (!IsEntityInSubtree(src, rootEntity, srcEntity))
                {
                    continue;
                }

                ECS::Entity dstEntity = dst.CreateEntity();
                entityMap.Insert(srcEntity, dstEntity);
                sourceEntities.PushBack(srcEntity);
            }
        }
    }

    for (usize i = 0; i < sourceEntities.Size(); ++i)
    {
        ECS::Entity srcEntity = sourceEntities[i];
        ECS::Entity* dstEntity = entityMap.Find(srcEntity);
        if (dstEntity == nullptr)
        {
            continue;
        }

        if (const auto* tx = src.TryGetComponent<Scene::TransformComponent>(srcEntity))
        {
            Scene::TransformComponent out = *tx;
            out.parent = ECS::Entity::Invalid();
            out.dirty  = true;
            dst.AddComponent<Scene::TransformComponent>(*dstEntity, out);
        }
        if (const auto* mesh = src.TryGetComponent<Scene::MeshComponent>(srcEntity))
        {
            dst.AddComponent<Scene::MeshComponent>(*dstEntity, *mesh);
        }
        if (const auto* skelMesh = src.TryGetComponent<Scene::SkeletalMeshComponent>(srcEntity))
        {
            dst.AddComponent<Scene::SkeletalMeshComponent>(*dstEntity, *skelMesh);
        }
        if (const auto* animPlayer = src.TryGetComponent<Scene::AnimationPlayerComponent>(srcEntity))
        {
            dst.AddComponent<Scene::AnimationPlayerComponent>(*dstEntity, *animPlayer);
        }
        if (const auto* skelPose = src.TryGetComponent<Scene::SkeletalPoseComponent>(srcEntity))
        {
            dst.AddComponent<Scene::SkeletalPoseComponent>(*dstEntity, *skelPose);
        }
        if (const auto* material = src.TryGetComponent<Scene::MaterialComponent>(srcEntity))
        {
            dst.AddComponent<Scene::MaterialComponent>(*dstEntity, *material);
        }
        if (const auto* name = src.TryGetComponent<Scene::NameComponent>(srcEntity))
        {
            dst.AddComponent<Scene::NameComponent>(*dstEntity, *name);
        }
        if (const auto* cam = src.TryGetComponent<Scene::CameraComponent>(srcEntity))
        {
            dst.AddComponent<Scene::CameraComponent>(*dstEntity, *cam);
        }
        if (const auto* light = src.TryGetComponent<Scene::DirectionalLightComponent>(srcEntity))
        {
            dst.AddComponent<Scene::DirectionalLightComponent>(*dstEntity, *light);
        }
        if (const auto* skylight = src.TryGetComponent<Scene::SkylightComponent>(srcEntity))
        {
            dst.AddComponent<Scene::SkylightComponent>(*dstEntity, *skylight);
        }
        if (const auto* skybox = src.TryGetComponent<Scene::SkyboxComponent>(srcEntity))
        {
            dst.AddComponent<Scene::SkyboxComponent>(*dstEntity, *skybox);
        }
        if (const auto* point = src.TryGetComponent<Scene::PointLightComponent>(srcEntity))
        {
            dst.AddComponent<Scene::PointLightComponent>(*dstEntity, *point);
        }
        if (const auto* spot = src.TryGetComponent<Scene::SpotLightComponent>(srcEntity))
        {
            dst.AddComponent<Scene::SpotLightComponent>(*dstEntity, *spot);
        }
        if (const auto* renderSettings = src.TryGetComponent<Scene::RenderSettingsComponent>(srcEntity))
        {
            dst.AddComponent<Scene::RenderSettingsComponent>(*dstEntity, *renderSettings);
        }
        if (const auto* post = src.TryGetComponent<Scene::PostProcessSettingsComponent>(srcEntity))
        {
            dst.AddComponent<Scene::PostProcessSettingsComponent>(*dstEntity, *post);
        }
        if (const auto* collider = src.TryGetComponent<Physics::ColliderComponent>(srcEntity))
        {
            dst.AddComponent<Physics::ColliderComponent>(*dstEntity, *collider);
        }
        if (const auto* body = src.TryGetComponent<Physics::PhysicsBodyComponent>(srcEntity))
        {
            dst.AddComponent<Physics::PhysicsBodyComponent>(*dstEntity, *body);
        }
        if (const auto* controller = src.TryGetComponent<Gameplay::CharacterControllerComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::CharacterControllerComponent>(*dstEntity, *controller);
        }
        if (const auto* cameraFollow = src.TryGetComponent<Gameplay::CameraFollowComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::CameraFollowComponent>(*dstEntity, *cameraFollow);
        }
        if (const auto* health = src.TryGetComponent<Gameplay::HealthComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::HealthComponent>(*dstEntity, *health);
        }
        if (const auto* team = src.TryGetComponent<Gameplay::TeamComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::TeamComponent>(*dstEntity, *team);
        }
        if (const auto* interactable = src.TryGetComponent<Gameplay::InteractableComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::InteractableComponent>(*dstEntity, *interactable);
        }
        if (const auto* damageOnContact = src.TryGetComponent<Gameplay::DamageOnContactComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::DamageOnContactComponent>(*dstEntity, *damageOnContact);
        }
        if (const auto* lifetime = src.TryGetComponent<Gameplay::LifetimeComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::LifetimeComponent>(*dstEntity, *lifetime);
        }
        if (const auto* gameplayTags = src.TryGetComponent<Gameplay::GameplayTagSetComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::GameplayTagSetComponent>(*dstEntity, *gameplayTags);
        }
        if (const auto* ability = src.TryGetComponent<Gameplay::AbilityComponent>(srcEntity))
        {
            dst.AddComponent<Gameplay::AbilityComponent>(*dstEntity, *ability);
        }
        if (const auto* script = src.TryGetComponent<Gameplay::ScriptComponent>(srcEntity))
        {
            Gameplay::ScriptComponent copy = *script;
            copy.chunkRef = Gameplay::ScriptComponent::kLuaNoRef;
            copy.onCreateRef = Gameplay::ScriptComponent::kLuaNoRef;
            copy.onUpdateRef = Gameplay::ScriptComponent::kLuaNoRef;
            copy.onEventRef = Gameplay::ScriptComponent::kLuaNoRef;
            copy.stateRef = Gameplay::ScriptComponent::kLuaNoRef;
            copy.loaded = false;
            copy.createdCalled = false;
            copy.lastWriteTimeToken = 0;
            dst.AddComponent<Gameplay::ScriptComponent>(*dstEntity, copy);
        }
    }

    for (usize i = 0; i < sourceEntities.Size(); ++i)
    {
        ECS::Entity srcEntity = sourceEntities[i];
        ECS::Entity* mappedChild = entityMap.Find(srcEntity);
        if (mappedChild == nullptr)
        {
            continue;
        }

        auto* srcTx = src.TryGetComponent<Scene::TransformComponent>(srcEntity);
        auto* dstTx = dst.TryGetComponent<Scene::TransformComponent>(*mappedChild);
        if (srcTx == nullptr || dstTx == nullptr)
        {
            continue;
        }

        if (!srcTx->parent.IsValid())
        {
            dstTx->parent = ECS::Entity::Invalid();
            continue;
        }

        if (ECS::Entity* mappedParent = entityMap.Find(srcTx->parent); mappedParent != nullptr)
        {
            dstTx->parent = *mappedParent;
        }
        else
        {
            dstTx->parent = ECS::Entity::Invalid();
        }
    }
}

[[nodiscard]] ECS::Entity CreatePrimitiveEntity(ECS::Registry& registry, Scene::MeshGeometryType type)
{
    ECS::Entity e = registry.CreateEntity();
    registry.AddComponent<Scene::TransformComponent>(e);
    auto& mesh = registry.AddComponent<Scene::MeshComponent>(e);
    mesh.geometryType = type;
    registry.AddComponent<Physics::ColliderComponent>(e, BuildDefaultPrimitiveCollider(type));
    char baseName[64] = {};
    BuildDefaultEntityBaseName(e, registry, baseName, sizeof(baseName));
    AssignUniqueEntityName(e, registry, baseName);
    return e;
}

[[nodiscard]] ECS::Entity DuplicateEntity(ECS::Registry& registry, ECS::Entity srcEntity)
{
    if (!registry.IsAlive(srcEntity))
    {
        return ECS::Entity::Invalid();
    }

    ECS::Entity dstEntity = registry.CreateEntity();

    if (const auto* tx = registry.TryGetComponent<Scene::TransformComponent>(srcEntity))
    {
        Scene::TransformComponent copy = *tx;
        copy.dirty = true;
        registry.AddComponent<Scene::TransformComponent>(dstEntity, copy);
    }
    else
    {
        registry.AddComponent<Scene::TransformComponent>(dstEntity);
    }

    if (const auto* mesh = registry.TryGetComponent<Scene::MeshComponent>(srcEntity))
    {
        registry.AddComponent<Scene::MeshComponent>(dstEntity, *mesh);
    }
    if (const auto* skelMesh = registry.TryGetComponent<Scene::SkeletalMeshComponent>(srcEntity))
    {
        registry.AddComponent<Scene::SkeletalMeshComponent>(dstEntity, *skelMesh);
    }
    if (const auto* animPlayer = registry.TryGetComponent<Scene::AnimationPlayerComponent>(srcEntity))
    {
        registry.AddComponent<Scene::AnimationPlayerComponent>(dstEntity, *animPlayer);
    }
    if (const auto* skelPose = registry.TryGetComponent<Scene::SkeletalPoseComponent>(srcEntity))
    {
        registry.AddComponent<Scene::SkeletalPoseComponent>(dstEntity, *skelPose);
    }
    if (const auto* material = registry.TryGetComponent<Scene::MaterialComponent>(srcEntity))
    {
        registry.AddComponent<Scene::MaterialComponent>(dstEntity, *material);
    }
    if (const auto* name = registry.TryGetComponent<Scene::NameComponent>(srcEntity))
    {
        registry.AddComponent<Scene::NameComponent>(dstEntity, *name);
    }
    if (const auto* cam = registry.TryGetComponent<Scene::CameraComponent>(srcEntity))
    {
        registry.AddComponent<Scene::CameraComponent>(dstEntity, *cam);
    }
    if (const auto* light = registry.TryGetComponent<Scene::DirectionalLightComponent>(srcEntity))
    {
        registry.AddComponent<Scene::DirectionalLightComponent>(dstEntity, *light);
    }
    if (const auto* skylight = registry.TryGetComponent<Scene::SkylightComponent>(srcEntity))
    {
        registry.AddComponent<Scene::SkylightComponent>(dstEntity, *skylight);
    }
    if (const auto* skybox = registry.TryGetComponent<Scene::SkyboxComponent>(srcEntity))
    {
        registry.AddComponent<Scene::SkyboxComponent>(dstEntity, *skybox);
    }
    if (const auto* point = registry.TryGetComponent<Scene::PointLightComponent>(srcEntity))
    {
        registry.AddComponent<Scene::PointLightComponent>(dstEntity, *point);
    }
    if (const auto* spot = registry.TryGetComponent<Scene::SpotLightComponent>(srcEntity))
    {
        registry.AddComponent<Scene::SpotLightComponent>(dstEntity, *spot);
    }
    if (const auto* collider = registry.TryGetComponent<Physics::ColliderComponent>(srcEntity))
    {
        registry.AddComponent<Physics::ColliderComponent>(dstEntity, *collider);
    }
    if (const auto* body = registry.TryGetComponent<Physics::PhysicsBodyComponent>(srcEntity))
    {
        registry.AddComponent<Physics::PhysicsBodyComponent>(dstEntity, *body);
    }
    if (const auto* controller = registry.TryGetComponent<Gameplay::CharacterControllerComponent>(srcEntity))
    {
        registry.AddComponent<Gameplay::CharacterControllerComponent>(dstEntity, *controller);
    }
    if (const auto* cameraFollow = registry.TryGetComponent<Gameplay::CameraFollowComponent>(srcEntity))
    {
        registry.AddComponent<Gameplay::CameraFollowComponent>(dstEntity, *cameraFollow);
    }
    if (const auto* health = registry.TryGetComponent<Gameplay::HealthComponent>(srcEntity))
    {
        registry.AddComponent<Gameplay::HealthComponent>(dstEntity, *health);
    }
    if (const auto* team = registry.TryGetComponent<Gameplay::TeamComponent>(srcEntity))
    {
        registry.AddComponent<Gameplay::TeamComponent>(dstEntity, *team);
    }
    if (const auto* interactable = registry.TryGetComponent<Gameplay::InteractableComponent>(srcEntity))
    {
        registry.AddComponent<Gameplay::InteractableComponent>(dstEntity, *interactable);
    }
    if (const auto* damageOnContact = registry.TryGetComponent<Gameplay::DamageOnContactComponent>(srcEntity))
    {
        registry.AddComponent<Gameplay::DamageOnContactComponent>(dstEntity, *damageOnContact);
    }
    if (const auto* lifetime = registry.TryGetComponent<Gameplay::LifetimeComponent>(srcEntity))
    {
        registry.AddComponent<Gameplay::LifetimeComponent>(dstEntity, *lifetime);
    }
    if (const auto* gameplayTags = registry.TryGetComponent<Gameplay::GameplayTagSetComponent>(srcEntity))
    {
        registry.AddComponent<Gameplay::GameplayTagSetComponent>(dstEntity, *gameplayTags);
    }
    if (const auto* ability = registry.TryGetComponent<Gameplay::AbilityComponent>(srcEntity))
    {
        registry.AddComponent<Gameplay::AbilityComponent>(dstEntity, *ability);
    }
    if (const auto* script = registry.TryGetComponent<Gameplay::ScriptComponent>(srcEntity))
    {
        Gameplay::ScriptComponent copy = *script;
        copy.chunkRef = Gameplay::ScriptComponent::kLuaNoRef;
        copy.onCreateRef = Gameplay::ScriptComponent::kLuaNoRef;
        copy.onUpdateRef = Gameplay::ScriptComponent::kLuaNoRef;
        copy.onEventRef = Gameplay::ScriptComponent::kLuaNoRef;
        copy.stateRef = Gameplay::ScriptComponent::kLuaNoRef;
        copy.loaded = false;
        copy.createdCalled = false;
        copy.lastWriteTimeToken = 0;
        registry.AddComponent<Gameplay::ScriptComponent>(dstEntity, copy);
    }

    return dstEntity;
}

[[nodiscard]] bool TryResolveMaterialFromAsset(
    const Asset::AssetDatabase* assetDatabase,
    const char* projectRoot,
    Asset::AssetID materialAssetId,
    Scene::MaterialComponent& outMaterial)
{
    if (assetDatabase == nullptr || projectRoot == nullptr || projectRoot[0] == '\0' || !materialAssetId.IsValid())
    {
        return false;
    }

    char materialPath[1024] = {};
    if (!ResolveMaterialSourcePath(
            assetDatabase,
            projectRoot,
            materialAssetId,
            materialPath,
            sizeof(materialPath)))
    {
        return false;
    }

    if (!LoadMaterialFromGmat(materialPath, outMaterial))
    {
        return false;
    }

    static_cast<void>(ResolveMaterialTextureAssetsFromGmat(
        materialPath,
        assetDatabase,
        projectRoot,
        outMaterial));
    return true;
}
} // anonymous namespace
u32 EditorApp::ResolveMaterialTextureIndex(const Scene::MaterialComponent& material,
                                           Render::Renderer& renderer)
{
    if (!material.albedoTextureAssetId.IsValid())
    {
        return material.textureIndex;
    }

    const u64 textureKey = BuildAssetKey(material.albedoTextureAssetId);
    const auto cached = m_textureSlotCache.find(textureKey);
    if (cached != m_textureSlotCache.end())
    {
        return cached->second;
    }

    auto trySourceFallback = [&]() -> u32
    {
        u32 fallbackTextureIndex = 0;
        if (m_assetDatabase != nullptr
            && !m_ProjectRoot.empty()
            && TryRegisterTextureFromSourceAsset(
                m_assetDatabase,
                m_cachedProjectRootStr.c_str(),
                material.albedoTextureAssetId,
                renderer,
                fallbackTextureIndex))
        {
            m_textureSlotCache.emplace(textureKey, fallbackTextureIndex);
            return fallbackTextureIndex;
        }
        return material.textureIndex;
    };

    if (m_assetManager == nullptr || m_ctx == nullptr || m_ctx->assetRegistry == nullptr)
    {
        return trySourceFallback();
    }

    const Asset::AssetHandle<EditorRuntimeTextureAssetTag> textureHandle =
        m_assetManager->GetAsset<EditorRuntimeTextureAssetTag>(material.albedoTextureAssetId);
    if (!textureHandle.IsValid())
    {
        return trySourceFallback();
    }

    const auto stateResult = m_ctx->assetRegistry->GetState(textureHandle.ToBase());
    if (!stateResult.IsOk() || stateResult.Value() != Asset::AssetLoadState::Loaded)
    {
        return trySourceFallback();
    }

    const auto docResult = Asset::ParseGenaFromRegistry(*m_ctx->assetRegistry, textureHandle.ToBase());
    if (docResult.IsError())
    {
        return trySourceFallback();
    }

    const auto texResult = Asset::ParseGenaTexture(docResult.Value());
    if (texResult.IsError())
    {
        return trySourceFallback();
    }

    const Asset::GenaTextureView tex = texResult.Value();
    u32 textureIndex = 0;
    if (!renderer.RegisterRuntimeTextureRgba8(tex.pixelData, tex.width, tex.height, textureIndex))
    {
        return trySourceFallback();
    }

    m_textureSlotCache.emplace(textureKey, textureIndex);
    return textureIndex;
}

u32 EditorApp::ResolveEmissiveTextureIndex(const Scene::MaterialComponent& material,
                                           Render::Renderer& renderer)
{
    if (!material.emissiveTextureAssetId.IsValid())
    {
        return Genesis::kInvalidIndex;
    }

    const u64 textureKey = BuildAssetKey(material.emissiveTextureAssetId);
    const auto cached = m_textureSlotCache.find(textureKey);
    if (cached != m_textureSlotCache.end())
    {
        return cached->second;
    }

    auto trySourceFallback = [&]() -> u32
    {
        u32 fallbackTextureIndex = 0;
        if (m_assetDatabase != nullptr
            && !m_ProjectRoot.empty()
            && TryRegisterTextureFromSourceAsset(
                m_assetDatabase,
                m_cachedProjectRootStr.c_str(),
                material.emissiveTextureAssetId,
                renderer,
                fallbackTextureIndex))
        {
            m_textureSlotCache.emplace(textureKey, fallbackTextureIndex);
            return fallbackTextureIndex;
        }
        return Genesis::kInvalidIndex;
    };

    if (m_assetManager == nullptr || m_ctx == nullptr || m_ctx->assetRegistry == nullptr)
    {
        return trySourceFallback();
    }

    const Asset::AssetHandle<EditorRuntimeTextureAssetTag> textureHandle =
        m_assetManager->GetAsset<EditorRuntimeTextureAssetTag>(material.emissiveTextureAssetId);
    if (!textureHandle.IsValid())
    {
        return trySourceFallback();
    }

    const auto stateResult = m_ctx->assetRegistry->GetState(textureHandle.ToBase());
    if (!stateResult.IsOk() || stateResult.Value() != Asset::AssetLoadState::Loaded)
    {
        return trySourceFallback();
    }

    const auto docResult = Asset::ParseGenaFromRegistry(*m_ctx->assetRegistry, textureHandle.ToBase());
    if (docResult.IsError())
    {
        return trySourceFallback();
    }

    const auto texResult = Asset::ParseGenaTexture(docResult.Value());
    if (texResult.IsError())
    {
        return trySourceFallback();
    }

    const Asset::GenaTextureView tex = texResult.Value();
    u32 textureIndex = 0;
    if (!renderer.RegisterRuntimeTextureRgba8(tex.pixelData, tex.width, tex.height, textureIndex))
    {
        return trySourceFallback();
    }

    m_textureSlotCache.emplace(textureKey, textureIndex);
    return textureIndex;
}

// ── Initialize / Shutdown ───────────────────────────────────────────────────

bool EditorApp::Initialize(Runtime::EngineConfig& config)
{
    GEN_ASSERT(!m_initialized, "EditorApp: already initialized");

    config.windowTitle = "Genesis Editor";
    config.enableImGui = true;

    m_modules = new Runtime::ModuleManager();
    Runtime::EngineContext ctx = m_modules->Initialize(config);

    m_ctx = new Runtime::EngineContext(ctx);
    m_editorRegistry = m_ctx->registry;

    GEN_LOG_INFO(kLogCategory, "[EditorApp] Engine modules initialized");

    // Register ECS systems.
    Physics::PhysicsSystem* physicsSystem = new Physics::PhysicsSystem();
    physicsSystem->Initialize();

    Scene::TransformSystem* transformSystem = new Scene::TransformSystem();
    transformSystem->Initialize();

    Scene::AnimationSystem* animationSystem = new Scene::AnimationSystem();
    animationSystem->Initialize();
    m_animationSystem = animationSystem;

    Runtime::RenderPrepSystem* renderPrepSystem = new Runtime::RenderPrepSystem();
    renderPrepSystem->Initialize();
    m_ctx->renderPrepSystem = renderPrepSystem;

    m_ctx->scheduler->RegisterSystem(physicsSystem);
    m_ctx->scheduler->RegisterSystem(transformSystem);
    m_ctx->scheduler->RegisterSystem(animationSystem);
    m_ctx->scheduler->RegisterSystem(renderPrepSystem);
    m_ctx->scheduler->RegisterSystem(m_ctx->cameraSystem);
    m_ctx->scheduler->Build();

    m_characterControllerSystem = new Physics::CharacterControllerSystem();
    m_abilitySystem = new Gameplay::AbilitySystem();
    m_luaScriptSystem = new Runtime::LuaScriptSystem();

    // Offscreen viewport for editor scene rendering.
    u32 fbW = m_ctx->platform->GetWindow().FramebufferWidth();
    u32 fbH = m_ctx->platform->GetWindow().FramebufferHeight();
    if (fbW > 0 && fbH > 0)
    {
        bool vpOk = m_ctx->renderer->InitializeOffscreenViewport(fbW, fbH);
        if (!vpOk)
        {
            GEN_LOG_WARN(kLogCategory, "[EditorApp] Offscreen viewport init failed");
        }
    }

    const EditorAssets::WireCubeMeshData wireCubeMesh = EditorAssets::WireCubeMesh();
    if (!m_ctx->renderer->InitializeEditorWireCubeMesh(Render::EditorWireCubeMeshDesc{
            .vertices = wireCubeMesh.vertices,
            .indices = wireCubeMesh.indices,
        }))
    {
        GEN_LOG_WARN(kLogCategory, "[EditorApp] Failed to initialize editor wire cube mesh");
    }

    const EditorAssets::WireMeshData wireSphereMesh = EditorAssets::WireSphereMesh();
    if (!m_ctx->renderer->InitializeEditorWireMesh(
            Render::EditorWirePrimitive::Sphere,
            Render::EditorWireMeshDesc{
                .vertices = wireSphereMesh.vertices,
                .indices = wireSphereMesh.indices,
            }))
    {
        GEN_LOG_WARN(kLogCategory, "[EditorApp] Failed to initialize editor wire sphere mesh");
    }

    const EditorAssets::WireMeshData wireCapsuleMesh = EditorAssets::WireCapsuleMesh();
    if (!m_ctx->renderer->InitializeEditorWireMesh(
            Render::EditorWirePrimitive::Capsule,
            Render::EditorWireMeshDesc{
                .vertices = wireCapsuleMesh.vertices,
                .indices = wireCapsuleMesh.indices,
            }))
    {
        GEN_LOG_WARN(kLogCategory, "[EditorApp] Failed to initialize editor wire capsule mesh");
    }

    const EditorAssets::WireMeshData wireCylinderMesh = EditorAssets::WireCylinderMesh();
    if (!m_ctx->renderer->InitializeEditorWireMesh(
            Render::EditorWirePrimitive::Cylinder,
            Render::EditorWireMeshDesc{
                .vertices = wireCylinderMesh.vertices,
                .indices = wireCylinderMesh.indices,
            }))
    {
        GEN_LOG_WARN(kLogCategory, "[EditorApp] Failed to initialize editor wire cylinder mesh");
    }

    // Editor camera.
    m_camera.Initialize(*m_ctx);
    GEN_LOG_INFO(kLogCategory, "[EditorApp] Editor camera initialized");

    m_ProjectRoot = ResolveProjectRoot();
    m_cachedProjectRootStr = m_ProjectRoot.string();
    m_ProjectAssetsRoot = m_ProjectRoot / kProjectAssetsFolderName;
    m_PanelLayoutPath = m_ProjectRoot / kPanelLayoutFileName;
    m_RecentScenesPath = m_ProjectRoot / kRecentScenesFileName;
    m_EditorSettingsPath = m_ProjectRoot / kEditorSettingsFileName;

    const std::string projectRootPath = m_ProjectRoot.string();
    const std::string projectAssetsRootPath = m_ProjectAssetsRoot.string();

    GEN_LOG_INFO(kLogCategory, "[EditorApp] Project root: %s", projectRootPath.c_str());
    GEN_LOG_INFO(kLogCategory, "[EditorApp] Project assets root: %s", projectAssetsRootPath.c_str());

    // Ensure dedicated project asset folder exists.
    std::error_code createEc;
    static_cast<void>(std::filesystem::create_directories(m_ProjectAssetsRoot, createEc));
    if (createEc)
    {
        GEN_LOG_WARN(kLogCategory,
                     "[EditorApp] Failed to create project assets directory: %s",
                     projectAssetsRootPath.c_str());
    }

    // ── File watcher for asset hot-reload ────────────────────────────────
    m_fileWatcher = new Platform::FileWatcher(m_ctx->systemAllocator);
    if (m_fileWatcher->Initialize(StringView(projectAssetsRootPath.c_str())))
    {
        m_ctx->fileWatcher = m_fileWatcher;
        GEN_LOG_INFO(kLogCategory, "[EditorApp] File watcher initialized");
    }
    else
    {
        GEN_LOG_WARN(kLogCategory, "[EditorApp] File watcher init failed");
    }

    // Asset database (source -> Library/ mapping)
    m_assetDatabase = new Asset::AssetDatabase(m_ctx->systemAllocator);
    m_assetDatabase->Initialize();
    m_assetDatabase->ScanDirectory(StringView(projectAssetsRootPath.c_str()));
    m_ctx->assetDatabase = m_assetDatabase;
    GEN_LOG_INFO(kLogCategory, "[EditorApp] Asset database initialized (%u descriptors)",
                 m_assetDatabase->GetDescriptorCount());

    // Asset importer for auto-reimport
    if (m_ctx->assetRegistry != nullptr && m_ctx->assetLoader != nullptr)
    {
        m_assetImporter = new Asset::AssetImporter(
            m_ctx->systemAllocator,
            m_assetDatabase,
            m_ctx->assetRegistry,
            m_ctx->assetLoader);
        const std::string importerPath = (m_ProjectRoot / kImporterRelativePath).string();
        m_assetImporter->SetProjectRoot(StringView(projectRootPath.c_str()));
        m_assetImporter->SetImporterPath(StringView(importerPath.c_str()));
        m_ctx->assetImporter = m_assetImporter;
        GEN_LOG_INFO(kLogCategory, "[EditorApp] Asset importer initialized");
    }

    // Runtime asset manager: watcher + database scan + NeedsReimport checks.
    m_assetManager = new Runtime::AssetManager(m_ctx->systemAllocator);
    m_assetManager->Initialize(
        StringView(projectRootPath.c_str()),
        StringView(projectAssetsRootPath.c_str()),
        m_assetDatabase,
        m_ctx->assetRegistry,
        m_ctx->assetLoader,
        m_assetImporter,
        m_fileWatcher);

    // ── Asset browser panel ──────────────────────────────────────────────
    m_assetBrowserPanel.Initialize(StringView(projectAssetsRootPath.c_str()), m_assetDatabase);

    // Preferences (apply default theme).
    m_preferences.ApplyTheme();
    LoadEditorSettings();

    if (config.startupScenePath != nullptr && config.startupScenePath[0] != '\0')
    {
        m_currentScenePath = config.startupScenePath;
        NormalizeSlashes(m_currentScenePath);
        static_cast<void>(LoadSceneCameraStateFromPath(m_currentScenePath.c_str()));
    }
    else
    {
        m_currentScenePath.clear();
    }

    m_defaultSceneCameraState = CaptureEditorCameraState();
    m_hasDefaultSceneCameraState = true;

    BuildDefaultRuntimeActionMap();

    // Panel visibility preferences.
    LoadPanelLayoutPreferences();
    LoadRecentScenes();

    m_quitRequested = false;
    m_initialized   = true;
    m_frameCount    = 0;
    m_lastFbWidth   = fbW;
    m_lastFbHeight  = fbH;

    GEN_LOG_INFO(kLogCategory, "[EditorApp] Initialized successfully");
    return true;
}

void EditorApp::Shutdown()
{
    if (!m_initialized)
    {
        return;
    }

    GEN_LOG_INFO(kLogCategory, "[EditorApp] Shutting down...");

    SavePanelLayoutPreferences();
    SaveRecentScenes();
    SaveEditorSettings();

    EndRuntimePlaySession();

    if (m_characterControllerSystem != nullptr)
    {
        delete m_characterControllerSystem;
        m_characterControllerSystem = nullptr;
    }
    if (m_abilitySystem != nullptr)
    {
        delete m_abilitySystem;
        m_abilitySystem = nullptr;
    }
    if (m_luaScriptSystem != nullptr)
    {
        delete m_luaScriptSystem;
        m_luaScriptSystem = nullptr;
    }
    m_animationSystem = nullptr;

    // ── Clean up asset hot-reload systems ────────────────────────────────
    if (m_assetManager != nullptr)
    {
        m_assetManager->Shutdown();
        delete m_assetManager;
        m_assetManager = nullptr;
    }

    if (m_assetImporter != nullptr)
    {
        if (m_ctx != nullptr)
        {
            m_ctx->assetImporter = nullptr;
        }
        delete m_assetImporter;
        m_assetImporter = nullptr;
    }

    if (m_assetDatabase != nullptr)
    {
        if (m_ctx != nullptr)
        {
            m_ctx->assetDatabase = nullptr;
        }
        m_assetDatabase->Shutdown();
        delete m_assetDatabase;
        m_assetDatabase = nullptr;
    }

    if (m_fileWatcher != nullptr)
    {
        m_fileWatcher->Shutdown();
        if (m_ctx != nullptr)
        {
            m_ctx->fileWatcher = nullptr;
        }
        delete m_fileWatcher;
        m_fileWatcher = nullptr;
    }

    m_camera.Shutdown();

    if (m_ctx != nullptr && m_ctx->renderer != nullptr)
    {
        m_ctx->renderer->ShutdownOffscreenViewport();
    }

    if (m_modules != nullptr)
    {
        m_modules->Shutdown();
        delete m_modules;
        m_modules = nullptr;
    }

    delete m_ctx;
    m_ctx = nullptr;

    m_textureSlotCache.clear();
    m_materialAssetCache.clear();
    m_importedSlotMaterialCache.clear();
    s_meshViewCache.clear();
    ViewportPanel::ClearMeshViewCache();

    m_initialized = false;
    GEN_LOG_INFO(kLogCategory, "[EditorApp] Shutdown complete");
}

void EditorApp::LoadPanelLayoutPreferences()
{
    std::FILE* file = nullptr;
    const std::string path = m_PanelLayoutPath.string();
    fopen_s(&file, path.c_str(), "rb");
    if (file == nullptr)
    {
        return;
    }

    char line[128]{};
    while (std::fgets(line, static_cast<int>(sizeof(line)), file) != nullptr)
    {
        char key[64]{};
        int value = 0;
        if (std::sscanf(line, "%63[^=]=%d", key, &value) != 2)
        {
            continue;
        }

        const bool enabled = (value != 0);
        if (std::strcmp(key, "Hierarchy") == 0)                 { m_showHierarchyPanel = enabled; }
        else if (std::strcmp(key, "Inspector") == 0)            { m_showInspectorPanel = enabled; }
        else if (std::strcmp(key, "Viewport") == 0)             { m_showViewportPanel = enabled; }
        else if (std::strcmp(key, "Console") == 0)              { m_showConsolePanel = enabled; }
        else if (std::strcmp(key, "AssetBrowser") == 0)         { m_showAssetBrowserPanel = enabled; }
        else if (std::strcmp(key, "MaterialEditor") == 0)       { m_showMaterialEditorPanel = enabled; }
        else if (std::strcmp(key, "RenderSettings") == 0)       { m_showRenderSettingsPanel = enabled; }
        else if (std::strcmp(key, "PostProcessSettings") == 0)  { m_showPostProcessSettingsPanel = enabled; }
        else if (std::strcmp(key, "ImportSettings") == 0)       { m_showImportSettingsPanel = enabled; }
        else if (std::strcmp(key, "Profiler") == 0)             { m_showProfilerPanel = enabled; }
    }

    std::fclose(file);
}

void EditorApp::SavePanelLayoutPreferences() const
{
    std::FILE* file = nullptr;
    const std::string path = m_PanelLayoutPath.string();
    fopen_s(&file, path.c_str(), "wb");
    if (file == nullptr)
    {
        return;
    }

    std::fprintf(file, "Hierarchy=%d\n", m_showHierarchyPanel ? 1 : 0);
    std::fprintf(file, "Inspector=%d\n", m_showInspectorPanel ? 1 : 0);
    std::fprintf(file, "Viewport=%d\n", m_showViewportPanel ? 1 : 0);
    std::fprintf(file, "Console=%d\n", m_showConsolePanel ? 1 : 0);
    std::fprintf(file, "AssetBrowser=%d\n", m_showAssetBrowserPanel ? 1 : 0);
    std::fprintf(file, "MaterialEditor=%d\n", m_showMaterialEditorPanel ? 1 : 0);
    std::fprintf(file, "RenderSettings=%d\n", m_showRenderSettingsPanel ? 1 : 0);
    std::fprintf(file, "PostProcessSettings=%d\n", m_showPostProcessSettingsPanel ? 1 : 0);
    std::fprintf(file, "ImportSettings=%d\n", m_showImportSettingsPanel ? 1 : 0);
    std::fprintf(file, "Profiler=%d\n", m_showProfilerPanel ? 1 : 0);

    std::fclose(file);
}

void EditorApp::LoadEditorSettings()
{
    std::FILE* file = nullptr;
    const std::string path = m_EditorSettingsPath.string();
    fopen_s(&file, path.c_str(), "rb");
    if (file == nullptr)
    {
        return;
    }

    Scene::RenderSettingsComponent loadedRenderSettings{};
    Scene::PostProcessSettingsComponent loadedPostProcess{};
    bool hasRenderSettings = false;
    bool hasPostProcessSettings = false;

    char line[256]{};
    while (std::fgets(line, static_cast<int>(sizeof(line)), file) != nullptr)
    {
        char key[96]{};
        int intValue = 0;
        float floatValue = 0.0f;

        char trailingNonWhitespace = '\0';
        const int intParseCount =
            std::sscanf(line, "%95[^=]=%d %c", key, &intValue, &trailingNonWhitespace);
        if (intParseCount == 2)
        {
            const bool enabled = (intValue != 0);

            if (std::strcmp(key, "Theme") == 0)
            {
                if (intValue >= 0 && intValue <= 2)
                {
                    m_preferences.theme = static_cast<EditorTheme>(intValue);
                }
            }
            else if (std::strcmp(key, "ShowGrid") == 0) { m_preferences.showGrid = enabled; }
            else if (std::strcmp(key, "ShowFps") == 0) { m_preferences.showFps = enabled; }
            else if (std::strcmp(key, "ShowUncappedFps") == 0) { m_preferences.showUncappedFps = enabled; }
            else if (std::strcmp(key, "ShowStats") == 0) { m_preferences.showStats = enabled; }
            else if (std::strcmp(key, "VSyncEnabled") == 0) { m_preferences.vsyncEnabled = enabled; }
            else if (std::strcmp(key, "SelectionVisualMode") == 0)
            {
                if (intValue >= 0 && intValue <= 1)
                {
                    m_preferences.selectionVisualMode = static_cast<SelectionVisualMode>(intValue);
                }
            }
            else if (std::strcmp(key, "ShowColliderOutlines") == 0) { m_preferences.showColliderOutlines = enabled; }
            else if (std::strcmp(key, "ColliderOutlinesOnlySelected") == 0) { m_preferences.colliderOutlinesOnlySelected = enabled; }
            else if (std::strcmp(key, "Render.EnableFrustumCulling") == 0)
            {
                loadedRenderSettings.enableFrustumCulling = enabled;
                hasRenderSettings = true;
            }
            else if (std::strcmp(key, "Render.EnableOcclusionCulling") == 0)
            {
                loadedRenderSettings.enableOcclusionCulling = enabled;
                hasRenderSettings = true;
            }
            else if (std::strcmp(key, "Render.EnableWind") == 0)
            {
                loadedRenderSettings.enableWind = enabled;
                hasRenderSettings = true;
            }
            else if (std::strcmp(key, "Render.FreezeWindTime") == 0)
            {
                loadedRenderSettings.freezeWindTime = enabled;
                hasRenderSettings = true;
            }
            else if (std::strcmp(key, "Post.EnableSSAO") == 0)
            {
                loadedPostProcess.enableSSAO = enabled;
                hasPostProcessSettings = true;
            }
            else if (std::strcmp(key, "Post.EnableFXAA") == 0)
            {
                loadedPostProcess.antiAliasingMode = enabled
                    ? Scene::AntiAliasingMode::FXAA
                    : Scene::AntiAliasingMode::None;
                hasPostProcessSettings = true;
            }
            else if (std::strcmp(key, "Post.AntiAliasingMode") == 0)
            {
                if (intValue >= static_cast<int>(Scene::AntiAliasingMode::None)
                    && intValue <= static_cast<int>(Scene::AntiAliasingMode::MSAA8x))
                {
                    if (intValue == 5 || intValue == 6)
                    {
                        loadedPostProcess.antiAliasingMode = Scene::AntiAliasingMode::SMAA;
                    }
                    else
                    {
                        loadedPostProcess.antiAliasingMode = static_cast<Scene::AntiAliasingMode>(intValue);
                    }
                }
                hasPostProcessSettings = true;
            }
            else if (std::strcmp(key, "Post.EnableFog") == 0)
            {
                loadedPostProcess.enableFog = enabled;
                hasPostProcessSettings = true;
            }
            else if (std::strcmp(key, "Post.EnableExposure") == 0)
            {
                loadedPostProcess.enableExposure = enabled;
                hasPostProcessSettings = true;
            }
            else if (std::strcmp(key, "Post.AutoExposure") == 0)
            {
                loadedPostProcess.autoExposure = enabled;
                hasPostProcessSettings = true;
            }
            else if (std::strcmp(key, "Post.EnableToneMapping") == 0)
            {
                loadedPostProcess.enableToneMapping = enabled;
                hasPostProcessSettings = true;
            }
            else if (std::strcmp(key, "Post.EnableBloom") == 0)
            {
                loadedPostProcess.enableBloom = enabled;
                hasPostProcessSettings = true;
            }
            else if (std::strcmp(key, "Post.EnableGammaCorrection") == 0)
            {
                loadedPostProcess.enableGammaCorrection = enabled;
                hasPostProcessSettings = true;
            }
            else if (std::strcmp(key, "Post.EnableColorGrading") == 0)
            {
                loadedPostProcess.enableColorGrading = enabled;
                hasPostProcessSettings = true;
            }

            continue;
        }

        if (std::sscanf(line, "%95[^=]=%f", key, &floatValue) == 2)
        {
            if (std::strcmp(key, "CameraSpeed") == 0)
            {
                m_preferences.cameraSpeed = floatValue;
            }
            else if (std::strcmp(key, "CameraSensitivity") == 0)
            {
                m_preferences.cameraSensitivity = floatValue;
            }
            else if (std::strcmp(key, "GridSize") == 0)
            {
                m_preferences.gridSize = floatValue;
            }
            else if (std::strcmp(key, "GridSpacing") == 0)
            {
                m_preferences.gridSpacing = floatValue;
            }
            else if (std::strcmp(key, "GridColorR") == 0)
            {
                m_preferences.gridColor.x = floatValue;
            }
            else if (std::strcmp(key, "GridColorG") == 0)
            {
                m_preferences.gridColor.y = floatValue;
            }
            else if (std::strcmp(key, "GridColorB") == 0)
            {
                m_preferences.gridColor.z = floatValue;
            }
            else if (std::strcmp(key, "SelectionColorR") == 0)
            {
                m_preferences.selectionColor.x = floatValue;
            }
            else if (std::strcmp(key, "SelectionColorG") == 0)
            {
                m_preferences.selectionColor.y = floatValue;
            }
            else if (std::strcmp(key, "SelectionColorB") == 0)
            {
                m_preferences.selectionColor.z = floatValue;
            }
            else if (std::strcmp(key, "SelectionLineThickness") == 0)
            {
                m_preferences.selectionLineThickness = floatValue;
            }
            else if (std::strcmp(key, "SelectionOutlinePadding") == 0)
            {
                m_preferences.selectionOutlinePadding = floatValue;
            }
            else if (std::strcmp(key, "ColliderOutlineColorR") == 0)
            {
                m_preferences.colliderOutlineColor.x = floatValue;
            }
            else if (std::strcmp(key, "ColliderOutlineColorG") == 0)
            {
                m_preferences.colliderOutlineColor.y = floatValue;
            }
            else if (std::strcmp(key, "ColliderOutlineColorB") == 0)
            {
                m_preferences.colliderOutlineColor.z = floatValue;
            }
            else if (std::strcmp(key, "Render.WindSpeed") == 0)
            {
                loadedRenderSettings.windSpeed = floatValue;
                hasRenderSettings = true;
            }
            else if (std::strcmp(key, "Render.WindStrength") == 0)
            {
                loadedRenderSettings.windStrength = floatValue;
                hasRenderSettings = true;
            }
            else if (std::strcmp(key, "Render.WindDirectionX") == 0)
            {
                loadedRenderSettings.windDirection.x = floatValue;
                hasRenderSettings = true;
            }
            else if (std::strcmp(key, "Render.WindDirectionY") == 0)
            {
                loadedRenderSettings.windDirection.y = floatValue;
                hasRenderSettings = true;
            }
            else if (std::strcmp(key, "Post.SSAORadius") == 0)
            {
                loadedPostProcess.ssaoRadius = floatValue;
                hasPostProcessSettings = true;
            }
            else if (std::strcmp(key, "Post.SSAOBias") == 0)
            {
                loadedPostProcess.ssaoBias = floatValue;
                hasPostProcessSettings = true;
            }
            else if (std::strcmp(key, "Post.SSAOIntensity") == 0)
            {
                loadedPostProcess.ssaoIntensity = floatValue;
                hasPostProcessSettings = true;
            }
            else if (std::strcmp(key, "Post.FogColorR") == 0)
            {
                loadedPostProcess.fogColor.x = floatValue;
                hasPostProcessSettings = true;
            }
            else if (std::strcmp(key, "Post.FogColorG") == 0)
            {
                loadedPostProcess.fogColor.y = floatValue;
                hasPostProcessSettings = true;
            }
            else if (std::strcmp(key, "Post.FogColorB") == 0)
            {
                loadedPostProcess.fogColor.z = floatValue;
                hasPostProcessSettings = true;
            }
            else if (std::strcmp(key, "Post.FogDensity") == 0)
            {
                loadedPostProcess.fogDensity = floatValue;
                hasPostProcessSettings = true;
            }
            else if (std::strcmp(key, "Post.Exposure") == 0)
            {
                loadedPostProcess.exposure = floatValue;
                hasPostProcessSettings = true;
            }
            else if (std::strcmp(key, "Post.Gamma") == 0)
            {
                loadedPostProcess.gamma = floatValue;
                hasPostProcessSettings = true;
            }
            else if (std::strcmp(key, "Post.BloomThreshold") == 0)
            {
                loadedPostProcess.bloomThreshold = floatValue;
                hasPostProcessSettings = true;
            }
            else if (std::strcmp(key, "Post.BloomIntensity") == 0)
            {
                loadedPostProcess.bloomIntensity = floatValue;
                hasPostProcessSettings = true;
            }
            else if (std::strcmp(key, "Post.Saturation") == 0)
            {
                loadedPostProcess.saturation = floatValue;
                hasPostProcessSettings = true;
            }
            else if (std::strcmp(key, "Post.FXAAEdgeThreshold") == 0)
            {
                loadedPostProcess.fxaaEdgeThreshold = floatValue;
                hasPostProcessSettings = true;
            }
            else if (std::strcmp(key, "Post.FXAASubpixelBlend") == 0)
            {
                loadedPostProcess.fxaaSubpixelBlend = floatValue;
                hasPostProcessSettings = true;
            }
            else if (std::strcmp(key, "Post.SMAAEdgeThreshold") == 0)
            {
                loadedPostProcess.smaaEdgeThreshold = floatValue;
                hasPostProcessSettings = true;
            }
            else if (std::strcmp(key, "Post.SMAAMaxSearchSteps") == 0)
            {
                loadedPostProcess.smaaMaxSearchSteps = floatValue;
                hasPostProcessSettings = true;
            }
            else if (std::strcmp(key, "Post.SMAACornerRounding") == 0)
            {
                loadedPostProcess.smaaCornerRounding = floatValue;
                hasPostProcessSettings = true;
            }
            else if (std::strcmp(key, "Post.TAABaseBlend") == 0)
            {
                loadedPostProcess.taaBaseBlend = floatValue;
                hasPostProcessSettings = true;
            }
            else if (std::strcmp(key, "Post.TAAMotionBlend") == 0)
            {
                loadedPostProcess.taaMotionBlend = floatValue;
                hasPostProcessSettings = true;
            }
            else if (std::strcmp(key, "Post.TAADepthRejection") == 0)
            {
                loadedPostProcess.taaDepthRejection = floatValue;
                hasPostProcessSettings = true;
            }
            else if (std::strcmp(key, "Post.TAASharpness") == 0)
            {
                loadedPostProcess.taaSharpness = floatValue;
                hasPostProcessSettings = true;
            }
        }
    }

    std::fclose(file);

    m_preferences.ApplyTheme();

    if (m_ctx != nullptr && m_ctx->renderer != nullptr)
    {
        m_ctx->renderer->SetVSyncEnabled(m_preferences.vsyncEnabled);
    }

    m_camera.SetMoveSpeed(m_preferences.cameraSpeed);
    m_camera.SetLookSensitivity(m_preferences.cameraSensitivity);

    if (m_ctx == nullptr || m_ctx->registry == nullptr)
    {
        return;
    }

    ECS::Registry& registry = *m_ctx->registry;

    if (hasRenderSettings)
    {
        ECS::Entity settingsEntity = FindFirstRenderSettingsEntity(registry);
        if (!settingsEntity.IsValid())
        {
            settingsEntity = registry.CreateEntity();
            registry.AddComponent<Scene::RenderSettingsComponent>(settingsEntity, loadedRenderSettings);
        }
        else
        {
            registry.GetComponent<Scene::RenderSettingsComponent>(settingsEntity) = loadedRenderSettings;
        }
    }

    if (hasPostProcessSettings)
    {
        ECS::Entity settingsEntity = FindFirstPostProcessSettingsEntity(registry);
        if (!settingsEntity.IsValid())
        {
            settingsEntity = registry.CreateEntity();
            registry.AddComponent<Scene::PostProcessSettingsComponent>(settingsEntity, loadedPostProcess);
        }
        else
        {
            registry.GetComponent<Scene::PostProcessSettingsComponent>(settingsEntity) = loadedPostProcess;
        }
    }
}

EditorApp::EditorCameraState EditorApp::CaptureEditorCameraState() const
{
    EditorCameraState state{};
    state.mode = m_camera.GetMode();
    state.position = m_camera.GetCamera().position;
    state.focusPoint = m_camera.GetFocusPoint();
    state.yaw = m_camera.GetYaw();
    state.pitch = m_camera.GetPitch();
    state.orbitDistance = m_camera.GetOrbitDistance();
    return state;
}

void EditorApp::ApplyEditorCameraState(const EditorCameraState& state)
{
    m_camera.SetMode(state.mode);
    m_camera.SetFocusPoint(state.focusPoint);
    m_camera.SetOrbitDistance(state.orbitDistance);
    m_camera.SetYawPitch(state.yaw, state.pitch);

    if (state.mode == CameraMode::Orbit)
    {
        m_camera.FocusOn(state.focusPoint, state.orbitDistance);
    }
    else
    {
        Scene::Camera& camera = m_camera.GetCamera();
        camera.position = state.position;
    }
}

bool EditorApp::SaveSceneCameraStateToPath(const char* scenePath) const
{
    const std::filesystem::path cameraStatePath = BuildSceneCameraStatePath(scenePath);
    if (cameraStatePath.empty())
    {
        return false;
    }

    std::FILE* file = nullptr;
    const std::string path = cameraStatePath.string();
    fopen_s(&file, path.c_str(), "wb");
    if (file == nullptr)
    {
        return false;
    }

    const EditorCameraState state = CaptureEditorCameraState();
    std::fprintf(file, "CameraMode=%d\n", static_cast<int>(state.mode));
    std::fprintf(file, "CameraPosX=%.6f\n", state.position.x);
    std::fprintf(file, "CameraPosY=%.6f\n", state.position.y);
    std::fprintf(file, "CameraPosZ=%.6f\n", state.position.z);
    std::fprintf(file, "CameraYaw=%.6f\n", state.yaw);
    std::fprintf(file, "CameraPitch=%.6f\n", state.pitch);
    std::fprintf(file, "CameraFocusX=%.6f\n", state.focusPoint.x);
    std::fprintf(file, "CameraFocusY=%.6f\n", state.focusPoint.y);
    std::fprintf(file, "CameraFocusZ=%.6f\n", state.focusPoint.z);
    std::fprintf(file, "CameraOrbitDistance=%.6f\n", state.orbitDistance);

    std::fclose(file);
    return true;
}

bool EditorApp::LoadSceneCameraStateFromPath(const char* scenePath)
{
    const std::filesystem::path cameraStatePath = BuildSceneCameraStatePath(scenePath);
    if (cameraStatePath.empty())
    {
        return false;
    }

    std::FILE* file = nullptr;
    const std::string path = cameraStatePath.string();
    fopen_s(&file, path.c_str(), "rb");
    if (file == nullptr)
    {
        return false;
    }

    EditorCameraState loadedState = CaptureEditorCameraState();
    bool hasLoadedMode = false;
    bool hasLoadedPose = false;
    bool hasLoadedFocus = false;
    bool hasLoadedOrbitDistance = false;

    char line[256]{};
    while (std::fgets(line, static_cast<int>(sizeof(line)), file) != nullptr)
    {
        char key[96]{};
        int intValue = 0;
        float floatValue = 0.0f;

        char trailingNonWhitespace = '\0';
        const int intParseCount =
            std::sscanf(line, "%95[^=]=%d %c", key, &intValue, &trailingNonWhitespace);
        if (intParseCount == 2)
        {
            if (std::strcmp(key, "CameraMode") == 0)
            {
                if (intValue >= static_cast<int>(CameraMode::Fly)
                    && intValue <= static_cast<int>(CameraMode::Orbit))
                {
                    loadedState.mode = static_cast<CameraMode>(intValue);
                    hasLoadedMode = true;
                }
            }
            continue;
        }

        if (std::sscanf(line, "%95[^=]=%f", key, &floatValue) == 2)
        {
            if (std::strcmp(key, "CameraPosX") == 0)
            {
                loadedState.position.x = floatValue;
                hasLoadedPose = true;
            }
            else if (std::strcmp(key, "CameraPosY") == 0)
            {
                loadedState.position.y = floatValue;
                hasLoadedPose = true;
            }
            else if (std::strcmp(key, "CameraPosZ") == 0)
            {
                loadedState.position.z = floatValue;
                hasLoadedPose = true;
            }
            else if (std::strcmp(key, "CameraYaw") == 0)
            {
                loadedState.yaw = floatValue;
                hasLoadedPose = true;
            }
            else if (std::strcmp(key, "CameraPitch") == 0)
            {
                loadedState.pitch = floatValue;
                hasLoadedPose = true;
            }
            else if (std::strcmp(key, "CameraFocusX") == 0)
            {
                loadedState.focusPoint.x = floatValue;
                hasLoadedFocus = true;
            }
            else if (std::strcmp(key, "CameraFocusY") == 0)
            {
                loadedState.focusPoint.y = floatValue;
                hasLoadedFocus = true;
            }
            else if (std::strcmp(key, "CameraFocusZ") == 0)
            {
                loadedState.focusPoint.z = floatValue;
                hasLoadedFocus = true;
            }
            else if (std::strcmp(key, "CameraOrbitDistance") == 0)
            {
                loadedState.orbitDistance = floatValue;
                hasLoadedOrbitDistance = true;
            }
        }
    }

    std::fclose(file);

    if (!hasLoadedMode && !hasLoadedPose && !hasLoadedFocus && !hasLoadedOrbitDistance)
    {
        return false;
    }

    if (!hasLoadedMode)
    {
        loadedState.mode = m_camera.GetMode();
    }
    if (!hasLoadedFocus)
    {
        loadedState.focusPoint = m_camera.GetFocusPoint();
    }
    if (!hasLoadedOrbitDistance)
    {
        loadedState.orbitDistance = m_camera.GetOrbitDistance();
    }
    if (!hasLoadedPose)
    {
        loadedState.position = m_camera.GetCamera().position;
        loadedState.yaw = m_camera.GetYaw();
        loadedState.pitch = m_camera.GetPitch();
    }

    ApplyEditorCameraState(loadedState);
    return true;
}

void EditorApp::SaveEditorSettings() const
{
    std::FILE* file = nullptr;
    const std::string path = m_EditorSettingsPath.string();
    fopen_s(&file, path.c_str(), "wb");
    if (file == nullptr)
    {
        return;
    }

    std::fprintf(file, "Theme=%d\n", static_cast<int>(m_preferences.theme));
    std::fprintf(file, "CameraSpeed=%.6f\n", m_preferences.cameraSpeed);
    std::fprintf(file, "CameraSensitivity=%.6f\n", m_preferences.cameraSensitivity);
    std::fprintf(file, "ShowGrid=%d\n", m_preferences.showGrid ? 1 : 0);
    std::fprintf(file, "GridSize=%.6f\n", m_preferences.gridSize);
    std::fprintf(file, "GridSpacing=%.6f\n", m_preferences.gridSpacing);
    std::fprintf(file, "GridColorR=%.6f\n", m_preferences.gridColor.x);
    std::fprintf(file, "GridColorG=%.6f\n", m_preferences.gridColor.y);
    std::fprintf(file, "GridColorB=%.6f\n", m_preferences.gridColor.z);
    std::fprintf(file, "ShowFps=%d\n", m_preferences.showFps ? 1 : 0);
    std::fprintf(file, "ShowUncappedFps=%d\n", m_preferences.showUncappedFps ? 1 : 0);
    std::fprintf(file, "ShowStats=%d\n", m_preferences.showStats ? 1 : 0);
    std::fprintf(file, "VSyncEnabled=%d\n", m_preferences.vsyncEnabled ? 1 : 0);
    std::fprintf(file, "SelectionVisualMode=%d\n", static_cast<int>(m_preferences.selectionVisualMode));
    std::fprintf(file, "SelectionColorR=%.6f\n", m_preferences.selectionColor.x);
    std::fprintf(file, "SelectionColorG=%.6f\n", m_preferences.selectionColor.y);
    std::fprintf(file, "SelectionColorB=%.6f\n", m_preferences.selectionColor.z);
    std::fprintf(file, "SelectionLineThickness=%.6f\n", m_preferences.selectionLineThickness);
    std::fprintf(file, "SelectionOutlinePadding=%.6f\n", m_preferences.selectionOutlinePadding);
    std::fprintf(file, "ShowColliderOutlines=%d\n", m_preferences.showColliderOutlines ? 1 : 0);
    std::fprintf(file, "ColliderOutlinesOnlySelected=%d\n", m_preferences.colliderOutlinesOnlySelected ? 1 : 0);
    std::fprintf(file, "ColliderOutlineColorR=%.6f\n", m_preferences.colliderOutlineColor.x);
    std::fprintf(file, "ColliderOutlineColorG=%.6f\n", m_preferences.colliderOutlineColor.y);
    std::fprintf(file, "ColliderOutlineColorB=%.6f\n", m_preferences.colliderOutlineColor.z);
    if (m_ctx != nullptr && m_ctx->registry != nullptr)
    {
        ECS::Registry& registry = *m_ctx->registry;

        ECS::Entity renderEntity = FindFirstRenderSettingsEntity(registry);
        if (renderEntity.IsValid())
        {
            const Scene::RenderSettingsComponent& settings =
                registry.GetComponent<Scene::RenderSettingsComponent>(renderEntity);
            std::fprintf(file, "Render.EnableFrustumCulling=%d\n", settings.enableFrustumCulling ? 1 : 0);
            std::fprintf(file, "Render.EnableOcclusionCulling=%d\n", settings.enableOcclusionCulling ? 1 : 0);
            std::fprintf(file, "Render.EnableWind=%d\n", settings.enableWind ? 1 : 0);
            std::fprintf(file, "Render.FreezeWindTime=%d\n", settings.freezeWindTime ? 1 : 0);
            std::fprintf(file, "Render.WindSpeed=%.6f\n", settings.windSpeed);
            std::fprintf(file, "Render.WindStrength=%.6f\n", settings.windStrength);
            std::fprintf(file, "Render.WindDirectionX=%.6f\n", settings.windDirection.x);
            std::fprintf(file, "Render.WindDirectionY=%.6f\n", settings.windDirection.y);
        }

        ECS::Entity postEntity = FindFirstPostProcessSettingsEntity(registry);
        if (postEntity.IsValid())
        {
            const Scene::PostProcessSettingsComponent& settings =
                registry.GetComponent<Scene::PostProcessSettingsComponent>(postEntity);
            std::fprintf(file, "Post.AntiAliasingMode=%d\n", static_cast<int>(settings.antiAliasingMode));
            std::fprintf(file, "Post.EnableSSAO=%d\n", settings.enableSSAO ? 1 : 0);
            std::fprintf(file, "Post.SSAORadius=%.6f\n", settings.ssaoRadius);
            std::fprintf(file, "Post.SSAOBias=%.6f\n", settings.ssaoBias);
            std::fprintf(file, "Post.SSAOIntensity=%.6f\n", settings.ssaoIntensity);
            std::fprintf(file, "Post.EnableFog=%d\n", settings.enableFog ? 1 : 0);
            std::fprintf(file, "Post.FogColorR=%.6f\n", settings.fogColor.x);
            std::fprintf(file, "Post.FogColorG=%.6f\n", settings.fogColor.y);
            std::fprintf(file, "Post.FogColorB=%.6f\n", settings.fogColor.z);
            std::fprintf(file, "Post.FogDensity=%.6f\n", settings.fogDensity);
            std::fprintf(file, "Post.EnableExposure=%d\n", settings.enableExposure ? 1 : 0);
            std::fprintf(file, "Post.AutoExposure=%d\n", settings.autoExposure ? 1 : 0);
            std::fprintf(file, "Post.Exposure=%.6f\n", settings.exposure);
            std::fprintf(file, "Post.EnableToneMapping=%d\n", settings.enableToneMapping ? 1 : 0);
            std::fprintf(file, "Post.EnableBloom=%d\n", settings.enableBloom ? 1 : 0);
            std::fprintf(file, "Post.BloomThreshold=%.6f\n", settings.bloomThreshold);
            std::fprintf(file, "Post.BloomIntensity=%.6f\n", settings.bloomIntensity);
            std::fprintf(file, "Post.EnableGammaCorrection=%d\n", settings.enableGammaCorrection ? 1 : 0);
            std::fprintf(file, "Post.Gamma=%.6f\n", settings.gamma);
            std::fprintf(file, "Post.EnableColorGrading=%d\n", settings.enableColorGrading ? 1 : 0);
            std::fprintf(file, "Post.Saturation=%.6f\n", settings.saturation);
            std::fprintf(file, "Post.FXAAEdgeThreshold=%.6f\n", settings.fxaaEdgeThreshold);
            std::fprintf(file, "Post.FXAASubpixelBlend=%.6f\n", settings.fxaaSubpixelBlend);
            std::fprintf(file, "Post.SMAAEdgeThreshold=%.6f\n", settings.smaaEdgeThreshold);
            std::fprintf(file, "Post.SMAAMaxSearchSteps=%.6f\n", settings.smaaMaxSearchSteps);
            std::fprintf(file, "Post.SMAACornerRounding=%.6f\n", settings.smaaCornerRounding);
            std::fprintf(file, "Post.TAABaseBlend=%.6f\n", settings.taaBaseBlend);
            std::fprintf(file, "Post.TAAMotionBlend=%.6f\n", settings.taaMotionBlend);
            std::fprintf(file, "Post.TAADepthRejection=%.6f\n", settings.taaDepthRejection);
            std::fprintf(file, "Post.TAASharpness=%.6f\n", settings.taaSharpness);
        }
    }

    std::fclose(file);
}

// ── Main Loop ───────────────────────────────────────────────────────────────

void EditorApp::Run()
{
    GEN_ASSERT(m_initialized, "EditorApp: not initialized");

    GEN_LOG_INFO(kLogCategory, "[EditorApp] Entering editor loop");

    while (!m_quitRequested)
    {
        RunFrame();
    }

    GEN_LOG_INFO(kLogCategory, "[EditorApp] Exited after %llu frames", m_frameCount);
}

void EditorApp::RunFrame()
{
    GEN_ASSERT(m_ctx != nullptr, "EditorApp: context is null");
    CPU_SCOPED_TIMER("Editor Main Loop");

    Runtime::EngineContext& ctx = *m_ctx;
    Platform::Platform& platform = *ctx.platform;
    Render::Renderer& renderer   = *ctx.renderer;

    // ── Frame begin ─────────────────────────────────────────────────────
    platform.BeginFrame();
    m_gameplayWorld.SyncInput(&ctx.GetInput());

    if (ctx.frameAllocator)
    {
        ctx.frameAllocator->Swap();
    }

    if (ctx.jobSystem)
    {
        ctx.jobSystem->ResetPool();
    }

    if (ctx.assetLoader)
    {
        static_cast<void>(ctx.assetLoader->PumpCompleted());
    }

    if (m_assetManager != nullptr)
    {
        static_cast<void>(m_assetManager->Update());
    }

    // ── Asset importer: process completed reimports ─────────────────────
    if (m_assetImporter != nullptr)
    {
        const u32 completedReimports = m_assetImporter->PumpCompleted();
        if (completedReimports > 0)
        {
            m_textureSlotCache.clear();
            m_materialAssetCache.clear();
            m_importedSlotMaterialCache.clear();
            s_meshViewCache.clear();
            ViewportPanel::ClearMeshViewCache();
        }
    }

    // ── Quit check ──────────────────────────────────────────────────────
    if (platform.GetWindow().ShouldClose())
    {
        m_quitRequested = true;
        return;
    }

    // ── Delta time ──────────────────────────────────────────────────────
    const f64 dt  = platform.GetTimer().DeltaTime();
    const f32 dtF = static_cast<f32>(dt);

    // ── Transform updates in edit mode ──────────────────────────────────
    // In edit mode, manually update transforms to reflect inspector changes.
    // We can't run the full scheduler, so we replicate TransformSystem logic
    // for dirty transforms only.
    if (m_state.mode == EditorMode::Edit && ctx.registry != nullptr)
    {
        ECS::Query<ECS::Write<Scene::TransformComponent>> transformQuery(*ctx.registry);
        transformQuery.ForEach([](Scene::TransformComponent& transform)
        {
            if (transform.dirty)
            {
                transform.localMatrix = Mat4x4::TRS(
                    transform.localPosition,
                    transform.localRotation,
                    transform.localScale);
                transform.worldMatrix = transform.localMatrix;
                transform.dirty = false;
            }
        });

        if (m_animationSystem != nullptr && ctx.systemAllocator != nullptr)
        {
            ECS::CommandBuffer commandBuffer(ctx.systemAllocator, 1024);
            m_animationSystem->Update(dtF, *ctx.registry, commandBuffer);
            if (!commandBuffer.IsEmpty())
            {
                commandBuffer.Playback(*ctx.registry);
            }
        }
    }

    // ── Fixed update (ECS scheduler — only in play mode) ────────────────
    if (m_state.mode == EditorMode::Play)
    {
        const f64 fixedDt       = ctx.config->fixedTimestep;
        const u32 maxFixedSteps = ctx.config->maxFixedStepsPerFrame;
        if (m_state.simClockState == SimulationClockState::Playing)
        {
            m_playFixedAccumulator += dt;
            u32 fixedSteps = 0;
            while (m_playFixedAccumulator >= fixedDt && fixedSteps < maxFixedSteps)
            {
                m_gameplayWorld.TickFixed(static_cast<f32>(fixedDt), &ctx.GetInput());
                m_playFixedAccumulator -= fixedDt;
                ++fixedSteps;
            }

            if (m_playFixedAccumulator > fixedDt * 2.0)
            {
                m_playFixedAccumulator = 0.0;
            }
        }
        else if (m_state.simClockState == SimulationClockState::Paused
                 || m_state.simClockState == SimulationClockState::Stepping)
        {
            if (m_pendingStepTicks > 0)
            {
                m_state.simClockState = SimulationClockState::Stepping;
            }

            u32 stepped = 0;
            while (m_pendingStepTicks > 0 && stepped < maxFixedSteps)
            {
                m_gameplayWorld.TickFixed(static_cast<f32>(fixedDt), &ctx.GetInput());
                --m_pendingStepTicks;
                ++stepped;
            }

            if (m_pendingStepTicks == 0)
            {
                m_state.simClockState = SimulationClockState::Paused;
            }

            // If user queued a lot of steps, keep work bounded this frame.
            m_playFixedAccumulator = 0.0;
        }

        m_gameplayWorld.TickUpdate(dtF);
    }

    // ── Input contexts (UI > shortcuts > camera) ───────────────────────
    const Platform::Input& input = m_ctx->GetInput();
    const ImGuiIO& io = ImGui::GetIO();
    const bool uiWantsKeyboardForText = io.WantTextInput || ImGui::IsAnyItemActive();
    const bool shortcutChordActive =
        (input.IsPhysicalKeyDown(Platform::Key::LeftControl) || input.IsPhysicalKeyDown(Platform::Key::RightControl)) ||
        (input.IsPhysicalKeyDown(Platform::Key::LeftSuper) || input.IsPhysicalKeyDown(Platform::Key::RightSuper));
    const bool allowCameraKeyboardInput =
        (m_state.viewportHovered || m_state.viewportFocused) && !uiWantsKeyboardForText && !shortcutChordActive;

    // ── Editor camera update ────────────────────────────────────────────
    m_camera.SetMoveSpeed(m_preferences.cameraSpeed);
    m_camera.SetLookSensitivity(m_preferences.cameraSensitivity);
    m_camera.Update(dtF,
                    m_state.viewportHovered,
                    m_state.viewportFocused,
                    allowCameraKeyboardInput);

    // ── Camera -> Renderer ──────────────────────────────────────────────
    {
        const Scene::Camera* renderCamera = &m_camera.GetCamera();
        Scene::Camera runtimeCamera{};

        if (m_state.mode == EditorMode::Play && ctx.registry != nullptr)
        {
            bool foundActiveRuntimeCamera = false;
            ECS::Query<ECS::Read<Scene::CameraComponent>, ECS::Read<Scene::TransformComponent>> cameraQuery(*ctx.registry);
            cameraQuery.ForEach([&](const Scene::CameraComponent& camComponent,
                                    const Scene::TransformComponent& tx)
            {
                if (foundActiveRuntimeCamera || !camComponent.isActive)
                {
                    return;
                }

                runtimeCamera = camComponent.camera;
                runtimeCamera.position = tx.worldMatrix.GetTranslation();

                const Vec3 forward = tx.worldMatrix.TransformDirection(Vec3::Forward()).NormalizedSafe();
                const Vec3 up = tx.worldMatrix.TransformDirection(Vec3::Up()).NormalizedSafe();
                if (forward.LengthSquared() > kEpsilon && up.LengthSquared() > kEpsilon)
                {
                    runtimeCamera.LookAt(runtimeCamera.position + forward, up);
                }

                renderCamera = &runtimeCamera;
                foundActiveRuntimeCamera = true;
            });
        }

        renderer.SetViewProjection(renderCamera->GetViewProjectionMatrix());
        renderer.SetCameraData(
            renderCamera->GetViewMatrix(),
            renderCamera->GetProjectionMatrix(),
            renderCamera->nearPlane,
            renderCamera->farPlane,
            renderCamera->position);
    }

    // ── Directional light -> Renderer ───────────────────────────────────
    if (ctx.registry != nullptr)
    {
        bool hasDirectionalLight = false;
        ECS::Query<ECS::Read<Scene::DirectionalLightComponent>> lightQuery(*ctx.registry);
        lightQuery.ForEach(
            [&renderer, &hasDirectionalLight](const Scene::DirectionalLightComponent& light)
            {
                hasDirectionalLight = true;
                renderer.SetDirectionalLight(
                    light.direction,
                    light.color,
                    light.intensity,
                    light.castShadows,
                    light.shadowBias,
                    light.shadowNormalBias,
                    light.cascadeSplitLambda,
                    light.shadowDistance,
                    light.rtShadowMaxDistanceOverride,
                    light.dynamicShadowDistanceScaling);
            });

        if (!hasDirectionalLight)
        {
            renderer.SetDirectionalLight(
                Vec3(0.0f, -1.0f, 0.0f),
                Vec3::Zero(),
                0.0f,
                false,
                0.0f,
                0.0f,
                0.85f,
                0.0f,
                0.0f,
                false);
        }

        bool hasSkybox = false;
        Vec3 skyboxAmbientColor = Vec3(0.70f, 0.78f, 0.90f);
        f32 skyboxAmbientIntensity = 0.18f;
        ECS::Query<ECS::Read<Scene::SkyboxComponent>> skyboxQuery(*ctx.registry);
        skyboxQuery.ForEach(
            [&renderer, &hasSkybox, &skyboxAmbientColor, &skyboxAmbientIntensity](const Scene::SkyboxComponent& skybox)
            {
                hasSkybox = true;
                Render::SkyboxData data{};
                data.enabled = true;
                data.mode = static_cast<Render::SkyboxMode>(static_cast<u32>(skybox.mode));
                data.gradientTopColor = skybox.gradientTopColor;
                data.gradientHorizonColor = skybox.gradientHorizonColor;
                data.gradientBottomColor = skybox.gradientBottomColor;
                data.gradientExponent = skybox.gradientExponent;
                for (u32 i = 0; i < 6; ++i)
                {
                    data.cubemapTextureIndices[i] = skybox.cubemapTextureIndices[i];
                }
                data.cubemapTint = skybox.cubemapTint;
                data.cubemapExposure = skybox.cubemapExposure;
                data.ambientColor = skybox.ambientColor;
                data.ambientIntensity = skybox.ambientIntensity;
                skyboxAmbientColor = skybox.ambientColor;
                skyboxAmbientIntensity = skybox.ambientIntensity;
                renderer.SetSkybox(data);
            });

        if (!hasSkybox)
        {
            Render::SkyboxData disabledSkybox{};
            disabledSkybox.enabled = false;
            renderer.SetSkybox(disabledSkybox);
        }

        bool hasSkylight = false;
        ECS::Query<ECS::Read<Scene::SkylightComponent>> skylightQuery(*ctx.registry);
        skylightQuery.ForEach(
            [&renderer, &hasSkylight](const Scene::SkylightComponent& skylight)
            {
                hasSkylight = true;
                Render::SkylightData data{};
                data.sourceType = static_cast<Render::SkylightSourceType>(static_cast<u32>(skylight.sourceType));
                data.realTimeRecapture = skylight.realTimeRecapture;
                data.captureRevision = skylight.captureRevision;
                for (u32 i = 0; i < 6; ++i)
                {
                    data.cubemapTextureIndices[i] = skylight.specifiedCubemapTextureIndices[i];
                }
                data.color = skylight.color;
                data.intensity = skylight.intensity;
                renderer.SetSkylight(data);
            });

        if (!hasSkylight)
        {
            Render::SkylightData fallback{};
            if (hasSkybox)
            {
                fallback.color = skyboxAmbientColor;
                fallback.intensity = skyboxAmbientIntensity;
            }
            renderer.SetSkylight(fallback);
        }

        static constexpr u32 kMaxSubmittedPointLights = 32;
        static constexpr u32 kMaxSubmittedSpotLights = 32;

        struct ScoredPointLight
        {
            Render::PointLightData light{};
            f32 score = 0.0f;
        };

        struct ScoredSpotLight
        {
            Render::SpotLightData light{};
            f32 score = 0.0f;
        };

        ScoredPointLight topPoints[kMaxSubmittedPointLights]{};
        ScoredSpotLight topSpots[kMaxSubmittedSpotLights]{};
        u32 topPointCount = 0;
        u32 topSpotCount = 0;

        const Vec3 cameraPos = m_camera.GetCamera().position;

        auto insertTopPoint = [&topPoints, &topPointCount](const ScoredPointLight& candidate)
        {
            if (topPointCount < kMaxSubmittedPointLights)
            {
                topPoints[topPointCount++] = candidate;
            }
            else if (candidate.score > topPoints[topPointCount - 1].score)
            {
                topPoints[topPointCount - 1] = candidate;
            }
            else
            {
                return;
            }

            for (u32 i = topPointCount - 1; i > 0; --i)
            {
                if (topPoints[i].score <= topPoints[i - 1].score)
                {
                    break;
                }
                std::swap(topPoints[i], topPoints[i - 1]);
            }
        };

        auto insertTopSpot = [&topSpots, &topSpotCount](const ScoredSpotLight& candidate)
        {
            if (topSpotCount < kMaxSubmittedSpotLights)
            {
                topSpots[topSpotCount++] = candidate;
            }
            else if (candidate.score > topSpots[topSpotCount - 1].score)
            {
                topSpots[topSpotCount - 1] = candidate;
            }
            else
            {
                return;
            }

            for (u32 i = topSpotCount - 1; i > 0; --i)
            {
                if (topSpots[i].score <= topSpots[i - 1].score)
                {
                    break;
                }
                std::swap(topSpots[i], topSpots[i - 1]);
            }
        };

        ECS::Query<ECS::Read<Scene::PointLightComponent>> pointQuery(*ctx.registry);
        pointQuery.ForEachWithEntity(
            [&insertTopPoint, &cameraPos, registry = ctx.registry](ECS::Entity entity,
                                                                    const Scene::PointLightComponent& light)
            {
                if (light.intensity <= 0.0f || light.radius <= 0.0f)
                {
                    return;
                }

                const auto* transform = registry->TryGetComponent<Scene::TransformComponent>(entity);
                if (transform == nullptr)
                {
                    return;
                }

                const Vec3 position = transform->worldMatrix.GetTranslation();
                const f32 distSq = cameraPos.DistanceSquared(position);
                const f32 radiusSq = light.radius * light.radius;
                const f32 score = (light.intensity * radiusSq) / (distSq + 1.0f);

                ScoredPointLight candidate{};
                candidate.score = score;
                candidate.light.position = position;
                candidate.light.color = light.color;
                candidate.light.intensity = light.intensity;
                candidate.light.radius = light.radius;
                insertTopPoint(candidate);
            });

        ECS::Query<ECS::Read<Scene::SpotLightComponent>> spotQuery(*ctx.registry);
        spotQuery.ForEachWithEntity(
            [&insertTopSpot, &cameraPos, registry = ctx.registry](ECS::Entity entity,
                                                                   const Scene::SpotLightComponent& light)
            {
                if (light.intensity <= 0.0f || light.range <= 0.0f)
                {
                    return;
                }

                const auto* transform = registry->TryGetComponent<Scene::TransformComponent>(entity);
                if (transform == nullptr)
                {
                    return;
                }

                const Vec3 position = transform->worldMatrix.GetTranslation();
                const f32 distSq = cameraPos.DistanceSquared(position);
                const f32 rangeSq = light.range * light.range;
                const f32 score = (light.intensity * rangeSq) / (distSq + 1.0f);

                ScoredSpotLight candidate{};
                candidate.score = score;
                candidate.light.position = position;
                candidate.light.direction = light.direction;
                candidate.light.color = light.color;
                candidate.light.intensity = light.intensity;
                candidate.light.range = light.range;
                candidate.light.innerAngle = light.innerAngle;
                candidate.light.outerAngle = light.outerAngle;
                insertTopSpot(candidate);
            });

        Render::PointLightData submittedPoints[kMaxSubmittedPointLights]{};
        for (u32 i = 0; i < topPointCount; ++i)
        {
            submittedPoints[i] = topPoints[i].light;
        }

        Render::SpotLightData submittedSpots[kMaxSubmittedSpotLights]{};
        for (u32 i = 0; i < topSpotCount; ++i)
        {
            submittedSpots[i] = topSpots[i].light;
        }

        renderer.SetPointLights(Span<const Render::PointLightData>(submittedPoints, topPointCount));
        renderer.SetSpotLights(Span<const Render::SpotLightData>(submittedSpots, topSpotCount));
    }

    // ── Window resize ───────────────────────────────────────────────────
    {
        u32 fbW = platform.GetWindow().FramebufferWidth();
        u32 fbH = platform.GetWindow().FramebufferHeight();
        if (fbW > 0 && fbH > 0 &&
            (fbW != m_lastFbWidth || fbH != m_lastFbHeight))
        {
            renderer.OnResize(fbW, fbH);
            m_camera.GetCamera().SetAspectRatio(fbW, fbH);
            m_lastFbWidth  = fbW;
            m_lastFbHeight = fbH;
        }
    }

    if (ctx.registry != nullptr)
    {
        m_selectionSystem.SyncFromEditorState(m_state);
        m_selectionSystem.Validate(*ctx.registry);
        m_selectionSystem.ApplyToEditorState(m_state);
    }

    // ── Render ──────────────────────────────────────────────────────────
    if (!renderer.BeginFrame())
    {
        ++m_frameCount;
        return;
    }

    const Render::EditorSelectionDebugView selectionDebugView = m_selectionSystem.DebugView();
    const bool outlinePassNeeded =
        ((m_preferences.selectionVisualMode == SelectionVisualMode::Outline) && m_selectionSystem.HasSelection())
        || (selectionDebugView == Render::EditorSelectionDebugView::Mask);

    // ── Scene draw submission ───────────────────────────────────────────
    // Must be after BeginFrame() since it resets the draw queue.
    if (ctx.registry != nullptr && ctx.assetRegistry != nullptr)
    {
        m_selectionSystem.BeginRenderableRegistration();
        bool enableFrustumCulling = true;
        bool enableOcclusionCulling = false;
        Render::WindSettings windSettings{};
        Scene::AntiAliasingMode antiAliasingMode = Scene::AntiAliasingMode::None;
        bool enableSSAO = false;
        f32 ssaoRadius = 0.5f;
        f32 ssaoBias = 0.025f;
        f32 ssaoIntensity = 1.0f;
        bool enableFog = false;
        Vec3 fogColor = Vec3(0.5f, 0.6f, 0.7f);
        f32 fogDensity = 0.02f;
        bool enableExposure = false;
        bool autoExposure = false;
        f32 exposure = 1.0f;
        bool enableToneMapping = false;
        bool enableBloom = false;
        f32 bloomThreshold = 1.0f;
        f32 bloomIntensity = 0.8f;
        bool enableGammaCorrection = false;
        f32 gamma = 2.2f;
        bool enableColorGrading = false;
        f32 saturation = 1.0f;
        f32 fxaaEdgeThreshold = 0.10f;
        f32 fxaaSubpixelBlend = 0.55f;
        f32 smaaEdgeThreshold = 0.08f;
        f32 smaaMaxSearchSteps = 24.0f;
        f32 smaaCornerRounding = 12.0f;
        f32 taaBaseBlend = 0.16f;
        f32 taaMotionBlend = 0.55f;
        f32 taaDepthRejection = 0.002f;
        f32 taaSharpness = 0.22f;

        ECS::Query<ECS::Read<Scene::RenderSettingsComponent>> renderSettingsQuery(*ctx.registry);
        renderSettingsQuery.ForEach([&](const Scene::RenderSettingsComponent& settings)
            {
                enableFrustumCulling = settings.enableFrustumCulling;
                enableOcclusionCulling = settings.enableOcclusionCulling;
                windSettings.enabled = settings.enableWind;
                windSettings.freezeTime = settings.freezeWindTime;
                windSettings.speed = settings.windSpeed;
                windSettings.strength = settings.windStrength;
                windSettings.direction = settings.windDirection;
            });

        renderer.SetWindSettings(windSettings);

        (void)enableOcclusionCulling;
        ECS::Query<ECS::Read<Scene::PostProcessSettingsComponent>> postProcessQuery(*ctx.registry);
        postProcessQuery.ForEach([&](const Scene::PostProcessSettingsComponent& settings)
            {
                antiAliasingMode = settings.antiAliasingMode;
                enableSSAO = settings.enableSSAO;
                ssaoRadius = settings.ssaoRadius;
                ssaoBias = settings.ssaoBias;
                ssaoIntensity = settings.ssaoIntensity;
                enableFog = settings.enableFog;
                fogColor = settings.fogColor;
                fogDensity = settings.fogDensity;
                enableExposure = settings.enableExposure;
                autoExposure = settings.autoExposure;
                exposure = settings.exposure;
                enableToneMapping = settings.enableToneMapping;
                enableBloom = settings.enableBloom;
                bloomThreshold = settings.bloomThreshold;
                bloomIntensity = settings.bloomIntensity;
                enableGammaCorrection = settings.enableGammaCorrection;
                gamma = settings.gamma;
                enableColorGrading = settings.enableColorGrading;
                saturation = settings.saturation;
                fxaaEdgeThreshold = settings.fxaaEdgeThreshold;
                fxaaSubpixelBlend = settings.fxaaSubpixelBlend;
                smaaEdgeThreshold = settings.smaaEdgeThreshold;
                smaaMaxSearchSteps = settings.smaaMaxSearchSteps;
                smaaCornerRounding = settings.smaaCornerRounding;
                taaBaseBlend = settings.taaBaseBlend;
                taaMotionBlend = settings.taaMotionBlend;
                taaDepthRejection = settings.taaDepthRejection;
                taaSharpness = settings.taaSharpness;
            });

        renderer.SetSSAO(enableSSAO, ssaoRadius, ssaoBias, ssaoIntensity);
        Render::PostProcessStageSettings postSettings{};
        postSettings.antiAliasingMode = static_cast<Render::AntiAliasingMode>(
            static_cast<int>(antiAliasingMode));
        postSettings.enableFog = enableFog;
        postSettings.fogColor = fogColor;
        postSettings.fogDensity = fogDensity;
        postSettings.enableExposure = enableExposure;
        postSettings.autoExposure = autoExposure;
        postSettings.exposure = exposure;
        postSettings.enableToneMapping = enableToneMapping;
        postSettings.enableBloom = enableBloom;
        postSettings.bloomThreshold = bloomThreshold;
        postSettings.bloomIntensity = bloomIntensity;
        postSettings.enableGammaCorrection = enableGammaCorrection;
        postSettings.gamma = gamma;
        postSettings.enableColorGrading = enableColorGrading;
        postSettings.saturation = saturation;
        postSettings.fxaaEdgeThreshold = fxaaEdgeThreshold;
        postSettings.fxaaSubpixelBlend = fxaaSubpixelBlend;
        postSettings.smaaEdgeThreshold = smaaEdgeThreshold;
        postSettings.smaaMaxSearchSteps = smaaMaxSearchSteps;
        postSettings.smaaCornerRounding = smaaCornerRounding;
        postSettings.taaBaseBlend = taaBaseBlend;
        postSettings.taaMotionBlend = taaMotionBlend;
        postSettings.taaDepthRejection = taaDepthRejection;
        postSettings.taaSharpness = taaSharpness;
        renderer.SetPostProcessSettings(postSettings);

        Frustum cameraFrustum{};
        bool hasCameraFrustum = false;
        if (enableFrustumCulling)
        {
            cameraFrustum = Frustum(m_camera.GetCamera().GetViewProjectionMatrix());
            hasCameraFrustum = true;
        }

        struct CachedPrimitiveMesh
        {
            bool                resolved = false;
            bool                valid    = false;
            std::vector<u8>     ownedBytes{};
            Asset::GenaMeshView mesh{};
        };

        constexpr u32 kBuiltInPrimitiveCount = static_cast<u32>(Scene::MeshGeometryType::Capsule) + 1u;
        CachedPrimitiveMesh primitiveMeshCache[kBuiltInPrimitiveCount]{};

        // ── PERF: Hoist project root string once per frame ────────────
        // m_ProjectRoot.string() heap-allocates each call.  For a dense
        // scene like Sponza with hundreds of submeshes, this was the
        // single largest CPU cost in the submission loop.
        const std::string projectRootStr = m_ProjectRoot.string();
        const char* projectRootCStr = projectRootStr.c_str();
        const bool hasProjectRoot = !m_ProjectRoot.empty();

        ECS::Query<ECS::Read<Scene::MeshComponent>, ECS::Read<Scene::TransformComponent>> meshQuery(*ctx.registry);
        meshQuery.ForEachWithEntity(
            [this, &renderer, &cameraFrustum, hasCameraFrustum, enableFrustumCulling, &primitiveMeshCache, projectRootCStr, hasProjectRoot](
                ECS::Entity entity,
                const Scene::MeshComponent& mesh,
                const Scene::TransformComponent& transform)
            {
                if (!mesh.visible)
                {
                    return;
                }

                Asset::AssetHandleBase handle = Asset::AssetHandleBase::Invalid();
                bool usingBuiltInPrimitiveMesh = !mesh.meshAssetId.IsValid();

                if (mesh.meshAssetId.IsValid())
                {
                    if (m_assetManager == nullptr)
                    {
                        return;
                    }

                    const auto runtimeHandle = m_assetManager->GetAsset<EditorRuntimeMeshAssetTag>(
                        mesh.meshAssetId);
                    handle = runtimeHandle.ToBase();
                    if (!handle.IsValid())
                    {
                        return;
                    }
                }
                else
                {
                    handle = GetPrimitiveMeshHandle(*m_ctx, mesh.geometryType);
                    if (!handle.IsValid())
                    {
                        return;
                    }
                }

                Asset::GenaMeshView meshView{};
                bool meshValid = false;
                // Imported mesh runtime handles can churn; key imported meshes by stable AssetID
                // so identical entities share one renderer mesh cache entry and can instance.
                const u64 meshKey = mesh.meshAssetId.IsValid()
                    ? BuildAssetKey(mesh.meshAssetId)
                    : BuildMeshKey(handle);

                const auto cachedMeshView = s_meshViewCache.find(meshKey);
                if (cachedMeshView != s_meshViewCache.end())
                {
                    meshView = cachedMeshView->second.mesh;
                    meshValid = cachedMeshView->second.valid;
                }

                if (!meshValid && usingBuiltInPrimitiveMesh)
                {
                    const u32 primitiveIndex = static_cast<u32>(mesh.geometryType);
                    if (primitiveIndex >= kBuiltInPrimitiveCount)
                    {
                        return;
                    }

                    auto& cached = primitiveMeshCache[primitiveIndex];
                    if (!cached.resolved)
                    {
                        cached.resolved = true;
                        const auto stateResult = m_ctx->assetRegistry->GetState(handle);
                        if (stateResult.IsOk() &&
                            stateResult.Value() == Asset::AssetLoadState::Loaded)
                        {
                            const auto dataResult = m_ctx->assetRegistry->GetBinaryData(handle);
                            if (dataResult.IsOk())
                            {
                                const Span<const u8> data = dataResult.Value();
                                if (data.Data() != nullptr && data.Size() > 0)
                                {
                                    cached.ownedBytes.assign(data.Data(), data.Data() + data.Size());
                                    (void)TryParseMeshViewFromOwnedBytes(cached.ownedBytes, cached.mesh, cached.valid);
                                }
                            }
                        }
                    }

                    meshView = cached.mesh;
                    meshValid = cached.valid;
                }
                else if (!meshValid)
                {
                    const auto stateResult = m_ctx->assetRegistry->GetState(handle);
                    if (stateResult.IsOk() &&
                        stateResult.Value() == Asset::AssetLoadState::Loaded)
                    {
                        const auto dataResult = m_ctx->assetRegistry->GetBinaryData(handle);
                        if (dataResult.IsOk())
                        {
                            const Span<const u8> data = dataResult.Value();
                            if (data.Data() != nullptr && data.Size() > 0)
                            {
                                CachedMeshView cached{};
                                cached.ownedBytes.assign(data.Data(), data.Data() + data.Size());
                                if (TryParseMeshViewFromOwnedBytes(cached.ownedBytes, cached.mesh, cached.valid))
                                {
                                    cached.hasSkeletalData = TryParseSkeletalDataFromMeshView(
                                        cached.mesh,
                                        cached.skeleton,
                                        cached.clips);
                                    meshView = cached.mesh;
                                    meshValid = true;
                                    s_meshViewCache.insert_or_assign(meshKey, std::move(cached));
                                }
                            }
                        }
                    }
                }

                if (!meshValid || meshView.indexCount == 0)
                {
                    return;
                }

                Render::BindlessMeshDrawDesc draw{};
                draw.meshKey          = meshKey;
                draw.vertexData       = meshView.vertexData;
                draw.indexData        = meshView.indexData;
                draw.vertexStride     = meshView.vertexStride;
                draw.indexElementSize = meshView.indexElementSize;
                draw.model            = transform.worldMatrix;

                const CachedMeshView* cachedSkeletalAsset = nullptr;
                {
                    const auto cacheIt = s_meshViewCache.find(meshKey);
                    if (cacheIt != s_meshViewCache.end() && cacheIt->second.hasSkeletalData)
                    {
                        cachedSkeletalAsset = &cacheIt->second;
                    }
                }

                Scene::SkeletalMeshComponent* skeletalMeshComp =
                    m_ctx->registry->TryGetComponent<Scene::SkeletalMeshComponent>(entity);
                const Scene::SkeletalPoseComponent* skeletalPoseComp =
                    m_ctx->registry->TryGetComponent<Scene::SkeletalPoseComponent>(entity);
                Scene::AnimationPlayerComponent* animationPlayerComp =
                    m_ctx->registry->TryGetComponent<Scene::AnimationPlayerComponent>(entity);

                if (cachedSkeletalAsset != nullptr && skeletalMeshComp != nullptr)
                {
                    skeletalMeshComp->skeleton = &cachedSkeletalAsset->skeleton;
                    if (animationPlayerComp != nullptr && !cachedSkeletalAsset->clips.empty())
                    {
                        i32 currentClipIndex = -1;
                        for (u32 clipIndex = 0; clipIndex < static_cast<u32>(cachedSkeletalAsset->clips.size()); ++clipIndex)
                        {
                            const Scene::AnimationClip& clip = cachedSkeletalAsset->clips[clipIndex];
                            if (&clip == animationPlayerComp->currentClip)
                            {
                                currentClipIndex = static_cast<i32>(clipIndex);
                                break;
                            }
                        }

                        const i32 maxClipIndex = static_cast<i32>(cachedSkeletalAsset->clips.size() - 1u);
                        animationPlayerComp->selectedClipIndex = std::clamp(
                            animationPlayerComp->selectedClipIndex,
                            0,
                            maxClipIndex);

                        if (currentClipIndex != animationPlayerComp->selectedClipIndex)
                        {
                            animationPlayerComp->currentClip =
                                &cachedSkeletalAsset->clips[static_cast<usize>(animationPlayerComp->selectedClipIndex)];
                            animationPlayerComp->nextClip = nullptr;
                            animationPlayerComp->currentTime = 0.0f;
                            animationPlayerComp->blendDuration = 0.0f;
                            animationPlayerComp->blendTime = 0.0f;
                        }
                    }
                }

                bool entityEnableSkinning = false;
                u32 entityBonePaletteOffset = Render::Renderer::kInvalidBonePaletteOffset;
                u32 entityBoneCount = 0;
                if (skeletalMeshComp != nullptr
                    && skeletalMeshComp->IsValid()
                    && skeletalPoseComp != nullptr
                    && skeletalPoseComp->poseValid
                    && !skeletalPoseComp->finalBoneMatrices.empty())
                {
                    entityBonePaletteOffset = renderer.UploadBoneMatrices(
                        Span<const Mat4x4>(
                            skeletalPoseComp->finalBoneMatrices.data(),
                            skeletalPoseComp->finalBoneMatrices.size()));
                    if (entityBonePaletteOffset != Render::Renderer::kInvalidBonePaletteOffset)
                    {
                        entityEnableSkinning = true;
                        entityBoneCount = static_cast<u32>(skeletalPoseComp->finalBoneMatrices.size());
                    }
                }

                const auto* entityMaterial = m_ctx->registry->TryGetComponent<Scene::MaterialComponent>(entity);
                const u32 subMeshCount = meshView.subMeshCount > 0 ? meshView.subMeshCount : 1u;
                const bool applyEditorSubMeshProxy =
                    (m_state.mode == EditorMode::Edit) && meshView.subMeshCount > 0;
                if (meshView.subMeshCount == 0 && mesh.meshAssetId.IsValid() && mesh.materialSlots.size() > 1)
                {
                    static u64 s_lastNoSubmeshWarnMeshKey = 0;
                    if (s_lastNoSubmeshWarnMeshKey != draw.meshKey)
                    {
                        s_lastNoSubmeshWarnMeshKey = draw.meshKey;
                        GEN_LOG_WARN(
                            kLogCategory,
                            "[SubmeshDebug] meshKey=%llu has materialSlotCount=%u but no submesh metadata; viewport will render as single material range. Reimport mesh to regenerate .gena with submeshes.",
                            static_cast<unsigned long long>(draw.meshKey),
                            static_cast<unsigned int>(mesh.materialSlots.size()));
                    }
                }
                for (u32 subMeshIndex = 0; subMeshIndex < subMeshCount; ++subMeshIndex)
                {
                    Render::BindlessMeshDrawDesc subDraw = draw;
                    const bool subMeshCastShadows = mesh.GetSubMeshCastShadows(subMeshIndex);
                    subDraw.castShadows = mesh.castShadows && subMeshCastShadows;
                    subDraw.enableSkinning = entityEnableSkinning;
                    subDraw.bonePaletteOffset = entityBonePaletteOffset;
                    subDraw.boneCount = entityBoneCount;
                    Asset::AssetID slotMaterialAssetId = Asset::AssetID::Invalid();
                    u32 debugMaterialIndex = 0;
                    AABB localBounds{};
                    bool hasLocalBounds = false;

                    if (meshView.subMeshCount > 0)
                    {
                        const Asset::GenaMeshSubMesh subMesh = meshView.GetSubMesh(subMeshIndex);
                        subDraw.indexOffset = subMesh.indexOffset;
                        subDraw.indexCount = subMesh.indexCount;
                        debugMaterialIndex = subMesh.materialIndex;

                        if (meshView.HasSubMeshBounds())
                        {
                            localBounds = meshView.GetSubMeshBounds(subMeshIndex);
                            hasLocalBounds = localBounds.IsValid();
                        }
                        else
                        {
                            hasLocalBounds = ComputeIndexRangeLocalBounds(
                                meshView,
                                subMesh.indexOffset,
                                subMesh.indexCount,
                                localBounds);
                        }

                        if (applyEditorSubMeshProxy)
                        {
                            const Vec3 localPivot = GetSubMeshLocalPivot(localBounds);
                            const SubMeshProxyTransform proxy =
                                m_subMeshProxyStore.Get(entity, subMeshIndex);
                            subDraw.model = ComposeSubMeshProxyRenderMatrix(
                                transform.worldMatrix,
                                localPivot,
                                proxy);
                            subDraw.rayTracingModel = transform.worldMatrix;
                            subDraw.hasRayTracingModelOverride = true;
                        }

                        if (subMesh.materialIndex < mesh.materialSlots.size())
                        {
                            slotMaterialAssetId = mesh.materialSlots[subMesh.materialIndex];
                        }
                    }
                    else
                    {
                        subDraw.indexOffset = 0;
                        subDraw.indexCount = meshView.indexCount;
                        hasLocalBounds = ComputeIndexRangeLocalBounds(
                            meshView,
                            subDraw.indexOffset,
                            subDraw.indexCount,
                            localBounds);
                        if (!hasLocalBounds)
                        {
                            localBounds = GetMeshLocalBounds(mesh.geometryType);
                            hasLocalBounds = localBounds.IsValid();
                        }
                    }

                    subDraw.textureIndex = 0;
                    subDraw.baseColor = Vec4::One();

                    Scene::MaterialComponent resolvedMaterial{};
                    bool hasResolvedMaterial = false;

                    if (slotMaterialAssetId.IsValid()
                        && m_assetDatabase != nullptr
                        && hasProjectRoot)
                    {
                        const u64 cacheKey = BuildAssetKey(slotMaterialAssetId);
                        const auto cachedMat = m_materialAssetCache.find(cacheKey);
                        if (cachedMat != m_materialAssetCache.end())
                        {
                            resolvedMaterial = cachedMat->second;
                            hasResolvedMaterial = true;
                        }
                        else
                        {
                            hasResolvedMaterial = TryResolveMaterialFromAsset(
                                m_assetDatabase,
                                projectRootCStr,
                                slotMaterialAssetId,
                                resolvedMaterial);
                            if (hasResolvedMaterial)
                            {
                                m_materialAssetCache.emplace(cacheKey, resolvedMaterial);
                            }
                        }
                    }

                    if (!hasResolvedMaterial && meshView.subMeshCount > 0
                        && m_assetDatabase != nullptr && hasProjectRoot)
                    {
                        const Asset::GenaMeshSubMesh subMesh = meshView.GetSubMesh(subMeshIndex);
                        const u64 slotKey = BuildMeshSlotKey(mesh.meshAssetId, subMesh.materialIndex);
                        const auto cachedSlotMat = m_importedSlotMaterialCache.find(slotKey);
                        if (cachedSlotMat != m_importedSlotMaterialCache.end())
                        {
                            resolvedMaterial = cachedSlotMat->second;
                            hasResolvedMaterial = true;
                        }
                        else
                        {
                            hasResolvedMaterial = TryResolveImportedSlotMaterialFromMeshSource(
                                m_assetDatabase,
                                projectRootCStr,
                                mesh.meshAssetId,
                                subMesh.materialIndex,
                                resolvedMaterial);
                            if (hasResolvedMaterial)
                            {
                                m_importedSlotMaterialCache.emplace(slotKey, resolvedMaterial);
                            }
                        }
                    }

                    if (!hasResolvedMaterial && entityMaterial != nullptr)
                    {
                        resolvedMaterial = *entityMaterial;

                        const Asset::AssetID linkedMaterialAssetId =
                            slotMaterialAssetId.IsValid() ? slotMaterialAssetId : mesh.materialAssetId;
                        if (!resolvedMaterial.albedoTextureAssetId.IsValid()
                            && m_assetDatabase != nullptr
                            && hasProjectRoot
                            && linkedMaterialAssetId.IsValid())
                        {
                            char linkedMaterialPath[1024] = {};
                            if (ResolveMaterialSourcePath(
                                    m_assetDatabase,
                                    projectRootCStr,
                                    linkedMaterialAssetId,
                                    linkedMaterialPath,
                                    sizeof(linkedMaterialPath)))
                            {
                                static_cast<void>(ResolveMaterialTextureAssetsFromGmat(
                                    linkedMaterialPath,
                                    m_assetDatabase,
                                    projectRootCStr,
                                    resolvedMaterial));
                            }
                        }
                        hasResolvedMaterial = true;
                    }

                    if (slotMaterialAssetId.IsValid())
                    {
                        Scene::MaterialComponent liveMaterialOverride{};
                        if (m_materialEditorPanel.TryGetLiveOverrideForAsset(slotMaterialAssetId, liveMaterialOverride))
                        {
                            resolvedMaterial = liveMaterialOverride;
                            hasResolvedMaterial = true;
                        }
                    }

                    if (hasResolvedMaterial)
                    {
                        subDraw.textureIndex = ResolveMaterialTextureIndex(resolvedMaterial, renderer);
                        subDraw.baseColor = resolvedMaterial.baseColor;
                        subDraw.materialType = static_cast<Render::BindlessMeshDrawDesc::MaterialType>(
                            static_cast<u32>(resolvedMaterial.materialType));
                        subDraw.roughness = resolvedMaterial.roughness;
                        subDraw.specular = resolvedMaterial.specular;
                        subDraw.metallic = resolvedMaterial.metallic;
                        subDraw.alphaType = static_cast<Render::BindlessMeshDrawDesc::AlphaType>(
                            static_cast<u32>(resolvedMaterial.alphaType));
                        subDraw.alphaCutoff = resolvedMaterial.alphaCutoff;
                        subDraw.uvType = static_cast<Render::BindlessMeshDrawDesc::UVType>(
                            static_cast<u32>(resolvedMaterial.uvType));
                        subDraw.uvTiling = resolvedMaterial.uvTiling;
                        subDraw.uvOffset = resolvedMaterial.uvOffset;
                        subDraw.uvScrollSpeed = resolvedMaterial.uvScrollSpeed;
                        subDraw.uvRotationSpeed = resolvedMaterial.uvRotationSpeed;
                        subDraw.emissiveColor = resolvedMaterial.emissiveColor;
                        subDraw.emissiveIntensity = resolvedMaterial.emissiveIntensity;
                        subDraw.emissiveTextureIndex = ResolveEmissiveTextureIndex(resolvedMaterial, renderer);
                        subDraw.windEnabled = resolvedMaterial.windEnabled;
                        subDraw.windDistributionType = static_cast<Render::BindlessMeshDrawDesc::WindDistributionType>(
                            static_cast<u32>(resolvedMaterial.windDistributionType));
                        subDraw.windAmplitude = resolvedMaterial.windAmplitude;
                        subDraw.windFrequency = resolvedMaterial.windFrequency;
                        subDraw.windStiffness = resolvedMaterial.windStiffness;
                        subDraw.windGustStrength = resolvedMaterial.windGustStrength;
                    }

                    if (hasLocalBounds)
                    {
                        const AABB worldBounds = TransformBounds(localBounds, subDraw.model);
                        if (!IsSubMeshVisibleInFrustum(
                                cameraFrustum,
                                hasCameraFrustum,
                                enableFrustumCulling,
                                localBounds,
                                subDraw.model))
                        {
                            continue;
                        }

                        subDraw.editorSelectionObjectId = m_selectionSystem.RegisterRenderable(
                            entity,
                            meshView.subMeshCount > 0 ? subMeshIndex : EditorSelectionSystem::kInvalidSubMeshIndex,
                            worldBounds);
                        if (subDraw.editorSelectionObjectId != 0)
                        {
                            subDraw.editorSelectionFlags =
                                m_selectionSystem.IsRenderableSelected(
                                    entity,
                                    meshView.subMeshCount > 0 ? subMeshIndex : EditorSelectionSystem::kInvalidSubMeshIndex)
                                    ? 1u
                                    : 0u;
                        }
                    }

                    LogStressMapSubmissionOnce(
                        entity,
                        draw.meshKey,
                        subMeshIndex,
                        debugMaterialIndex,
                        subDraw.indexOffset,
                        subDraw.indexCount);
                    renderer.SubmitBindlessMeshDraw(subDraw);
                }
            });
    }

    Render::EditorSelectionRenderConfig selectionRenderConfig{};
    selectionRenderConfig.enabled = outlinePassNeeded;
    selectionRenderConfig.outlineColor = m_preferences.selectionColor;
    selectionRenderConfig.outlineThickness = m_preferences.selectionLineThickness;
    selectionRenderConfig.debugView = selectionDebugView;

    if (ctx.registry != nullptr
        && outlinePassNeeded
        && selectionDebugView == Render::EditorSelectionDebugView::None
        && m_selectionSystem.HasSelection())
    {
        u32 selectionRectX = 0;
        u32 selectionRectY = 0;
        u32 selectionRectW = 0;
        u32 selectionRectH = 0;
        const f32 selectionRectPadding = m_preferences.selectionLineThickness + 6.0f;
        if (m_selectionSystem.ComputeSelectedScreenBounds(
                m_camera.GetCamera(),
                static_cast<f32>(renderer.GetViewportWidth()),
                static_cast<f32>(renderer.GetViewportHeight()),
                selectionRectPadding,
                selectionRectX,
                selectionRectY,
                selectionRectW,
                selectionRectH))
        {
            selectionRenderConfig.useSelectionRect = true;
            selectionRenderConfig.selectionRectX = selectionRectX;
            selectionRenderConfig.selectionRectY = selectionRectY;
            selectionRenderConfig.selectionRectWidth = selectionRectW;
            selectionRenderConfig.selectionRectHeight = selectionRectH;
        }
    }

    renderer.SetEditorSelectionRenderConfig(selectionRenderConfig);

    if (m_preferences.selectionVisualMode == SelectionVisualMode::Bounds)
    {
        SubmitBoundsSelectionVisualization(renderer);
    }
    SubmitColliderVisualization(renderer);

    {
        CPU_SCOPED_TIMER("Editor ImGui");

        renderer.ImGuiNewFrame();
        ImGuizmo::BeginFrame();

        // ── ImGui docking layout ────────────────────────────────────────────
        BeginDockSpace();
        DrawMenuBar();
        ProcessShortcuts();

        // ── Editor panels ───────────────────────────────────────────────────
        {
            CPU_SCOPED_TIMER("Editor Panels");
            if (ctx.registry != nullptr)
            {
                // PERF: Use pre-cached string instead of m_ProjectRoot.string().
                const char* projectRootPath = m_cachedProjectRootStr.c_str();
                if (m_showHierarchyPanel)
                {
                    m_hierarchyPanel.Draw(m_state, *m_ctx, m_undoRedo, &m_showHierarchyPanel);
                    if (m_hierarchyPanel.ConsumeCreatePrefabRequest())
                    {
                        static_cast<void>(CreatePrefabFromSelectedEntity(m_ProjectAssetsRoot / "Prefabs"));
                    }
                }
                if (m_showInspectorPanel)
                {
                    m_inspectorPanel.Draw(
                        m_state,
                        *ctx.registry,
                        m_undoRedo,
                        m_assetDatabase,
                        projectRootPath,
                        &m_materialEditorPanel,
                        &m_showMaterialEditorPanel,
                        &m_showInspectorPanel);
                }
                if (m_showMaterialEditorPanel)
                {
                    m_materialEditorPanel.Draw(
                        m_state,
                        *ctx.registry,
                        m_undoRedo,
                        m_assetDatabase,
                        projectRootPath,
                        &m_showMaterialEditorPanel);

                    Asset::AssetID savedMaterialAssetId = Asset::AssetID::Invalid();
                    Scene::MaterialComponent savedMaterial = {};
                    while (m_materialEditorPanel.ConsumeSavedMaterialUpdate(savedMaterialAssetId, savedMaterial))
                    {
                        if (savedMaterialAssetId.IsValid())
                        {
                            const u64 cacheKey = BuildAssetKey(savedMaterialAssetId);
                            m_materialAssetCache[cacheKey] = savedMaterial;
                        }
                    }
                }
                if (m_showRenderSettingsPanel)
                {
                    if (m_renderSettingsPanel.Draw(*ctx.registry, &m_showRenderSettingsPanel))
                    {
                        SaveEditorSettings();
                    }
                }
                if (m_showPostProcessSettingsPanel)
                {
                    if (m_postProcessSettingsPanel.Draw(*ctx.registry, &m_showPostProcessSettingsPanel))
                    {
                        SaveEditorSettings();
                    }
                }
            }

            if (m_showViewportPanel)
            {
                m_viewportPanel.Draw(
                    m_state,
                    renderer,
                    *m_ctx,
                    m_assetManager,
                    m_camera,
                    m_viewportDebugView,
                    m_selectionSystem,
                    m_preferences,
                    m_gizmos,
                    m_subMeshProxyStore,
                    m_undoRedo,
                    &m_showViewportPanel);
            }

            DrawOverlay();

            if (m_showConsolePanel)
            {
                m_consolePanel.Draw(&m_showConsolePanel);
            }

            if (m_showProfilerPanel)
            {
                m_profilerPanel.Draw(ctx, &m_showProfilerPanel);
            }

            // ── Asset browser & import settings panels ──────────────────────────
            if (m_showAssetBrowserPanel)
            {
                m_assetBrowserPanel.Draw(
                    m_state,
                    *m_ctx,
                    m_assetImporter,
                    m_fileWatcher,
                    &m_showAssetBrowserPanel);

                if (m_assetBrowserPanel.ConsumeOpenMaterialEditorRequest())
                {
                    StringView selectedMaterialPath = m_assetBrowserPanel.GetSelectedAssetPath();
                    static_cast<void>(m_materialEditorPanel.OpenMaterialAssetFromPath(
                        selectedMaterialPath.Data(),
                        m_cachedProjectRootStr.c_str()));
                    m_showMaterialEditorPanel = true;
                }

                char prefabDestination[512] = {};
                if (m_assetBrowserPanel.ConsumeCreatePrefabRequest(prefabDestination, sizeof(prefabDestination)))
                {
                    static_cast<void>(CreatePrefabFromSelectedEntity(std::filesystem::path(prefabDestination)));
                }
            }

            // Update import settings when asset browser selection changes.
            {
                StringView selectedAsset = m_assetBrowserPanel.GetSelectedAssetPath();
                if (!selectedAsset.IsEmpty())
                {
                    m_importSettingsPanel.SetAssetPath(selectedAsset);
                }
            }
            if (m_showImportSettingsPanel)
            {
                static_cast<void>(m_importSettingsPanel.Draw(m_assetImporter, &m_showImportSettingsPanel));
            }

            // ── Optional preferences panel ──────────────────────────────────────
            if (s_showPreferences)
            {
                if (m_preferences.DrawPanel(&s_showPreferences))
                {
                    m_preferences.ApplyTheme();
                    if (m_ctx->renderer != nullptr)
                    {
                        m_ctx->renderer->SetVSyncEnabled(m_preferences.vsyncEnabled);
                    }
                    SaveEditorSettings();
                }
            }
        }

        ImGui::End(); // close DockSpace window
    }

    // ── Draw scene meshes + ImGui overlay ───────────────────────────────
    renderer.DrawSubmittedBindlessMeshes();
    renderer.ImGuiRenderPass();
    renderer.EndFrame();

    ++m_frameCount;
}

void EditorApp::SubmitBoundsSelectionVisualization(Render::Renderer& renderer)
{
    if (!m_selectionSystem.HasSelection())
    {
        return;
    }

    const auto& visibleEntityBounds = m_selectionSystem.VisibleEntityBoundsList();
    for (const EditorSelectionSystem::VisibleEntityBounds& visibleEntity : visibleEntityBounds)
    {
        if (!m_selectionSystem.IsEntitySelected(visibleEntity.entity) || !visibleEntity.worldBounds.IsValid())
        {
            continue;
        }

        const Vec3 center = visibleEntity.worldBounds.Center();
        const Vec3 size = visibleEntity.worldBounds.Size();
        if (size.x <= kEpsilon || size.y <= kEpsilon || size.z <= kEpsilon)
        {
            continue;
        }

        renderer.SubmitEditorBoundsDraw(Render::EditorBoundsDrawDesc{
            .transform = Mat4x4::TRS(center, Quat::Identity(), size),
            .color = m_preferences.selectionColor,
        });
    }
}

void EditorApp::SubmitColliderVisualization(Render::Renderer& renderer)
{
    if (!m_preferences.showColliderOutlines || m_ctx == nullptr || m_ctx->registry == nullptr)
    {
        return;
    }

    ECS::Registry& registry = *m_ctx->registry;
    ECS::Query<ECS::Read<Scene::TransformComponent>, ECS::Write<Physics::ColliderComponent>> colliderQuery(registry);
    colliderQuery.ForEachWithEntity([&](ECS::Entity entity,
                                        const Scene::TransformComponent& tx,
                                        Physics::ColliderComponent& collider)
    {
        if (m_preferences.colliderOutlinesOnlySelected && !m_selectionSystem.IsEntitySelected(entity))
        {
            return;
        }

        Physics::SyncColliderWorldData(tx, collider);
        if (!collider.worldBounds.IsValid())
        {
            return;
        }

        const Mat4x4 worldTx = tx.parent.IsValid()
            ? tx.worldMatrix
            : Mat4x4::TRS(tx.localPosition, tx.localRotation, tx.localScale);

        const Vec3 worldCenter = worldTx.TransformPoint(collider.centerOffset);
        const f32 worldScaleX = worldTx.TransformDirection(Vec3::Right()).Length();
        const f32 worldScaleY = worldTx.TransformDirection(Vec3::Up()).Length();
        const f32 worldScaleZ = worldTx.TransformDirection(Vec3::Forward()).Length();

        glm::mat3 worldBasis(worldTx.Glm());
        if (worldScaleX > kEpsilon) { worldBasis[0] /= worldScaleX; }
        if (worldScaleY > kEpsilon) { worldBasis[1] /= worldScaleY; }
        if (worldScaleZ > kEpsilon) { worldBasis[2] /= worldScaleZ; }
        const Quat worldRotation = Quat(glm::quat_cast(worldBasis)).Normalized();

        Render::EditorWireDrawDesc draw{};
        draw.color = m_preferences.colliderOutlineColor;

        switch (collider.type)
        {
            case Physics::ColliderType::Sphere:
            {
                const f32 diameter = collider.worldRadius * 2.0f;
                if (diameter <= kEpsilon)
                {
                    return;
                }

                draw.primitive = Render::EditorWirePrimitive::Sphere;
                draw.transform = Mat4x4::TRS(worldCenter, Quat::Identity(), Vec3(diameter));
                break;
            }
            case Physics::ColliderType::Capsule:
            {
                const f32 diameter = collider.worldRadius * 2.0f;
                if (diameter <= kEpsilon || collider.worldHeight <= kEpsilon)
                {
                    return;
                }

                const Vec3 upAxis = worldRotation.GetUp().NormalizedSafe();
                const f32 segmentHalf = std::max(collider.worldHeight * 0.5f - collider.worldRadius, 0.0f);

                if (segmentHalf > kEpsilon)
                {
                    renderer.SubmitEditorWireDraw(Render::EditorWireDrawDesc{
                        .primitive = Render::EditorWirePrimitive::Cylinder,
                        .transform = Mat4x4::TRS(worldCenter,
                                                 worldRotation,
                                                 Vec3(diameter, segmentHalf * 2.0f, diameter)),
                        .color = draw.color,
                    });
                }

                const Vec3 capOffset = upAxis * segmentHalf;
                renderer.SubmitEditorWireDraw(Render::EditorWireDrawDesc{
                    .primitive = Render::EditorWirePrimitive::Sphere,
                    .transform = Mat4x4::TRS(worldCenter + capOffset,
                                             Quat::Identity(),
                                             Vec3(diameter)),
                    .color = draw.color,
                });
                renderer.SubmitEditorWireDraw(Render::EditorWireDrawDesc{
                    .primitive = Render::EditorWirePrimitive::Sphere,
                    .transform = Mat4x4::TRS(worldCenter - capOffset,
                                             Quat::Identity(),
                                             Vec3(diameter)),
                    .color = draw.color,
                });

                // Capsule is submitted as composed primitives above.
                return;
            }
            case Physics::ColliderType::Box:
            {
                const Vec3 sourceHalfExtents = collider.useMeshBounds
                    ? collider.meshBoundsHalfExtents
                    : collider.halfExtents;
                const Vec3 scaledHalfExtents(std::fabs(sourceHalfExtents.x * worldScaleX),
                                             std::fabs(sourceHalfExtents.y * worldScaleY),
                                             std::fabs(sourceHalfExtents.z * worldScaleZ));
                const Vec3 size = scaledHalfExtents * 2.0f;
                if (size.x <= kEpsilon || size.y <= kEpsilon || size.z <= kEpsilon)
                {
                    return;
                }

                draw.primitive = Render::EditorWirePrimitive::Cube;
                draw.transform = Mat4x4::TRS(worldCenter, worldRotation, size);
                break;
            }
            case Physics::ColliderType::Mesh:
            {
                const Vec3 sourceHalfExtents = collider.meshBoundsHalfExtents;
                const Vec3 scaledHalfExtents(std::fabs(sourceHalfExtents.x * worldScaleX),
                                             std::fabs(sourceHalfExtents.y * worldScaleY),
                                             std::fabs(sourceHalfExtents.z * worldScaleZ));
                const Vec3 size = scaledHalfExtents * 2.0f;
                if (size.x <= kEpsilon || size.y <= kEpsilon || size.z <= kEpsilon)
                {
                    return;
                }

                draw.primitive = Render::EditorWirePrimitive::Cube;
                draw.transform = Mat4x4::TRS(worldCenter, worldRotation, size);
                break;
            }
            case Physics::ColliderType::Plane:
            {
                const Vec3 scaledHalfExtents(std::fabs(collider.planeExtents.x * worldScaleX),
                                             std::fabs(collider.planeExtents.y),
                                             std::fabs(collider.planeExtents.z * worldScaleZ));
                const Vec3 size = scaledHalfExtents * 2.0f;
                if (size.x <= kEpsilon || size.y <= kEpsilon || size.z <= kEpsilon)
                {
                    return;
                }

                draw.primitive = Render::EditorWirePrimitive::Cube;
                draw.transform = Mat4x4::TRS(worldCenter, worldRotation, size);
                break;
            }
            default:
            {
                const Vec3 size = collider.worldBounds.Size();
                if (size.x <= kEpsilon || size.y <= kEpsilon || size.z <= kEpsilon)
                {
                    return;
                }

                draw.primitive = Render::EditorWirePrimitive::Cube;
                draw.transform = Mat4x4::TRS(collider.worldBounds.Center(), Quat::Identity(), size);
                break;
            }
        }

        if (draw.transform.GetScale().LengthSquared() <= kEpsilon)
        {
            return;
        }

        renderer.SubmitEditorWireDraw(draw);
    });
}

void EditorApp::DrawOverlay()
{
    if (!m_preferences.showFps && !m_preferences.showStats)
    {
        return;
    }

    if (m_ctx == nullptr || m_ctx->platform == nullptr)
    {
        return;
    }

    ImVec2 overlayPos = ImVec2(m_state.viewportScreenX + 12.0f, m_state.viewportScreenY + 12.0f);
    if (m_state.viewportWidth <= 0.0f || m_state.viewportHeight <= 0.0f)
    {
        const ImGuiViewport* mainViewport = ImGui::GetMainViewport();
        overlayPos = ImVec2(mainViewport->WorkPos.x + 12.0f, mainViewport->WorkPos.y + 12.0f);
    }

    ImGui::SetNextWindowPos(overlayPos, ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.40f);

    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration |
                             ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoDocking |
                             ImGuiWindowFlags_AlwaysAutoResize |
                             ImGuiWindowFlags_NoFocusOnAppearing |
                             ImGuiWindowFlags_NoNav;

    if (ImGui::Begin("EditorOverlay", nullptr, flags))
    {
        const Platform::Timer& timer = m_ctx->platform->GetTimer();

        if (m_preferences.showFps)
        {
            static f32 s_cpuMsSmoothed = 0.0f;
            static f32 s_gpuMsSmoothed = 0.0f;
            static bool s_cpuMsInitialized = false;
            static bool s_gpuMsInitialized = false;

            f32 uncappedFrameMsNow = static_cast<f32>(timer.DeltaTime() * 1000.0);
            f32 uncappedFpsNow = (uncappedFrameMsNow > 0.1f) ? (1000.0f / uncappedFrameMsNow) : 0.0f;

            f32 frameMsNow = uncappedFrameMsNow;
            f32 fpsNow = uncappedFpsNow;

            f32 cpuMsNow = frameMsNow;
            f32 gpuMsNow = 0.0f;
            bool hasGpuFrameTime = false;
            f32 renderSkipPercent = 0.0f;
            bool hasRenderStats = false;
            Render::RendererFrameStats frameStats{};

            if (m_ctx->renderer != nullptr)
            {
                frameStats = m_ctx->renderer->GetFrameStats();
                if (frameStats.presentIntervalAvgMs > kEpsilon)
                {
                    frameMsNow = frameStats.presentIntervalAvgMs;
                    fpsNow = 1000.0f / frameMsNow;
                    hasRenderStats = true;
                }
                else if (frameStats.presentedFps > kEpsilon)
                {
                    fpsNow = frameStats.presentedFps;
                    frameMsNow = 1000.0f / fpsNow;
                    hasRenderStats = true;
                }

                renderSkipPercent = frameStats.skippedBeginFramePercent;
            }

            Runtime::ProfilerManager& profiler = Runtime::ProfilerManager::Get();
            if (profiler.HasFrameData())
            {
                const Runtime::FrameProfileData& frameProfile = profiler.GetLatestFrameData();
                cpuMsNow = std::max(frameProfile.frameTimeMs, 0.0f);
                if (cpuMsNow > 0.1f)
                {
                    uncappedFrameMsNow = cpuMsNow;
                    uncappedFpsNow = 1000.0f / uncappedFrameMsNow;
                }

                for (const Runtime::ProfileSample& sample : frameProfile.gpuSamples)
                {
                    if (sample.name == "Frame")
                    {
                        gpuMsNow = std::max(sample.durationMs, 0.0f);
                        hasGpuFrameTime = true;
                        break;
                    }
                }

                if (!hasGpuFrameTime)
                {
                    f32 maxGpuSampleMs = 0.0f;
                    for (const Runtime::ProfileSample& sample : frameProfile.gpuSamples)
                    {
                        maxGpuSampleMs = std::max(maxGpuSampleMs, sample.durationMs);
                    }

                    if (maxGpuSampleMs > 0.0f)
                    {
                        gpuMsNow = maxGpuSampleMs;
                        hasGpuFrameTime = true;
                    }
                }
            }

            static constexpr f32 kTimingSmoothingAlpha = 0.15f;
            if (!s_cpuMsInitialized)
            {
                s_cpuMsSmoothed = cpuMsNow;
                s_cpuMsInitialized = true;
            }
            else
            {
                s_cpuMsSmoothed += (cpuMsNow - s_cpuMsSmoothed) * kTimingSmoothingAlpha;
            }

            if (hasGpuFrameTime)
            {
                if (!s_gpuMsInitialized)
                {
                    s_gpuMsSmoothed = gpuMsNow;
                    s_gpuMsInitialized = true;
                }
                else
                {
                    s_gpuMsSmoothed += (gpuMsNow - s_gpuMsSmoothed) * kTimingSmoothingAlpha;
                }
            }

            ImGui::Text("FPS: %.1f", fpsNow);
            if (m_preferences.showUncappedFps)
            {
                ImGui::Text("Uncapped FPS: %.1f", uncappedFpsNow);
            }
            ImGui::Text("Frame: %.2f ms", frameMsNow);
            ImGui::Text("CPU Time: %.2f ms", s_cpuMsSmoothed);
            if (s_gpuMsInitialized)
            {
                ImGui::Text("GPU Time: %.2f ms", s_gpuMsSmoothed);
            }
            else
            {
                ImGui::TextDisabled("GPU Time: n/a");
            }

            if (hasRenderStats)
            {
                ImGui::Text("Render Skip: %.1f%%", renderSkipPercent);
            }
        }

        if (m_preferences.showStats)
        {
            u32 entityCount = 0;
            if (m_ctx->registry != nullptr)
            {
                entityCount = CountEntities(*m_ctx->registry);
            }

            u32 drawCallCount = 0;
            u32 batchCount = 0;
            u32 logicalDrawCount = 0;
            u32 sceneItemCount = 0;
            if (m_ctx->renderer != nullptr)
            {
                drawCallCount = m_ctx->renderer->GetLastFrameDrawCallCount();
                batchCount = m_ctx->renderer->GetLastFrameBatchCount();
                logicalDrawCount = m_ctx->renderer->GetLastFrameLogicalDrawCount();
                sceneItemCount = m_ctx->renderer->GetLastFrameSceneItemCount();
            }

            ImGui::Separator();
            ImGui::Text("Entities: %u", entityCount);
            ImGui::Text("Viewport: %.0f x %.0f", m_state.viewportWidth, m_state.viewportHeight);
            ImGui::Text("Main Scene Commands (Last Frame): %u", drawCallCount);
            ImGui::Text("Main Scene Logical Draws: %u", logicalDrawCount);
            ImGui::Text("Submitted Scene Items: %u", sceneItemCount);
            ImGui::Text("Scene Batch Groups: %u", batchCount);

            if (m_state.HasSelection())
            {
                ImGui::Text("Selected: %u (gen %u)",
                            m_state.selectedEntity.index,
                            m_state.selectedEntity.generation);
                if (m_state.HasSubMeshSelection())
                {
                    ImGui::Text("SubMesh: %u", m_state.selectedSubMeshIndex);
                }
            }
            else
            {
                ImGui::Text("Selected: none");
            }
        }
    }
    ImGui::End();
}

// ── DockSpace ───────────────────────────────────────────────────────────────

void EditorApp::BeginDockSpace()
{
    ImGuiWindowFlags windowFlags =
        ImGuiWindowFlags_MenuBar |
        ImGuiWindowFlags_NoDocking |
        ImGuiWindowFlags_NoTitleBar |
        ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoBringToFrontOnFocus |
        ImGuiWindowFlags_NoNavFocus;

    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);
    ImGui::SetNextWindowViewport(viewport->ID);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::Begin("EditorDockSpace", nullptr, windowFlags);
    ImGui::PopStyleVar(3);

    ImGuiID dockspaceId = ImGui::GetID("EditorDockSpaceID");

    if (ImGui::DockBuilderGetNode(dockspaceId) == nullptr)
    {
        ImGui::DockBuilderRemoveNode(dockspaceId);
        ImGui::DockBuilderAddNode(dockspaceId, ImGuiDockNodeFlags_DockSpace);
        ImGui::DockBuilderSetNodeSize(dockspaceId, viewport->WorkSize);

        ImGuiID dockMain = dockspaceId;
        ImGuiID dockLeft   = ImGui::DockBuilderSplitNode(dockMain, ImGuiDir_Left,  0.20f, nullptr, &dockMain);
        ImGuiID dockRight  = ImGui::DockBuilderSplitNode(dockMain, ImGuiDir_Right, 0.25f, nullptr, &dockMain);
        ImGuiID dockBottom = ImGui::DockBuilderSplitNode(dockMain, ImGuiDir_Down,  0.25f, nullptr, &dockMain);

        ImGui::DockBuilderDockWindow(kHierarchyWindowName, dockLeft);
        ImGui::DockBuilderDockWindow(kViewportWindowName,  dockMain);
        ImGui::DockBuilderDockWindow(kInspectorWindowName, dockRight);
        ImGui::DockBuilderDockWindow(kMaterialEditorWindowName, dockRight);
        ImGui::DockBuilderDockWindow(kRenderSettingsWindowName, dockRight);
        ImGui::DockBuilderDockWindow(kPostProcessSettingsWindowName, dockRight);
        ImGui::DockBuilderDockWindow(kConsoleWindowName,   dockBottom);
        ImGui::DockBuilderDockWindow(kAssetBrowserWindowName, dockBottom);
        ImGui::DockBuilderDockWindow(kImportSettingsWindowName, dockRight);
        ImGui::DockBuilderDockWindow(kProfilerWindowName, dockBottom);

        ImGui::DockBuilderFinish(dockspaceId);
    }

    ImGui::DockSpace(dockspaceId, ImVec2(0.0f, 0.0f),
                     ImGuiDockNodeFlags_PassthruCentralNode);
}

// ── Menu Bar ────────────────────────────────────────────────────────────────

void EditorApp::DrawMenuBar()
{
    if (!ImGui::BeginMenuBar())
    {
        return;
    }

    if (ImGui::BeginMenu("File"))
    {
        if (ImGui::MenuItem("New Scene"))
        {
            CreateNewEmptyScene();
        }
        if (ImGui::MenuItem("Open Scene...", "Ctrl+O"))
        {
            std::vector<std::string> paths;
            if (OpenNativeOpenFileDialog(
                    "Open Scene",
                    "Genesis Scene (*.gscene;*.genscene)|*.gscene;*.genscene|All Files (*.*)|*.*",
                    false,
                    paths) &&
                !paths.empty())
            {
                static_cast<void>(OpenSceneFromPath(paths[0].c_str()));
            }
        }
        if (ImGui::BeginMenu("Open Recent"))
        {
            if (m_recentScenes.empty())
            {
                ImGui::TextDisabled("No recent scenes");
            }
            else
            {
                for (const std::string& recentPath : m_recentScenes)
                {
                    if (ImGui::MenuItem(recentPath.c_str()))
                    {
                        static_cast<void>(OpenSceneFromPath(recentPath.c_str()));
                    }
                }
                ImGui::Separator();
                if (ImGui::MenuItem("Clear Recent"))
                {
                    m_recentScenes.clear();
                    SaveRecentScenes();
                }
            }
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("Save Scene"))
        {
            static_cast<void>(SaveCurrentScene());
        }
        if (ImGui::MenuItem("Save Scene As...", "Ctrl+Shift+S"))
        {
            std::string savePath;
            if (OpenNativeSaveFileDialog(
                    "Save Scene As",
                    "Genesis Scene (*.gscene)|*.gscene|All Files (*.*)|*.*",
                    "gscene",
                    savePath))
            {
                static_cast<void>(SaveSceneToPath(savePath.c_str()));
            }
        }
        if (ImGui::MenuItem("Import Assets..."))
        {
            static_cast<void>(ImportAssetsToDirectory(m_ProjectAssetsRoot));
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Quit", "Alt+F4"))
        {
            RequestQuit();
        }
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Edit"))
    {
        if (ImGui::MenuItem("Undo", "Ctrl+Z", false, m_undoRedo.CanUndo()))
        {
            m_undoRedo.Undo();
        }
        if (ImGui::MenuItem("Redo", "Ctrl+Y", false, m_undoRedo.CanRedo()))
        {
            m_undoRedo.Redo();
        }
        if (ImGui::MenuItem(
                "Duplicate",
                "Ctrl+D",
                false,
                m_ctx != nullptr && m_ctx->registry != nullptr && m_state.HasSelection()))
        {
            DuplicateSelectedEntity();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Preferences"))
        {
            s_showPreferences = true;
        }
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Entity"))
    {
        if (ImGui::MenuItem(
                "Create Prefab From Selection",
                nullptr,
                false,
                m_ctx != nullptr && m_ctx->registry != nullptr && m_state.HasSelection()))
        {
            static_cast<void>(CreatePrefabFromSelectedEntity(m_ProjectAssetsRoot / "Prefabs"));
        }
        ImGui::Separator();

        if (ImGui::BeginMenu("Create"))
        {
            if (ImGui::MenuItem("Empty"))
            {
                CreateEmptyEntity();
            }
            ImGui::EndMenu();
        }

        if (ImGui::BeginMenu("Primitive Shapes"))
        {
            if (ImGui::MenuItem("Cube"))     { CreatePrimitiveEntity(static_cast<i32>(Scene::MeshGeometryType::Cube)); }
            if (ImGui::MenuItem("Plane"))    { CreatePrimitiveEntity(static_cast<i32>(Scene::MeshGeometryType::Plane)); }
            if (ImGui::MenuItem("Sphere"))   { CreatePrimitiveEntity(static_cast<i32>(Scene::MeshGeometryType::Sphere)); }
            if (ImGui::MenuItem("Cylinder")) { CreatePrimitiveEntity(static_cast<i32>(Scene::MeshGeometryType::Cylinder)); }
            if (ImGui::MenuItem("Cone"))     { CreatePrimitiveEntity(static_cast<i32>(Scene::MeshGeometryType::Cone)); }
            if (ImGui::MenuItem("Capsule"))  { CreatePrimitiveEntity(static_cast<i32>(Scene::MeshGeometryType::Capsule)); }
            if (ImGui::MenuItem("Grid"))     { CreatePrimitiveEntity(static_cast<i32>(Scene::MeshGeometryType::Grid)); }
            ImGui::EndMenu();
        }

        if (ImGui::BeginMenu("Light Types"))
        {
            if (ImGui::MenuItem("Directional Light")) { CreateDirectionalLightEntity(); }
            if (ImGui::MenuItem("Point Light"))       { CreatePointLightEntity(); }
            if (ImGui::MenuItem("Spot Light"))        { CreateSpotLightEntity(); }
            if (ImGui::MenuItem("Skylight"))          { CreateSkylightEntity(); }
            if (ImGui::MenuItem("Skybox"))            { CreateSkyboxEntity(); }
            ImGui::EndMenu();
        }

        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Play"))
    {
        const bool isPlaying = (m_state.mode == EditorMode::Play);
        const bool isPaused = (m_state.simClockState == SimulationClockState::Paused);
        const bool canStep = isPaused || (m_state.simClockState == SimulationClockState::Stepping);
        if (ImGui::MenuItem(isPlaying ? "Stop" : "Play"))
        {
            if (isPlaying)
            {
                ExitPlayMode();
            }
            else
            {
                EnterPlayMode();
            }
        }

        if (isPlaying)
        {
            if (ImGui::MenuItem(isPaused ? "Resume" : "Pause"))
            {
                if (isPaused)
                {
                    ResumePlayMode();
                }
                else
                {
                    PausePlayMode();
                }
            }

            if (ImGui::MenuItem("Step", nullptr, false, canStep))
            {
                StepPlayMode();
            }
        }
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("View"))
    {
        ImGui::MenuItem(kHierarchyWindowName, nullptr, &m_showHierarchyPanel);
        ImGui::MenuItem(kInspectorWindowName, nullptr, &m_showInspectorPanel);
        ImGui::MenuItem(kViewportWindowName, nullptr, &m_showViewportPanel);
        ImGui::MenuItem(kConsoleWindowName, nullptr, &m_showConsolePanel);
        ImGui::MenuItem(kAssetBrowserWindowName, nullptr, &m_showAssetBrowserPanel);
        ImGui::MenuItem(kMaterialEditorWindowName, nullptr, &m_showMaterialEditorPanel);
        ImGui::MenuItem(kRenderSettingsWindowName, nullptr, &m_showRenderSettingsPanel);
        ImGui::MenuItem(kPostProcessSettingsWindowName, nullptr, &m_showPostProcessSettingsPanel);
        ImGui::MenuItem(kImportSettingsWindowName, nullptr, &m_showImportSettingsPanel);
        ImGui::MenuItem(kProfilerWindowName, nullptr, &m_showProfilerPanel);

        ImGui::Separator();
        if (ImGui::BeginMenu("Debug Views"))
        {
            ImGui::TextDisabled("Viewport Buffer Preview");

            const auto selectBuffer = [this](Render::EditorViewportDebugView view)
            {
                m_viewportDebugView = view;
            };

            if (ImGui::MenuItem("Scene Color", nullptr, m_viewportDebugView == Render::EditorViewportDebugView::SceneColor))
            {
                selectBuffer(Render::EditorViewportDebugView::SceneColor);
            }
            if (ImGui::MenuItem("HDR Scene", nullptr, m_viewportDebugView == Render::EditorViewportDebugView::HdrScene))
            {
                selectBuffer(Render::EditorViewportDebugView::HdrScene);
            }
            if (ImGui::MenuItem("Depth", nullptr, m_viewportDebugView == Render::EditorViewportDebugView::Depth))
            {
                selectBuffer(Render::EditorViewportDebugView::Depth);
            }
            ImGui::BeginDisabled(true);
            ImGui::MenuItem("GBuffer: Albedo + AO (Unavailable)", nullptr, false, false);
            ImGui::MenuItem("GBuffer: Normal (Unavailable)", nullptr, false, false);
            ImGui::MenuItem("GBuffer: Metallic (Unavailable)", nullptr, false, false);
            ImGui::MenuItem("GBuffer: Roughness (Unavailable)", nullptr, false, false);
            ImGui::MenuItem("GBuffer: Emissive (Unavailable)", nullptr, false, false);
            ImGui::EndDisabled();
            if (ImGui::MenuItem("SSAO Raw", nullptr, m_viewportDebugView == Render::EditorViewportDebugView::SSAORaw))
            {
                selectBuffer(Render::EditorViewportDebugView::SSAORaw);
            }
            if (ImGui::MenuItem("SSAO Blur", nullptr, m_viewportDebugView == Render::EditorViewportDebugView::SSAOBlur))
            {
                selectBuffer(Render::EditorViewportDebugView::SSAOBlur);
            }
            if (ImGui::MenuItem("Bloom", nullptr, m_viewportDebugView == Render::EditorViewportDebugView::Bloom))
            {
                selectBuffer(Render::EditorViewportDebugView::Bloom);
            }
            if (ImGui::MenuItem("Bloom Texture", nullptr, m_viewportDebugView == Render::EditorViewportDebugView::BloomTexture))
            {
                selectBuffer(Render::EditorViewportDebugView::BloomTexture);
            }
            if (ImGui::MenuItem("Selection Edge", nullptr, m_viewportDebugView == Render::EditorViewportDebugView::SelectionEdge))
            {
                selectBuffer(Render::EditorViewportDebugView::SelectionEdge);
            }

            ImGui::Separator();
            ImGui::TextDisabled("Selection Debug");

            const Render::EditorSelectionDebugView activeSelectionDebug = m_selectionSystem.DebugView();
            bool showIdBuffer = (activeSelectionDebug == Render::EditorSelectionDebugView::IdBuffer);
            bool showMask = (activeSelectionDebug == Render::EditorSelectionDebugView::Mask);

            if (ImGui::MenuItem("Selection ID Buffer", "F9", showIdBuffer))
            {
                m_selectionSystem.ToggleIdBufferDebug();
            }
            if (ImGui::MenuItem("Selection Mask", "F10", showMask))
            {
                m_selectionSystem.ToggleMaskDebug();
            }

            ImGui::EndMenu();
        }
        ImGui::EndMenu();
    }

    ImGui::EndMenuBar();
}

// ── Shortcuts ───────────────────────────────────────────────────────────────

void EditorApp::ProcessShortcuts()
{
    if (m_ctx == nullptr)
    {
        return;
    }

    const Platform::Input& input = m_ctx->GetInput();

    const ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput)
    {
        return;
    }

    const bool ctrl  = input.IsPhysicalKeyDown(Platform::Key::LeftControl) ||
                       input.IsPhysicalKeyDown(Platform::Key::RightControl) ||
                       input.IsPhysicalKeyDown(Platform::Key::LeftSuper) ||
                       input.IsPhysicalKeyDown(Platform::Key::RightSuper);
    const bool shift = input.IsPhysicalKeyDown(Platform::Key::LeftShift) ||
                       input.IsPhysicalKeyDown(Platform::Key::RightShift);

    // Ctrl+Z: Undo (layout-aware letter).
    if (ctrl && input.IsLayoutLetterPressed('z'))
    {
        if (shift)
        {
            m_undoRedo.Redo();
        }
        else
        {
            m_undoRedo.Undo();
        }
    }

    // Ctrl+Y: Redo (layout-aware letter).
    if (ctrl && input.IsLayoutLetterPressed('y'))
    {
        m_undoRedo.Redo();
    }

    // Ctrl+D: Duplicate selected entity (layout-aware letter).
    if (ctrl && input.IsLayoutLetterPressed('d'))
    {
        DuplicateSelectedEntity();
    }

    // Ctrl+O: Open scene (layout-aware letter).
    if (ctrl && input.IsLayoutLetterPressed('o'))
    {
        std::vector<std::string> paths;
        if (OpenNativeOpenFileDialog(
                "Open Scene",
                "Genesis Scene (*.gscene;*.genscene)|*.gscene;*.genscene|All Files (*.*)|*.*",
                false,
                paths) &&
            !paths.empty())
        {
            static_cast<void>(OpenSceneFromPath(paths[0].c_str()));
        }
    }

    // Ctrl+Shift+S: Save Scene As (layout-aware letter).
    if (ctrl && shift && input.IsLayoutLetterPressed('s'))
    {
        std::string savePath;
        if (OpenNativeSaveFileDialog(
                "Save Scene As",
                "Genesis Scene (*.gscene)|*.gscene|All Files (*.*)|*.*",
                "gscene",
                savePath))
        {
            static_cast<void>(SaveSceneToPath(savePath.c_str()));
        }
    }

    // Gizmo shortcuts (only when viewport is focused and not in text input).
    if (m_state.viewportFocused && !io.WantTextInput)
    {
        if (input.IsLayoutLetterPressed('w'))
        {
            m_state.gizmoOp = GizmoOperation::Translate;
        }
        if (input.IsLayoutLetterPressed('e'))
        {
            m_state.gizmoOp = GizmoOperation::Rotate;
        }
        if (input.IsLayoutLetterPressed('r'))
        {
            m_state.gizmoOp = GizmoOperation::Scale;
        }

        // F: Focus on selected entity.
        if (input.IsLayoutLetterPressed('f') && m_state.HasSelection())
        {
            if (m_ctx->registry != nullptr)
            {
                const auto* transform =
                    m_ctx->registry->TryGetComponent<Scene::TransformComponent>(
                        m_state.selectedEntity);
                if (transform != nullptr)
                {
                    Vec3 target = transform->worldMatrix.GetTranslation();
                    m_camera.FocusOn(target, 5.0f);
                }
            }
        }

        if (input.IsPhysicalKeyPressed(Platform::Key::F9))
        {
            m_selectionSystem.ToggleIdBufferDebug();
        }

        if (input.IsPhysicalKeyPressed(Platform::Key::F10))
        {
            m_selectionSystem.ToggleMaskDebug();
        }

        if (input.IsPhysicalKeyPressed(Platform::Key::F11))
        {
            m_selectionSystem.ToggleProjectedAabbs();
        }
    }
}

void EditorApp::CreateNewEmptyScene()
{
    if (m_ctx == nullptr || m_ctx->registry == nullptr || m_ctx->systemAllocator == nullptr)
    {
        return;
    }

    if (m_state.mode == EditorMode::Play)
    {
        ExitPlayMode();
    }

    ClearRegistryEntities(*m_ctx->registry, m_ctx->systemAllocator);
    m_state.ClearSelection();
    m_selectionSystem.Clear();
    m_subMeshProxyStore.Clear();
    m_undoRedo.Clear();
    m_currentScenePath.clear();
    m_hasSnapshot = false;

    if (m_hasDefaultSceneCameraState)
    {
        ApplyEditorCameraState(m_defaultSceneCameraState);
    }

    GEN_LOG_INFO(kLogCategory, "[EditorApp] Created new empty scene");
}

bool EditorApp::OpenSceneFromPath(const char* scenePath)
{
    if (scenePath == nullptr || scenePath[0] == '\0' ||
        m_ctx == nullptr || m_ctx->registry == nullptr || m_ctx->systemAllocator == nullptr)
    {
        return false;
    }

    Scene::World loadWorld(m_ctx->systemAllocator, "EditorOpenWorld");
    Scene::SceneSerializer serializer(m_ctx->systemAllocator);
    auto loadResult = serializer.LoadWorld(loadWorld, StringView(scenePath));
    if (loadResult.IsError())
    {
        GEN_LOG_ERROR(
            kLogCategory,
            "[EditorApp] Failed to open scene: %s (error=%u)",
            scenePath,
            static_cast<u32>(loadResult.Error()));
        return false;
    }

    if (m_state.mode == EditorMode::Play)
    {
        ExitPlayMode();
    }

    ECS::Registry& dst = *m_ctx->registry;
    ECS::Registry& src = loadWorld.GetRegistry();

    ClearRegistryEntities(dst, m_ctx->systemAllocator);
    CopyRegistryToRegistry(src, dst, m_ctx->systemAllocator);

    m_state.ClearSelection();
    m_selectionSystem.Clear();
    m_subMeshProxyStore.Clear();
    m_undoRedo.Clear();
    m_hasSnapshot = false;

    m_currentScenePath = scenePath;
    NormalizeSlashes(m_currentScenePath);
    AddRecentScene(m_currentScenePath.c_str());

    if (!LoadSceneCameraStateFromPath(m_currentScenePath.c_str()))
    {
        GEN_LOG_INFO(kLogCategory,
                     "[EditorApp] No saved editor camera state for scene: %s",
                     m_currentScenePath.c_str());
    }

    GEN_LOG_INFO(kLogCategory, "[EditorApp] Opened scene: %s", m_currentScenePath.c_str());
    return true;
}

bool EditorApp::IsProtectedDefaultScenePath(const char* scenePath) const
{
    if (scenePath == nullptr || scenePath[0] == '\0')
    {
        return false;
    }

    std::error_code ec;
    const std::filesystem::path inputPath = std::filesystem::absolute(scenePath, ec);
    if (ec)
    {
        return false;
    }

    const std::filesystem::path defaultPath = std::filesystem::absolute(m_ProjectRoot / "default.gscene", ec);
    if (ec)
    {
        return false;
    }

    std::string inputNorm = inputPath.lexically_normal().string();
    std::string defaultNorm = defaultPath.lexically_normal().string();
    NormalizeSlashes(inputNorm);
    NormalizeSlashes(defaultNorm);
    std::transform(inputNorm.begin(), inputNorm.end(), inputNorm.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    std::transform(defaultNorm.begin(), defaultNorm.end(), defaultNorm.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return inputNorm == defaultNorm;
}

bool EditorApp::SaveSceneToPath(const char* scenePath)
{
    if (scenePath == nullptr || scenePath[0] == '\0' ||
        m_ctx == nullptr || m_ctx->registry == nullptr || m_ctx->systemAllocator == nullptr)
    {
        return false;
    }

    if (IsProtectedDefaultScenePath(scenePath))
    {
        GEN_LOG_WARN(kLogCategory,
                     "[EditorApp] Refusing to overwrite protected default scene: %s",
                     scenePath);
        return false;
    }

    Scene::World tempWorld(m_ctx->systemAllocator, "EditorSaveWorld");
    ECS::Registry& src = *m_ctx->registry;
    ECS::Registry& dst = tempWorld.GetRegistry();
    CopyRegistryToRegistry(src, dst, m_ctx->systemAllocator);

    Scene::SceneSerializer serializer(m_ctx->systemAllocator);
    auto result = serializer.SaveWorld(tempWorld, StringView(scenePath));
    if (result.IsError())
    {
        GEN_LOG_ERROR(kLogCategory, "[EditorApp] Failed to save scene: %s", scenePath);
        return false;
    }

    m_currentScenePath = scenePath;
    NormalizeSlashes(m_currentScenePath);
    AddRecentScene(m_currentScenePath.c_str());

    if (!SaveSceneCameraStateToPath(m_currentScenePath.c_str()))
    {
        GEN_LOG_WARN(kLogCategory,
                     "[EditorApp] Failed to save editor camera state for scene: %s",
                     m_currentScenePath.c_str());
    }

    GEN_LOG_INFO(kLogCategory, "[EditorApp] Saved scene: %s", m_currentScenePath.c_str());
    return true;
}

bool EditorApp::SaveCurrentScene()
{
    if (!m_currentScenePath.empty())
    {
        if (IsProtectedDefaultScenePath(m_currentScenePath.c_str()))
        {
            std::string savePath;
            if (!OpenNativeSaveFileDialog(
                    "Save Scene As",
                    "Genesis Scene (*.gscene)|*.gscene|All Files (*.*)|*.*",
                    "gscene",
                    savePath))
            {
                return false;
            }
            return SaveSceneToPath(savePath.c_str());
        }

        return SaveSceneToPath(m_currentScenePath.c_str());
    }

    std::string savePath;
    if (!OpenNativeSaveFileDialog(
            "Save Scene",
            "Genesis Scene (*.gscene)|*.gscene|All Files (*.*)|*.*",
            "gscene",
            savePath))
    {
        return false;
    }

    return SaveSceneToPath(savePath.c_str());
}

bool EditorApp::CreatePrefabFromSelectedEntity(const std::filesystem::path& destinationDirectory)
{
    if (m_ctx == nullptr || m_ctx->registry == nullptr || m_ctx->systemAllocator == nullptr || !m_state.HasSelection())
    {
        return false;
    }

    ECS::Registry& sourceRegistry = *m_ctx->registry;
    if (!sourceRegistry.IsAlive(m_state.selectedEntity))
    {
        return false;
    }

    std::error_code ec;
    std::filesystem::create_directories(destinationDirectory, ec);
    if (ec)
    {
        GEN_LOG_ERROR(kLogCategory,
                      "[EditorApp] Failed to create prefab directory: %s",
                      destinationDirectory.string().c_str());
        return false;
    }

    char selectedName[64] = {};
    BuildEntityDisplayName(m_state.selectedEntity, sourceRegistry, selectedName, sizeof(selectedName));
    const std::filesystem::path prefabPath = BuildUniquePrefabPath(destinationDirectory, selectedName);
    if (prefabPath.empty())
    {
        GEN_LOG_ERROR(kLogCategory,
                      "[EditorApp] Failed to allocate unique prefab name in: %s",
                      destinationDirectory.string().c_str());
        return false;
    }

    Scene::World prefabWorld(m_ctx->systemAllocator, "PrefabSaveWorld");
    CopyEntitySubtreeToRegistry(sourceRegistry, m_state.selectedEntity, prefabWorld.GetRegistry(), m_ctx->systemAllocator);

    Scene::SceneSerializer serializer(m_ctx->systemAllocator);
    const std::string prefabPathString = prefabPath.generic_string();
    auto result = serializer.SaveWorld(prefabWorld, StringView(prefabPathString.c_str()));
    if (result.IsError())
    {
        GEN_LOG_ERROR(kLogCategory, "[EditorApp] Failed to save prefab: %s", prefabPathString.c_str());
        return false;
    }

    m_assetBrowserPanel.Refresh();
    GEN_LOG_INFO(kLogCategory, "[EditorApp] Saved prefab: %s", prefabPathString.c_str());
    return true;
}

void EditorApp::DuplicateSelectedEntity()
{
    if (m_ctx == nullptr || m_ctx->registry == nullptr || !m_state.HasSelection())
    {
        return;
    }

    ECS::Entity src = m_state.selectedEntity;
    ECS::Entity duplicated = DuplicateEntity(*m_ctx->registry, src);
    if (!duplicated.IsValid())
    {
        return;
    }

    char sourceName[64] = {};
    BuildEntityDisplayName(src, *m_ctx->registry, sourceName, sizeof(sourceName));

    char baseName[64] = {};
    std::snprintf(baseName, sizeof(baseName), "%s", sourceName);
    const usize sourceLen = std::strlen(sourceName);
    if (sourceLen > 4)
    {
        const char* open = std::strrchr(sourceName, '(');
        const char* close = std::strrchr(sourceName, ')');
        if (open != nullptr && close != nullptr && close > open && close[1] == '\0' &&
            open > sourceName && *(open - 1) == ' ')
        {
            bool numericSuffix = true;
            for (const char* p = open + 1; p < close; ++p)
            {
                if (*p < '0' || *p > '9')
                {
                    numericSuffix = false;
                    break;
                }
            }

            if (numericSuffix)
            {
                const usize baseLen = static_cast<usize>((open - 1) - sourceName);
                const usize copyLen = (baseLen < sizeof(baseName) - 1) ? baseLen : sizeof(baseName) - 1;
                std::memcpy(baseName, sourceName, copyLen);
                baseName[copyLen] = '\0';
            }
        }
    }

    AssignUniqueEntityName(duplicated, *m_ctx->registry, baseName);

    m_state.selectedEntity = duplicated;
    GEN_LOG_INFO(kLogCategory,
                 "[EditorApp] Duplicated entity %u -> %u",
                 src.index,
                 duplicated.index);
}

void EditorApp::CreateEmptyEntity()
{
    if (m_ctx == nullptr || m_ctx->registry == nullptr)
    {
        return;
    }

    ECS::Entity e = m_ctx->registry->CreateEntity();
    m_ctx->registry->AddComponent<Scene::TransformComponent>(e);
    AssignUniqueEntityName(e, *m_ctx->registry, "Entity");
    m_state.selectedEntity = e;
}

void EditorApp::CreatePrimitiveEntity(i32 primitiveTypeRaw)
{
    if (m_ctx == nullptr || m_ctx->registry == nullptr)
    {
        return;
    }

    Scene::MeshGeometryType type = static_cast<Scene::MeshGeometryType>(primitiveTypeRaw);
    ECS::Entity e = ::Genesis::Editor::CreatePrimitiveEntity(*m_ctx->registry, type);
    m_state.selectedEntity = e;
}

void EditorApp::CreateDirectionalLightEntity()
{
    if (m_ctx == nullptr || m_ctx->registry == nullptr)
    {
        return;
    }

    ECS::Entity e = m_ctx->registry->CreateEntity();
    m_ctx->registry->AddComponent<Scene::TransformComponent>(e);
    m_ctx->registry->AddComponent<Scene::DirectionalLightComponent>(e);
    AssignUniqueEntityName(e, *m_ctx->registry, "Directional Light");
    m_state.selectedEntity = e;
}

void EditorApp::CreatePointLightEntity()
{
    if (m_ctx == nullptr || m_ctx->registry == nullptr)
    {
        return;
    }

    ECS::Entity e = m_ctx->registry->CreateEntity();
    m_ctx->registry->AddComponent<Scene::TransformComponent>(e);
    m_ctx->registry->AddComponent<Scene::PointLightComponent>(e);
    AssignUniqueEntityName(e, *m_ctx->registry, "Point Light");
    m_state.selectedEntity = e;
}

void EditorApp::CreateSpotLightEntity()
{
    if (m_ctx == nullptr || m_ctx->registry == nullptr)
    {
        return;
    }

    ECS::Entity e = m_ctx->registry->CreateEntity();
    m_ctx->registry->AddComponent<Scene::TransformComponent>(e);
    m_ctx->registry->AddComponent<Scene::SpotLightComponent>(e);
    AssignUniqueEntityName(e, *m_ctx->registry, "Spot Light");
    m_state.selectedEntity = e;
}

void EditorApp::CreateSkylightEntity()
{
    if (m_ctx == nullptr || m_ctx->registry == nullptr)
    {
        return;
    }

    ECS::Entity e = m_ctx->registry->CreateEntity();
    m_ctx->registry->AddComponent<Scene::TransformComponent>(e);
    m_ctx->registry->AddComponent<Scene::SkylightComponent>(e);
    AssignUniqueEntityName(e, *m_ctx->registry, "Skylight");
    m_state.selectedEntity = e;
}

void EditorApp::CreateSkyboxEntity()
{
    if (m_ctx == nullptr || m_ctx->registry == nullptr)
    {
        return;
    }

    ECS::Entity e = m_ctx->registry->CreateEntity();
    m_ctx->registry->AddComponent<Scene::TransformComponent>(e);
    m_ctx->registry->AddComponent<Scene::SkyboxComponent>(e);
    AssignUniqueEntityName(e, *m_ctx->registry, "Skybox");
    m_state.selectedEntity = e;
}

bool EditorApp::ImportAssetsToDirectory(const std::filesystem::path& destinationDirectory)
{
    std::vector<std::string> selectedFiles;
    if (!OpenNativeOpenFileDialog(
            "Import Assets",
            "Supported Assets|*.png;*.jpg;*.jpeg;*.tga;*.bmp;*.gltf;*.glb;*.fbx;*.obj;*.dae;*.3ds;*.ply;*.stl;*.x;*.blend;*.gmat|All Files (*.*)|*.*",
            true,
            selectedFiles))
    {
        return false;
    }

    std::error_code ec;
    std::filesystem::create_directories(destinationDirectory, ec);

    u32 importedCount = 0;
    for (const std::string& sourceFile : selectedFiles)
    {
        std::filesystem::path src(sourceFile);
        if (!std::filesystem::exists(src, ec))
        {
            continue;
        }

        std::filesystem::path dst = destinationDirectory / src.filename();
        ec.clear();
        std::filesystem::copy_file(src, dst, std::filesystem::copy_options::overwrite_existing, ec);
        if (ec)
        {
            continue;
        }

        ++importedCount;

        if (m_assetImporter != nullptr)
        {
            std::string dstString = dst.string();
            NormalizeSlashes(dstString);
            static_cast<void>(m_assetImporter->RequestReimport(
                StringView(dstString.c_str()),
                StringView(),
                Asset::GenaAssetType::Unknown));
        }
    }

    if (importedCount > 0)
    {
        m_assetBrowserPanel.Refresh();
        GEN_LOG_INFO(kLogCategory, "[EditorApp] Imported %u asset(s)", importedCount);
        return true;
    }

    return false;
}

void EditorApp::LoadRecentScenes()
{
    m_recentScenes.clear();

    std::FILE* file = nullptr;
    const std::string path = m_RecentScenesPath.string();
    fopen_s(&file, path.c_str(), "rb");
    if (file == nullptr)
    {
        return;
    }

    char line[2048]{};
    while (std::fgets(line, static_cast<int>(sizeof(line)), file) != nullptr)
    {
        usize len = std::strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r'))
        {
            line[--len] = '\0';
        }

        if (line[0] == '\0')
        {
            continue;
        }

        m_recentScenes.emplace_back(line);
        if (m_recentScenes.size() >= kMaxRecentScenes)
        {
            break;
        }
    }

    std::fclose(file);
}

void EditorApp::SaveRecentScenes() const
{
    std::FILE* file = nullptr;
    const std::string path = m_RecentScenesPath.string();
    fopen_s(&file, path.c_str(), "wb");
    if (file == nullptr)
    {
        return;
    }

    const usize count = std::min(m_recentScenes.size(), kMaxRecentScenes);
    for (usize i = 0; i < count; ++i)
    {
        std::fprintf(file, "%s\n", m_recentScenes[i].c_str());
    }

    std::fclose(file);
}

void EditorApp::AddRecentScene(const char* scenePath)
{
    if (scenePath == nullptr || scenePath[0] == '\0')
    {
        return;
    }

    std::string normalized(scenePath);
    NormalizeSlashes(normalized);

    m_recentScenes.erase(
        std::remove(m_recentScenes.begin(), m_recentScenes.end(), normalized),
        m_recentScenes.end());

    m_recentScenes.insert(m_recentScenes.begin(), normalized);
    if (m_recentScenes.size() > kMaxRecentScenes)
    {
        m_recentScenes.resize(kMaxRecentScenes);
    }

    SaveRecentScenes();
}

// ── Play Mode ───────────────────────────────────────────────────────────────

void EditorApp::EnterPlayMode()
{
    if (m_state.mode == EditorMode::Play)
    {
        return;
    }

    if (!BeginRuntimePlaySession())
    {
        GEN_LOG_ERROR(kLogCategory, "[EditorApp] Failed to enter play mode (runtime world boot failed)");
        return;
    }

    GEN_LOG_INFO(kLogCategory, "[EditorApp] Entering play mode");
    m_state.mode = EditorMode::Play;
    m_state.simClockState = SimulationClockState::Playing;
    m_playFixedAccumulator = 0.0;
    m_pendingStepTicks = 0;
}

void EditorApp::ExitPlayMode()
{
    if (m_state.mode != EditorMode::Play)
    {
        return;
    }

    GEN_LOG_INFO(kLogCategory, "[EditorApp] Exiting play mode");
    EndRuntimePlaySession();
    m_state.mode = EditorMode::Edit;
    m_state.simClockState = SimulationClockState::Stopped;
    m_playFixedAccumulator = 0.0;
    m_pendingStepTicks = 0;
}

bool EditorApp::BeginRuntimePlaySession()
{
    if (m_ctx == nullptr || m_ctx->systemAllocator == nullptr || m_editorRegistry == nullptr)
    {
        return false;
    }

    EndRuntimePlaySession();

    m_runtimeRegistry = new ECS::Registry(m_ctx->systemAllocator);
    CopyRegistryToRegistry(*m_editorRegistry, *m_runtimeRegistry, m_ctx->systemAllocator);

    // Deterministic startup order:
    // 1) Activate runtime world registry clone.
    // 2) Configure gameplay world dependencies.
    // 3) Bind action map/context.
    // 4) Dispatch OnBeginPlay.
    m_ctx->registry = m_runtimeRegistry;

    // Rebuild runtime action map at Play start to avoid stale/cleared bindings
    // across editor sessions and hot-reload style transitions.
    BuildDefaultRuntimeActionMap();

    m_gameplayWorld.Configure(m_runtimeRegistry, m_ctx->scheduler);
    m_gameplayWorld.SetInputActionMap(&m_runtimeActionMap);
    m_gameplayWorld.SetInputContext(StringId("Game"));

    if (m_characterControllerSystem != nullptr)
    {
        m_gameplayWorld.Subsystems().Register(m_characterControllerSystem);
    }
    if (m_abilitySystem != nullptr)
    {
        m_gameplayWorld.Subsystems().Register(m_abilitySystem);
    }
    if (m_luaScriptSystem != nullptr)
    {
        m_gameplayWorld.Subsystems().Register(m_luaScriptSystem);
    }
    m_gameplayWorld.BeginPlay();

    m_state.ClearSelection();
    m_selectionSystem.Clear();
    m_subMeshProxyStore.Clear();
    return true;
}

void EditorApp::EndRuntimePlaySession()
{
    m_gameplayWorld.EndPlay();

    if (m_ctx != nullptr)
    {
        m_ctx->registry = m_editorRegistry;
    }

    if (m_runtimeRegistry != nullptr)
    {
        delete m_runtimeRegistry;
        m_runtimeRegistry = nullptr;
    }
}

void EditorApp::BuildDefaultRuntimeActionMap()
{
    m_runtimeActionMap.actions.clear();
    m_runtimeActionMap.bindings.clear();
    m_runtimeActionMap.defaultContext = StringId("Game");

    auto addGameBinding = [this](StringId action,
                                 Platform::Key key,
                                 Gameplay::InputBindingType type,
                                 f32 scale)
    {
        // Register both scancode-based (layout-independent) and logical-key
        // bindings so gameplay controls remain functional across input backends.
        m_runtimeActionMap.bindings.push_back(Gameplay::InputActionBinding{
            .action = action,
            .context = StringId{},
            .key = key,
            .physicalKey = true,
            .type = type,
            .scale = scale,
        });
        m_runtimeActionMap.bindings.push_back(Gameplay::InputActionBinding{
            .action = action,
            .context = StringId{},
            .key = key,
            .physicalKey = false,
            .type = type,
            .scale = scale,
        });
    };

    m_runtimeActionMap.actions.push_back(Gameplay::InputActionDefinition{
        .action = StringId("Move.Forward"),
        .valueType = Gameplay::InputActionValueType::Axis1D,
        .deadZone = 0.05f,
    });
    m_runtimeActionMap.actions.push_back(Gameplay::InputActionDefinition{
        .action = StringId("Move.Right"),
        .valueType = Gameplay::InputActionValueType::Axis1D,
        .deadZone = 0.05f,
    });
    m_runtimeActionMap.actions.push_back(Gameplay::InputActionDefinition{
        .action = StringId("Jump"),
        .valueType = Gameplay::InputActionValueType::Button,
        .deadZone = 0.0f,
    });
    m_runtimeActionMap.actions.push_back(Gameplay::InputActionDefinition{
        .action = StringId("Interact"),
        .valueType = Gameplay::InputActionValueType::Button,
        .deadZone = 0.0f,
    });

    addGameBinding(StringId("Move.Forward"), Platform::Key::W, Gameplay::InputBindingType::AxisPositive, 1.0f);
    addGameBinding(StringId("Move.Forward"), Platform::Key::S, Gameplay::InputBindingType::AxisNegative, 1.0f);
    addGameBinding(StringId("Move.Right"), Platform::Key::D, Gameplay::InputBindingType::AxisPositive, 1.0f);
    addGameBinding(StringId("Move.Right"), Platform::Key::A, Gameplay::InputBindingType::AxisNegative, 1.0f);
    addGameBinding(StringId("Jump"), Platform::Key::Space, Gameplay::InputBindingType::Button, 1.0f);
    addGameBinding(StringId("Interact"), Platform::Key::E, Gameplay::InputBindingType::Button, 1.0f);
}

void EditorApp::PausePlayMode()
{
    if (m_state.mode != EditorMode::Play || m_state.simClockState != SimulationClockState::Playing)
    {
        return;
    }

    m_state.simClockState = SimulationClockState::Paused;
    m_playFixedAccumulator = 0.0;
    GEN_LOG_INFO(kLogCategory, "[EditorApp] Play mode paused");
}

void EditorApp::ResumePlayMode()
{
    if (m_state.mode != EditorMode::Play || m_state.simClockState != SimulationClockState::Paused)
    {
        return;
    }

    m_state.simClockState = SimulationClockState::Playing;
    m_playFixedAccumulator = 0.0;
    m_pendingStepTicks = 0;
    GEN_LOG_INFO(kLogCategory, "[EditorApp] Play mode resumed");
}

void EditorApp::StepPlayMode()
{
    if (m_state.mode != EditorMode::Play)
    {
        return;
    }
    if (m_state.simClockState != SimulationClockState::Paused
        && m_state.simClockState != SimulationClockState::Stepping)
    {
        return;
    }

    m_state.simClockState = SimulationClockState::Stepping;
    ++m_pendingStepTicks;
}

void EditorApp::SnapshotScene()
{
    if (m_ctx == nullptr || m_ctx->registry == nullptr || m_ctx->systemAllocator == nullptr)
    {
        return;
    }

    Scene::World tempWorld(m_ctx->systemAllocator, "SnapshotWorld");

    // Copy current registry entities into the temp world for serialization.
    ECS::Registry& src = *m_ctx->registry;
    ECS::Registry& dst = tempWorld.GetRegistry();
    CopyRegistryToRegistry(src, dst, m_ctx->systemAllocator);

    tempWorld.SetActive(true);

    Scene::SceneSerializer serializer(m_ctx->systemAllocator);
    auto result = serializer.SaveWorld(tempWorld, StringView(kSnapshotPath));
    if (result.IsOk())
    {
        m_hasSnapshot = true;
        GEN_LOG_INFO(kLogCategory, "[EditorApp] Scene snapshot saved");
    }
    else
    {
        GEN_LOG_ERROR(kLogCategory, "[EditorApp] Failed to save scene snapshot");
    }
}

void EditorApp::RestoreScene()
{
    if (!m_hasSnapshot || m_ctx == nullptr || m_ctx->registry == nullptr ||
        m_ctx->systemAllocator == nullptr)
    {
        return;
    }

    Scene::World loadWorld(m_ctx->systemAllocator, "RestoreWorld");
    Scene::SceneSerializer serializer(m_ctx->systemAllocator);

    auto loadResult = serializer.LoadWorld(loadWorld, StringView(kSnapshotPath));
    if (loadResult.IsError())
    {
        GEN_LOG_ERROR(kLogCategory, "[EditorApp] Failed to load scene snapshot");
        return;
    }

    // Clear existing registry and repopulate from snapshot.
    ECS::Registry& dst = *m_ctx->registry;
    ECS::Registry& src = loadWorld.GetRegistry();

    ClearRegistryEntities(dst, m_ctx->systemAllocator);
    CopyRegistryToRegistry(src, dst, m_ctx->systemAllocator);

    m_hasSnapshot = false;
    m_state.ClearSelection();
    m_selectionSystem.Clear();
    m_subMeshProxyStore.Clear();

    GEN_LOG_INFO(kLogCategory, "[EditorApp] Scene restored from snapshot");
}

} // namespace Genesis::Editor
