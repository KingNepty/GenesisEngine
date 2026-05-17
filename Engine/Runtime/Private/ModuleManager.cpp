/// @file ModuleManager.cpp
/// @brief Implementation of ModuleManager — engine subsystem lifecycle.
/// @details Initializes all systems in dependency order, populates EngineContext,
///          and shuts down in reverse order on cleanup.

#include <Genesis/Runtime/ModuleManager.h>
#include <Genesis/Runtime/EngineConfig.h>
#include <Genesis/Runtime/EngineContext.h>
#include <Genesis/Runtime/DebugOverlay.h>
#include <Genesis/Runtime/FlyCamera.h>

#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Log/Log.h>
#include <Genesis/Core/Memory/SystemAllocator.h>
#include <Genesis/Core/Memory/FrameAllocator.h>
#include <Genesis/Core/Containers/Array.h>
#include <Genesis/Core/Containers/HashMap.h>
#include <Genesis/Core/String/StringView.h>
#include <Genesis/Platform/Platform.h>
#include <Genesis/Platform/Window.h>
#include <Genesis/Platform/FileSystem.h>
#include <Genesis/JobSystem/JobSystem.h>
#include <Genesis/Renderer/Renderer.h>
#include <Genesis/Asset/AssetRegistry.h>
#include <Genesis/Asset/AssetLoader.h>
#include <Genesis/Asset/GenaFormat.h>
#include <Genesis/Asset/MeshPrimitives.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/ECS/SystemScheduler.h>
#include <Genesis/Scene/CameraSystem.h>
#include <Genesis/Scene/World.h>
#include <Genesis/Scene/SceneSerializer.h>
#include <Genesis/Scene/TransformSystem.h>
#include <Genesis/Scene/ActiveComponent.h>
#include <Genesis/Scene/CameraComponent.h>
#include <Genesis/Scene/MeshComponent.h>
#include <Genesis/Scene/MaterialComponent.h>
#include <Genesis/Scene/LightComponent.h>
#include <Genesis/Scene/ParticleSystemComponent.h>
#include <Genesis/Scene/RenderSettingsComponent.h>
#include <Genesis/Scene/PostProcessSettingsComponent.h>
#include <Genesis/Scene/SkeletalAnimationComponent.h>
#include <Genesis/Scene/TerrainComponent.h>

#include <cstdlib>
#include <thread>
#include <cstring>
#include <filesystem>
#include <vector>

namespace Genesis::Runtime
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Core;

[[nodiscard]] std::filesystem::path DetectProjectRootPath()
{
    std::error_code ec;
    std::filesystem::path current = std::filesystem::current_path(ec);
    if (ec)
    {
        return {};
    }

    while (!current.empty())
    {
        const bool hasCMake = std::filesystem::exists(current / "CMakeLists.txt", ec);
        const bool hasEngineDir = std::filesystem::exists(current / "Engine", ec);
        const bool hasEditorDir = std::filesystem::exists(current / "Editor", ec);
        if (hasCMake && hasEngineDir && hasEditorDir)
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

    return {};
}

[[nodiscard]] std::string ResolveStartupScenePath(const char* configuredPath)
{
    if (configuredPath == nullptr || configuredPath[0] == '\0')
    {
        return {};
    }

    std::filesystem::path path(configuredPath);
    if (path.is_absolute())
    {
        return path.lexically_normal().string();
    }

    const std::filesystem::path projectRoot = DetectProjectRootPath();
    if (!projectRoot.empty())
    {
        return (projectRoot / path).lexically_normal().string();
    }

    return path.lexically_normal().string();
}

struct TextureAssetTag
{
};

struct DemoMeshAssetTag
{
};

struct BuiltInMeshAssetTag
{
};

void AppendBytes(Array<u8>& dst, const void* src, usize srcSize)
{
    const usize oldSize = dst.Size();
    dst.Resize(oldSize + srcSize);
    std::memcpy(dst.Data() + oldSize, src, srcSize);
}

bool WriteDemoTextureGena(Core::Memory::SystemAllocator& allocator, StringView outputPath)
{
    static constexpr u8 pixels[16] = {
        255, 0,   255, 255,
        0,   0,   0,   255,
        0,   0,   0,   255,
        255, 0,   255, 255,
    };

    Asset::GenaHeader header{};
    header.magic[0] = Asset::kGenaMagic[0];
    header.magic[1] = Asset::kGenaMagic[1];
    header.magic[2] = Asset::kGenaMagic[2];
    header.magic[3] = Asset::kGenaMagic[3];
    header.version = Asset::kGenaVersion;
    header.type = static_cast<u32>(Asset::GenaAssetType::Texture);
    header.dataSize = static_cast<u32>(sizeof(pixels));

    Asset::GenaMetadataHeader metadata{};
    metadata.dependencyCount = 0;
    metadata.typeMetadataSize = sizeof(Asset::GenaTextureMetadata);

    Asset::GenaTextureMetadata texMetadata{};
    texMetadata.width = 2;
    texMetadata.height = 2;
    texMetadata.mipCount = 1;
    texMetadata.format = static_cast<u32>(Asset::GenaTextureFormat::RGBA8Unorm);
    texMetadata.pixelDataOffset = 0;
    texMetadata.pixelDataSize = sizeof(pixels);

    Array<u8> fileBytes(&allocator);
    AppendBytes(fileBytes, &header, sizeof(header));
    AppendBytes(fileBytes, &metadata, sizeof(metadata));
    AppendBytes(fileBytes, &texMetadata, sizeof(texMetadata));
    AppendBytes(fileBytes, pixels, sizeof(pixels));

    auto writeResult = Platform::WriteFileBytes(outputPath, fileBytes.Data(), fileBytes.Size());
    return writeResult.IsOk();
}

bool RegisterBuiltInMesh(
    Asset::AssetRegistry& registry,
    StringView path,
    const Asset::MeshPrimitiveData& primitive,
    Asset::AssetHandleBase& outHandle,
    Core::Memory::Allocator* allocator)
{
    auto handleResult = registry.RegisterAsset<BuiltInMeshAssetTag>(path);
    if (handleResult.IsError())
    {
        return false;
    }

    const Asset::AssetHandleBase handle = handleResult.Value().ToBase();

    auto bytesResult = Asset::BuildGenaMeshBytes(primitive, allocator);
    if (bytesResult.IsError())
    {
        return false;
    }

    const Array<u8>& bytes = bytesResult.Value();

    auto toLoading = registry.SetState(handle, Asset::AssetLoadState::Loading);
    if (toLoading.IsError())
    {
        return false;
    }

    auto setData = registry.SetBinaryData(handle, Span<const u8>(bytes.Data(), bytes.Size()));
    if (setData.IsError())
    {
        return false;
    }

    auto toLoaded = registry.SetState(handle, Asset::AssetLoadState::Loaded);
    if (toLoaded.IsError())
    {
        return false;
    }

    outHandle = handle;
    return true;
}

void AddDefaultCamera(ECS::Registry& registry)
{
    using namespace Genesis::Scene;
    ECS::Entity camera = registry.CreateEntity();

    TransformComponent tx{};
    tx.localPosition = Vec3(0.0f, 2.5f, 6.0f);
    tx.localRotation = Quat::Identity();
    tx.dirty = true;
    registry.AddComponent<TransformComponent>(camera, tx);

    CameraComponent cam{};
    cam.isActive = true;
    cam.camera.position = tx.localPosition;
    cam.camera.orientation = tx.localRotation;
    registry.AddComponent<CameraComponent>(camera, cam);
}

void AddDefaultSkybox(ECS::Registry& registry)
{
    using namespace Genesis::Scene;
    ECS::Entity sky = registry.CreateEntity();
    SkyboxComponent skybox{};
    skybox.mode = SkyboxMode::Gradient;
    registry.AddComponent<SkyboxComponent>(sky, skybox);
}

void AddDefaultSkylight(ECS::Registry& registry)
{
    using namespace Genesis::Scene;
    ECS::Entity light = registry.CreateEntity();
    SkylightComponent skylight{};
    skylight.intensity = 0.35f;
    skylight.realTimeRecapture = false;
    registry.AddComponent<SkylightComponent>(light, skylight);
}

void EnsureSceneSettingsEntities(ECS::Registry& registry)
{
    using namespace Genesis::Scene;

    ECS::Query<ECS::Read<RenderSettingsComponent>> renderSettingsQuery(registry);
    if (renderSettingsQuery.Count() == 0)
    {
        ECS::Entity settingsEntity = registry.CreateEntity();
        registry.AddComponent<RenderSettingsComponent>(settingsEntity, RenderSettingsComponent{});
    }

    ECS::Query<ECS::Read<PostProcessSettingsComponent>> postProcessQuery(registry);
    if (postProcessQuery.Count() == 0)
    {
        ECS::Entity settingsEntity = registry.CreateEntity();
        registry.AddComponent<PostProcessSettingsComponent>(settingsEntity, PostProcessSettingsComponent{});
    }
}

void PopulateDefaultScene(ECS::Registry& registry)
{
    using namespace Genesis::Scene;

    AddDefaultCamera(registry);
    AddDefaultSkybox(registry);
    AddDefaultSkylight(registry);

    // Directional light
    {
        ECS::Entity light = registry.CreateEntity();
        DirectionalLightComponent dir{};
        dir.direction = Vec3(0.3f, -1.0f, 0.2f).NormalizedSafe();
        dir.color = Vec3::One();
        dir.intensity = 2.0f;
        dir.castShadows = true;
        registry.AddComponent<DirectionalLightComponent>(light, dir);
    }

    // Plane
    {
        ECS::Entity plane = registry.CreateEntity();
        TransformComponent tx{};
        tx.localScale = Vec3(10.0f, 1.0f, 10.0f);
        tx.dirty = true;
        registry.AddComponent<TransformComponent>(plane, tx);

        MeshComponent mesh{};
        mesh.geometryType = MeshGeometryType::Plane;
        mesh.meshAssetId = Asset::AssetID::Invalid();
        mesh.visible = true;
        registry.AddComponent<MeshComponent>(plane, mesh);
    }

    // Cube
    {
        ECS::Entity cube = registry.CreateEntity();
        TransformComponent tx{};
        tx.localPosition = Vec3(0.0f, 0.5f, 0.0f);
        tx.localScale = Vec3::One();
        tx.dirty = true;
        registry.AddComponent<TransformComponent>(cube, tx);

        MeshComponent mesh{};
        mesh.geometryType = MeshGeometryType::Cube;
        mesh.meshAssetId = Asset::AssetID::Invalid();
        mesh.visible = true;
        registry.AddComponent<MeshComponent>(cube, mesh);
    }

    EnsureSceneSettingsEntities(registry);

}

bool HasCameraComponent(ECS::Registry& registry)
{
    ECS::Query<ECS::Read<Scene::CameraComponent>> query(registry);
    return query.Count() > 0;
}

bool HasSkyboxComponent(ECS::Registry& registry)
{
    ECS::Query<ECS::Read<Scene::SkyboxComponent>> query(registry);
    return query.Count() > 0;
}

u32 EnsureCameraTransforms(ECS::Registry& registry)
{
    std::vector<ECS::Entity> missingTransformCameras{};

    ECS::Query<ECS::Read<Scene::CameraComponent>> query(registry);
    query.ForEachWithEntity([&](ECS::Entity entity, const Scene::CameraComponent&)
    {
        if (registry.TryGetComponent<Scene::TransformComponent>(entity) == nullptr)
        {
            missingTransformCameras.push_back(entity);
        }
    });

    for (const ECS::Entity entity : missingTransformCameras)
    {
        const Scene::CameraComponent* camera = registry.TryGetComponent<Scene::CameraComponent>(entity);
        if (camera == nullptr)
        {
            continue;
        }

        Scene::TransformComponent tx{};
        tx.localPosition = camera->camera.position;
        tx.localRotation = camera->camera.orientation;
        tx.dirty = true;
        registry.AddComponent<Scene::TransformComponent>(entity, tx);
    }

    return static_cast<u32>(missingTransformCameras.size());
}

bool LoadStartupSceneToRegistry(
    Core::Memory::Allocator* allocator,
    StringView scenePath,
    ECS::Registry& registry)
{
    if (!Platform::FileExists(scenePath))
    {
        return false;
    }

    Scene::SceneSerializer serializer(allocator);
    Scene::World loadedWorld(allocator, "StartupScene");
    auto loadResult = serializer.LoadWorld(loadedWorld, scenePath);
    if (loadResult.IsError())
    {
        return false;
    }

    ECS::Registry& src = loadedWorld.GetRegistry();
    HashMap<ECS::Entity, ECS::Entity, ECS::EntityHash> map(allocator);
    Array<ECS::Entity> sourceEntities(allocator);

    auto ensureMapped = [&](ECS::Entity srcEntity) -> ECS::Entity
    {
        if (ECS::Entity* existing = map.Find(srcEntity))
        {
            return *existing;
        }

        ECS::Entity dstEntity = registry.CreateEntity();
        map.Insert(srcEntity, dstEntity);
        sourceEntities.PushBack(srcEntity);
        return dstEntity;
    };

    ECS::Query<ECS::Read<Scene::TransformComponent>> srcTransforms(src);
    srcTransforms.ForEachWithEntity([&](ECS::Entity e, const Scene::TransformComponent&)
    {
        (void)ensureMapped(e);
    });
    ECS::Query<ECS::Read<Scene::CameraComponent>> srcCameras(src);
    srcCameras.ForEachWithEntity([&](ECS::Entity e, const Scene::CameraComponent&)
    {
        (void)ensureMapped(e);
    });
    ECS::Query<ECS::Read<Scene::MeshComponent>> srcMeshes(src);
    ECS::Query<ECS::Read<Scene::ActiveComponent>> srcActive(src);
    srcActive.ForEachWithEntity([&](ECS::Entity e, const Scene::ActiveComponent&)
    {
        (void)ensureMapped(e);
    });

    srcMeshes.ForEachWithEntity([&](ECS::Entity e, const Scene::MeshComponent&)
    {
        (void)ensureMapped(e);
    });
    ECS::Query<ECS::Read<Scene::MaterialComponent>> srcMaterials(src);
    srcMaterials.ForEachWithEntity([&](ECS::Entity e, const Scene::MaterialComponent&)
    {
        (void)ensureMapped(e);
    });
    ECS::Query<ECS::Read<Scene::DirectionalLightComponent>> srcLights(src);
    srcLights.ForEachWithEntity([&](ECS::Entity e, const Scene::DirectionalLightComponent&)
    {
        (void)ensureMapped(e);
    });
    ECS::Query<ECS::Read<Scene::SkylightComponent>> srcSkylights(src);
    srcSkylights.ForEachWithEntity([&](ECS::Entity e, const Scene::SkylightComponent&)
    {
        (void)ensureMapped(e);
    });
    ECS::Query<ECS::Read<Scene::SkyboxComponent>> srcSkyboxes(src);
    srcSkyboxes.ForEachWithEntity([&](ECS::Entity e, const Scene::SkyboxComponent&)
    {
        (void)ensureMapped(e);
    });
    ECS::Query<ECS::Read<Scene::RenderSettingsComponent>> srcRenderSettings(src);
    srcRenderSettings.ForEachWithEntity([&](ECS::Entity e, const Scene::RenderSettingsComponent&)
    {
        (void)ensureMapped(e);
    });
    ECS::Query<ECS::Read<Scene::PostProcessSettingsComponent>> srcPostProcess(src);
    srcPostProcess.ForEachWithEntity([&](ECS::Entity e, const Scene::PostProcessSettingsComponent&)
    {
        (void)ensureMapped(e);
    });
    ECS::Query<ECS::Read<Scene::ParticleSystemComponent>> srcParticleSystems(src);
    srcParticleSystems.ForEachWithEntity([&](ECS::Entity e, const Scene::ParticleSystemComponent&)
    {
        (void)ensureMapped(e);
    });
    ECS::Query<ECS::Read<Scene::SkeletalMeshComponent>> srcSkeletalMeshes(src);
    srcSkeletalMeshes.ForEachWithEntity([&](ECS::Entity e, const Scene::SkeletalMeshComponent&)
    {
        (void)ensureMapped(e);
    });
    ECS::Query<ECS::Read<Scene::TerrainComponent>> srcTerrains(src);
    srcTerrains.ForEachWithEntity([&](ECS::Entity e, const Scene::TerrainComponent&)
    {
        (void)ensureMapped(e);
    });
    ECS::Query<ECS::Read<Scene::SkeletalPoseComponent>> srcSkeletalPoses(src);
    srcSkeletalPoses.ForEachWithEntity([&](ECS::Entity e, const Scene::SkeletalPoseComponent&)
    {
        (void)ensureMapped(e);
    });
    ECS::Query<ECS::Read<Scene::AnimationPlayerComponent>> srcAnimationPlayers(src);
    srcAnimationPlayers.ForEachWithEntity([&](ECS::Entity e, const Scene::AnimationPlayerComponent&)
    {
        (void)ensureMapped(e);
    });
    ECS::Query<ECS::Read<Scene::AnimatorComponent>> srcAnimators(src);
    srcAnimators.ForEachWithEntity([&](ECS::Entity e, const Scene::AnimatorComponent&)
    {
        (void)ensureMapped(e);
    });

    for (usize i = 0; i < sourceEntities.Size(); ++i)
    {
        const ECS::Entity srcEntity = sourceEntities[i];
        const ECS::Entity dstEntity = *map.Find(srcEntity);

        if (const Scene::TransformComponent* tx = src.TryGetComponent<Scene::TransformComponent>(srcEntity))
        {
            Scene::TransformComponent out = *tx;
            out.parent = ECS::Entity::Invalid();
            registry.AddComponent<Scene::TransformComponent>(dstEntity, out);
        }
        if (const Scene::ActiveComponent* active = src.TryGetComponent<Scene::ActiveComponent>(srcEntity))
        {
            registry.AddComponent<Scene::ActiveComponent>(dstEntity, *active);
        }
        if (const Scene::CameraComponent* cam = src.TryGetComponent<Scene::CameraComponent>(srcEntity))
        {
            registry.AddComponent<Scene::CameraComponent>(dstEntity, *cam);
        }
        if (const Scene::MeshComponent* mesh = src.TryGetComponent<Scene::MeshComponent>(srcEntity))
        {
            registry.AddComponent<Scene::MeshComponent>(dstEntity, *mesh);
        }
        if (const Scene::MaterialComponent* material = src.TryGetComponent<Scene::MaterialComponent>(srcEntity))
        {
            registry.AddComponent<Scene::MaterialComponent>(dstEntity, *material);
        }
        if (const Scene::DirectionalLightComponent* light = src.TryGetComponent<Scene::DirectionalLightComponent>(srcEntity))
        {
            registry.AddComponent<Scene::DirectionalLightComponent>(dstEntity, *light);
        }
        if (const Scene::SkylightComponent* skylight = src.TryGetComponent<Scene::SkylightComponent>(srcEntity))
        {
            registry.AddComponent<Scene::SkylightComponent>(dstEntity, *skylight);
        }
        if (const Scene::SkyboxComponent* skybox = src.TryGetComponent<Scene::SkyboxComponent>(srcEntity))
        {
            registry.AddComponent<Scene::SkyboxComponent>(dstEntity, *skybox);
        }
        if (const Scene::RenderSettingsComponent* renderSettings =
                src.TryGetComponent<Scene::RenderSettingsComponent>(srcEntity))
        {
            registry.AddComponent<Scene::RenderSettingsComponent>(dstEntity, *renderSettings);
        }
        if (const Scene::PostProcessSettingsComponent* postProcess =
                src.TryGetComponent<Scene::PostProcessSettingsComponent>(srcEntity))
        {
            registry.AddComponent<Scene::PostProcessSettingsComponent>(dstEntity, *postProcess);
        }
        if (const Scene::ParticleSystemComponent* particleSystem =
                src.TryGetComponent<Scene::ParticleSystemComponent>(srcEntity))
        {
            registry.AddComponent<Scene::ParticleSystemComponent>(dstEntity, *particleSystem);
        }
        if (const Scene::SkeletalMeshComponent* skeletalMesh =
                src.TryGetComponent<Scene::SkeletalMeshComponent>(srcEntity))
        {
            registry.AddComponent<Scene::SkeletalMeshComponent>(dstEntity, *skeletalMesh);
        }
        if (const Scene::SkeletalPoseComponent* skeletalPose =
                src.TryGetComponent<Scene::SkeletalPoseComponent>(srcEntity))
        {
            registry.AddComponent<Scene::SkeletalPoseComponent>(dstEntity, *skeletalPose);
        }
        if (const Scene::TerrainComponent* terrain = src.TryGetComponent<Scene::TerrainComponent>(srcEntity))
        {
            Scene::TerrainComponent copy = *terrain;
            for (Scene::TerrainChunk& chunk : copy.chunks)
            {
                chunk.lodMeshes.fill(Asset::AssetHandleBase::Invalid());
                chunk.currentLOD = 0u;
                chunk.targetLOD = 0u;
                chunk.bounds = AABB{};
                chunk.dirty = true;
            }
            for (Scene::TerrainWeightmap& weightmap : copy.weightmaps)
            {
                weightmap.gpuTexture = Asset::AssetHandleBase::Invalid();
                weightmap.dirty = true;
                Scene::ClearWeightmapDirtyRegion(weightmap);
            }
            copy.pendingChunkRebuildCount = static_cast<u32>(copy.chunks.size());
            copy.nextChunkRebuildIndex = 0u;
            registry.AddComponent<Scene::TerrainComponent>(dstEntity, copy);
        }
        if (const Scene::AnimationPlayerComponent* animationPlayer =
                src.TryGetComponent<Scene::AnimationPlayerComponent>(srcEntity))
        {
            registry.AddComponent<Scene::AnimationPlayerComponent>(dstEntity, *animationPlayer);
        }
        if (const Scene::AnimatorComponent* animator =
                src.TryGetComponent<Scene::AnimatorComponent>(srcEntity))
        {
            registry.AddComponent<Scene::AnimatorComponent>(dstEntity, *animator);
        }
    }

    for (usize i = 0; i < sourceEntities.Size(); ++i)
    {
        const ECS::Entity srcEntity = sourceEntities[i];
        const Scene::TransformComponent* srcTx = src.TryGetComponent<Scene::TransformComponent>(srcEntity);
        if (srcTx == nullptr || !srcTx->parent.IsValid())
        {
            continue;
        }

        ECS::Entity* dstEntity = map.Find(srcEntity);
        ECS::Entity* dstParent = map.Find(srcTx->parent);
        if (dstEntity == nullptr || dstParent == nullptr)
        {
            continue;
        }

        Scene::TransformComponent& dstTx = registry.GetComponent<Scene::TransformComponent>(*dstEntity);
        dstTx.parent = *dstParent;
        dstTx.dirty = true;
    }

    EnsureSceneSettingsEntities(registry);

    return true;
}
} // anonymous namespace

[[nodiscard]] EngineContext ModuleManager::Initialize(EngineConfig& config)
{
    GEN_ASSERT(!m_isInitialized, "ModuleManager: already initialized");

    GEN_LOG_INFO(kLogCategory, "===================================================");
    GEN_LOG_INFO(kLogCategory, "  Genesis Engine - Module Initialization");
    GEN_LOG_INFO(kLogCategory, "===================================================");

    EngineContext ctx{};
    ctx.config = &config;
    m_projectRootPath = DetectProjectRootPath().lexically_normal().string();
    ctx.projectRootPath = m_projectRootPath.empty() ? nullptr : m_projectRootPath.c_str();

    // ── 1. System Allocator ─────────────────────────────────────────────
    // SystemAllocator wraps malloc/free with debug tracking.
    // It's constructed as a member — already usable.
    ctx.systemAllocator = &m_systemAllocator;
    GEN_LOG_INFO(kLogCategory, "[1/11] SystemAllocator ready");

    // ── 2. Frame Allocator ──────────────────────────────────────────────
    // Double-buffered linear allocator for frame-temporary data.
    const usize frameAllocSize = config.frameAllocatorSize;
    m_frameBufferA = static_cast<u8*>(m_systemAllocator.Allocate(frameAllocSize, 64));
    m_frameBufferB = static_cast<u8*>(m_systemAllocator.Allocate(frameAllocSize, 64));
    GEN_ASSERT(m_frameBufferA != nullptr, "Failed to allocate frame buffer A");
    GEN_ASSERT(m_frameBufferB != nullptr, "Failed to allocate frame buffer B");

    m_frameAllocator = m_systemAllocator.New<Core::Memory::FrameAllocator>(
        m_frameBufferA, m_frameBufferB, frameAllocSize);
    ctx.frameAllocator = m_frameAllocator;
    GEN_LOG_INFO(kLogCategory, "[2/11] FrameAllocator ready (2 x %zu MB)",
                 frameAllocSize / (1024 * 1024));

    // ── 3. Platform (Timer + Window + Input) ────────────────────────────
    Platform::PlatformDesc platformDesc{};
    platformDesc.window.width      = config.windowWidth;
    platformDesc.window.height     = config.windowHeight;
    platformDesc.window.title      = Genesis::StringView(config.windowTitle);
    platformDesc.window.fullscreen = config.windowFullscreen;
    platformDesc.window.resizable  = config.windowResizable;
    platformDesc.window.centered   = config.windowCentered;

    bool platformOk = m_platform.Initialize(platformDesc);
    GEN_ASSERT(platformOk, "Platform initialization failed");
    ctx.platform = &m_platform;
    GEN_LOG_INFO(kLogCategory, "[3/11] Platform ready (window %ux%u)",
                 config.windowWidth, config.windowHeight);

    // ── 4. Job System ───────────────────────────────────────────────────
    u32 workerCount = config.workerThreadCount;
    if (workerCount == 0)
    {
        u32 hwThreads = std::thread::hardware_concurrency();
        workerCount = (hwThreads > 2) ? (hwThreads - 2) : 1;
    }

    Jobs::JobSystemDesc jobDesc{};
    jobDesc.allocator       = &m_systemAllocator;
    jobDesc.workerCount     = workerCount;
    jobDesc.jobPoolCapacity = config.jobPoolCapacity;
    jobDesc.queueCapacity   = config.jobQueueCapacity;

    m_jobSystem.Initialize(jobDesc);
    ctx.jobSystem = &m_jobSystem;
    GEN_LOG_INFO(kLogCategory, "[4/11] JobSystem ready (%u workers)", workerCount);

    // ── 5. Asset System (Phase 12) ────────────────────────────────────
    m_assetRegistry = m_systemAllocator.New<Asset::AssetRegistry>(&m_systemAllocator);
    m_assetLoader = m_systemAllocator.New<Asset::AssetLoader>(
        &m_systemAllocator,
        &m_jobSystem,
        m_assetRegistry);

    ctx.assetRegistry = m_assetRegistry;
    ctx.assetLoader = m_assetLoader;

    const StringView kDemoTexturePath = "demo_texture.gena";
    const StringView kDemoMeshPath = "demo_mesh.gena";

    const bool textureWritten = WriteDemoTextureGena(m_systemAllocator, kDemoTexturePath);
    if (!textureWritten)
    {
        GEN_LOG_WARN(kLogCategory, "[5/11] Failed to write demo texture .gena asset");
    }

    // Built-in primitive meshes (Phase 14)
    bool primitivesOk = true;
    {
        auto cube = Asset::CreateCubePrimitive(&m_systemAllocator);
        auto sphere = Asset::CreateSpherePrimitive(Asset::SpherePrimitiveDesc{}, &m_systemAllocator);
        auto cylinder = Asset::CreateCylinderPrimitive(Asset::CylinderPrimitiveDesc{}, &m_systemAllocator);
        auto cone = Asset::CreateConePrimitive(Asset::ConePrimitiveDesc{}, &m_systemAllocator);
        auto capsule = Asset::CreateCapsulePrimitive(Asset::CapsulePrimitiveDesc{}, &m_systemAllocator);
        auto plane = Asset::CreatePlanePrimitive(Asset::PlanePrimitiveDesc{.width = 1.0f, .depth = 1.0f}, &m_systemAllocator);
        auto terrainPatch = Asset::CreatePlanePrimitive(
            Asset::PlanePrimitiveDesc{
                .width = 1.0f,
                .depth = 1.0f,
                .origin = Asset::PlanePrimitiveOrigin::CornerMinXZ,
            },
            &m_systemAllocator);
        auto grid = Asset::CreatePlanePrimitive(
            Asset::PlanePrimitiveDesc{.width = 1.0f, .depth = 1.0f, .subdivisionsX = 20, .subdivisionsZ = 20},
            &m_systemAllocator);

        if (cube.IsError() || sphere.IsError() || cylinder.IsError() || cone.IsError() || capsule.IsError() || plane.IsError() || terrainPatch.IsError() || grid.IsError())
        {
            primitivesOk = false;
        }
        else
        {
            primitivesOk &= RegisterBuiltInMesh(
                *m_assetRegistry, "builtin://cube.gena", cube.Value(), m_cubeMeshHandle, &m_systemAllocator);
            primitivesOk &= RegisterBuiltInMesh(
                *m_assetRegistry, "builtin://plane.gena", plane.Value(), m_planeMeshHandle, &m_systemAllocator);
            primitivesOk &= RegisterBuiltInMesh(
                *m_assetRegistry,
                "builtin://terrain_patch.gena",
                terrainPatch.Value(),
                m_terrainMeshHandle,
                &m_systemAllocator);
            primitivesOk &= RegisterBuiltInMesh(
                *m_assetRegistry, "builtin://sphere.gena", sphere.Value(), m_sphereMeshHandle, &m_systemAllocator);
            primitivesOk &= RegisterBuiltInMesh(
                *m_assetRegistry,
                "builtin://cylinder.gena",
                cylinder.Value(),
                m_cylinderMeshHandle,
                &m_systemAllocator);
            primitivesOk &= RegisterBuiltInMesh(
                *m_assetRegistry, "builtin://cone.gena", cone.Value(), m_coneMeshHandle, &m_systemAllocator);
            primitivesOk &= RegisterBuiltInMesh(
                *m_assetRegistry, "builtin://capsule.gena", capsule.Value(), m_capsuleMeshHandle, &m_systemAllocator);
            primitivesOk &= RegisterBuiltInMesh(
                *m_assetRegistry, "builtin://grid.gena", grid.Value(), m_gridMeshHandle, &m_systemAllocator);
        }
    }

    if (!primitivesOk)
    {
        GEN_LOG_WARN(kLogCategory, "[5/11] Failed to generate/register one or more built-in primitive meshes");
    }

    auto textureHandleResult = m_assetRegistry->RegisterAsset<TextureAssetTag>(kDemoTexturePath);
    if (textureHandleResult.IsOk())
    {
        m_demoTextureHandle = textureHandleResult.Value().ToBase();
        ctx.demoTextureHandle = m_demoTextureHandle;
        auto req = m_assetLoader->RequestLoad(m_demoTextureHandle, kDemoTexturePath);
        if (req.IsError())
        {
            GEN_LOG_WARN(kLogCategory, "[5/11] Demo texture load request failed");
        }
    }

    auto meshHandleResult = m_assetRegistry->RegisterAsset<DemoMeshAssetTag>(kDemoMeshPath);
    if (meshHandleResult.IsOk())
    {
        m_demoMeshHandle = meshHandleResult.Value().ToBase();
        ctx.demoMeshHandle = m_demoMeshHandle;
        // Demo mesh points to built-in cube data; mark loaded without async disk I/O.
        auto sourceData = m_assetRegistry->GetBinaryData(m_cubeMeshHandle);
        if (sourceData.IsOk())
        {
            (void)m_assetRegistry->SetState(m_demoMeshHandle, Asset::AssetLoadState::Loading);
            (void)m_assetRegistry->SetBinaryData(m_demoMeshHandle, sourceData.Value());
            (void)m_assetRegistry->SetState(m_demoMeshHandle, Asset::AssetLoadState::Loaded);
        }
    }

    ctx.cubeMeshHandle = m_cubeMeshHandle;
    ctx.planeMeshHandle = m_planeMeshHandle;
    ctx.terrainMeshHandle = m_terrainMeshHandle;
    ctx.sphereMeshHandle = m_sphereMeshHandle;
    ctx.cylinderMeshHandle = m_cylinderMeshHandle;
    ctx.coneMeshHandle = m_coneMeshHandle;
    ctx.capsuleMeshHandle = m_capsuleMeshHandle;
    ctx.gridMeshHandle = m_gridMeshHandle;

    GEN_LOG_INFO(kLogCategory, "[5/11] Asset system ready (async loader + built-in primitive meshes)");

    // ── 6. Renderer (Vulkan backend) ────────────────────────────────────
    Render::RendererDesc rendererDesc{};
    rendererDesc.window = m_platform.GetWindow().GetGLFWWindow();
    rendererDesc.width  = m_platform.GetWindow().FramebufferWidth();
    rendererDesc.height = m_platform.GetWindow().FramebufferHeight();

    bool rendererOk = m_renderer.Initialize(rendererDesc);
    GEN_ASSERT(rendererOk, "Renderer initialization failed");
    ctx.renderer = &m_renderer;
    GEN_LOG_INFO(kLogCategory, "[6/11] Renderer ready (Vulkan)");

    // ── 6b. ImGui Backend (Phase 11.7) ──────────────────────────────────
    bool imguiOk = false;
    if (config.enableImGui)
    {
        imguiOk = m_renderer.InitializeImGui();
        if (!imguiOk)
        {
            GEN_LOG_WARN(kLogCategory, "ImGui initialization failed — debug overlay disabled");
        }
        else
        {
            GEN_LOG_INFO(kLogCategory, "[6b/11] ImGui backend ready");
        }
    }
    else
    {
        GEN_LOG_INFO(kLogCategory, "[6b/11] ImGui backend disabled by config (--no-imgui)");
    }

    // ── 7. ECS Registry ─────────────────────────────────────────────────
    m_registry = m_systemAllocator.New<ECS::Registry>(&m_systemAllocator);
    ctx.registry = m_registry;
    GEN_LOG_INFO(kLogCategory, "[7/11] ECS Registry ready");

    // Phase 14: startup scene load/fallback.
    const std::string resolvedStartupScenePath = ResolveStartupScenePath(config.startupScenePath);
    const StringView startupScenePath(resolvedStartupScenePath.c_str());
    bool startupSceneExists = false;
    bool loadedStartupScene = false;
    if (!startupScenePath.IsEmpty())
    {
        startupSceneExists = Platform::FileExists(startupScenePath);
        loadedStartupScene = LoadStartupSceneToRegistry(&m_systemAllocator, startupScenePath, *m_registry);
    }

    if (!loadedStartupScene)
    {
        PopulateDefaultScene(*m_registry);

        if (!startupScenePath.IsEmpty() && !startupSceneExists)
        {
            Scene::World defaultWorld(&m_systemAllocator, "DefaultScene");
            PopulateDefaultScene(defaultWorld.GetRegistry());
            defaultWorld.SetActive(true);

            Scene::SceneSerializer serializer(&m_systemAllocator);
            auto saveResult = serializer.SaveWorld(defaultWorld, startupScenePath);
            if (saveResult.IsError())
            {
                GEN_LOG_WARN(kLogCategory, "[7/11] Failed to save default startup scene: %s", startupScenePath.Data());
            }
            else
            {
                GEN_LOG_INFO(kLogCategory, "[7/11] Wrote default startup scene: %s", startupScenePath.Data());
            }
        }
        else if (!startupScenePath.IsEmpty())
        {
            GEN_LOG_WARN(
                kLogCategory,
                "[7/11] Startup scene exists but failed to load; using in-memory defaults without modifying file: %s",
                startupScenePath.Data());
        }
    }
    else
    {
        if (!HasCameraComponent(*m_registry))
        {
            AddDefaultCamera(*m_registry);
            GEN_LOG_WARN(kLogCategory, "[7/11] Startup scene had no camera; added a default camera");
        }
        if (!HasSkyboxComponent(*m_registry))
        {
            AddDefaultSkybox(*m_registry);
            GEN_LOG_WARN(kLogCategory, "[7/11] Startup scene had no skybox; added default gradient skybox");
        }
        GEN_LOG_INFO(kLogCategory, "[7/11] Loaded startup scene: %s", startupScenePath.Data());
    }

    const u32 repairedCameraTransforms = EnsureCameraTransforms(*m_registry);
    if (repairedCameraTransforms > 0)
    {
        GEN_LOG_WARN(
            kLogCategory,
            "[7/11] Added missing TransformComponent to %u camera entity(ies)",
            repairedCameraTransforms);
    }

    // ── 8. System Scheduler ─────────────────────────────────────────────
    m_scheduler = m_systemAllocator.New<ECS::SystemScheduler>(&m_systemAllocator, &m_jobSystem);
    ctx.scheduler = m_scheduler;
    GEN_LOG_INFO(kLogCategory, "[8/11] SystemScheduler ready");

    // ── 9. Debug Overlay (Phase 11.8) ───────────────────────────────────
    if (imguiOk)
    {
        m_debugOverlay.Initialize(ctx);
        ctx.debugOverlay = &m_debugOverlay;
        GEN_LOG_INFO(kLogCategory, "[9/11] DebugOverlay ready");
    }
    else
    {
        ctx.debugOverlay = nullptr;
        GEN_LOG_INFO(kLogCategory, "[9/11] DebugOverlay disabled");
    }

    // ── 10. Fly Camera (Phase 11.5c) ────────────────────────────────────
    m_flyCamera.Initialize(ctx);
    ctx.flyCamera = &m_flyCamera;
    GEN_LOG_INFO(kLogCategory, "[10/11] FlyCamera ready");

    // ── 11. Camera System (Phase 11.5b) ─────────────────────────────────
    m_cameraSystem.Initialize();
    ctx.cameraSystem = &m_cameraSystem;
    GEN_LOG_INFO(kLogCategory, "[11/11] CameraSystem ready");

    // ── Done ────────────────────────────────────────────────────────────
    m_isInitialized = true;

    GEN_LOG_INFO(kLogCategory, "===================================================");
    GEN_LOG_INFO(kLogCategory, "  All modules initialized successfully");
    GEN_LOG_INFO(kLogCategory, "===================================================");

    return ctx;
}

void ModuleManager::Shutdown()
{
    if (!m_isInitialized)
    {
        return;
    }

    GEN_LOG_INFO(kLogCategory, "===================================================");
    GEN_LOG_INFO(kLogCategory, "  Genesis Engine - Module Shutdown");
    GEN_LOG_INFO(kLogCategory, "===================================================");

    // Shutdown in REVERSE initialization order.

    // 11. Camera System
    m_cameraSystem.Shutdown();
    GEN_LOG_INFO(kLogCategory, "[11/12] CameraSystem shutdown");

    // 10. Fly Camera
    m_flyCamera.Shutdown();
    GEN_LOG_INFO(kLogCategory, "[10/12] FlyCamera shutdown");

    // 9. Debug Overlay
    m_debugOverlay.Shutdown();
    GEN_LOG_INFO(kLogCategory, "[9/12] DebugOverlay shutdown");

    // 8. System Scheduler
    if (m_scheduler)
    {
        m_systemAllocator.Delete(m_scheduler);
        m_scheduler = nullptr;
    }
    GEN_LOG_INFO(kLogCategory, "[8/12] SystemScheduler shutdown");

    // 7. ECS Registry
    if (m_registry)
    {
        m_systemAllocator.Delete(m_registry);
        m_registry = nullptr;
    }
    GEN_LOG_INFO(kLogCategory, "[7/12] ECS Registry shutdown");

    // 6. Asset loader + registry
    if (m_assetLoader)
    {
        m_systemAllocator.Delete(m_assetLoader);
        m_assetLoader = nullptr;
    }
    if (m_assetRegistry)
    {
        m_systemAllocator.Delete(m_assetRegistry);
        m_assetRegistry = nullptr;
    }
    m_demoTextureHandle = Asset::AssetHandleBase::Invalid();
    m_demoMeshHandle = Asset::AssetHandleBase::Invalid();
    m_cubeMeshHandle = Asset::AssetHandleBase::Invalid();
    m_planeMeshHandle = Asset::AssetHandleBase::Invalid();
    m_terrainMeshHandle = Asset::AssetHandleBase::Invalid();
    m_sphereMeshHandle = Asset::AssetHandleBase::Invalid();
    m_cylinderMeshHandle = Asset::AssetHandleBase::Invalid();
    m_coneMeshHandle = Asset::AssetHandleBase::Invalid();
    m_capsuleMeshHandle = Asset::AssetHandleBase::Invalid();
    m_gridMeshHandle = Asset::AssetHandleBase::Invalid();
    GEN_LOG_INFO(kLogCategory, "[6/12] Asset system shutdown");

    // 5. Renderer (ImGui is shut down inside Renderer::Shutdown)
    m_renderer.Shutdown();
    GEN_LOG_INFO(kLogCategory, "[5/12] Renderer shutdown");

    // 4. Job System
    m_jobSystem.Shutdown();
    GEN_LOG_INFO(kLogCategory, "[4/12] JobSystem shutdown");

    // 3. Platform
    m_platform.Shutdown();
    GEN_LOG_INFO(kLogCategory, "[3/12] Platform shutdown");

    // 2. Frame Allocator
    if (m_frameAllocator)
    {
        m_systemAllocator.Delete(m_frameAllocator);
        m_frameAllocator = nullptr;
    }
    if (m_frameBufferA)
    {
        m_systemAllocator.Deallocate(m_frameBufferA);
        m_frameBufferA = nullptr;
    }
    if (m_frameBufferB)
    {
        m_systemAllocator.Deallocate(m_frameBufferB);
        m_frameBufferB = nullptr;
    }
    GEN_LOG_INFO(kLogCategory, "[2/12] FrameAllocator shutdown");

    // 1. System Allocator — report leaks, then destructor handles cleanup
    m_systemAllocator.ReportLeaks();
    GEN_LOG_INFO(kLogCategory, "[1/12] SystemAllocator shutdown");

    m_isInitialized = false;

    GEN_LOG_INFO(kLogCategory, "===================================================");
    GEN_LOG_INFO(kLogCategory, "  All modules shut down cleanly");
    GEN_LOG_INFO(kLogCategory, "===================================================");
}

} // namespace Genesis::Runtime
