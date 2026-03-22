/// @file MainLoop.cpp
/// @brief Implementation of the engine main loop.
/// @details Fixed + variable timestep loop with render preparation.
///          PollInput → FixedUpdate → Update → RenderPrep → Render → Present

#include <Genesis/Runtime/MainLoop.h>
#include <Genesis/Runtime/EngineContext.h>
#include <Genesis/Runtime/EngineConfig.h>
#include <Genesis/Runtime/DebugOverlay.h>
#include <Genesis/Runtime/FlyCamera.h>
#include <Genesis/Runtime/RenderPrepSystem.h>
#include <Genesis/Runtime/Profiling/CPUTimer.h>

#include <Genesis/Asset/AssetRegistry.h>
#include <Genesis/Asset/AssetLoader.h>
#include <Genesis/Asset/GenaReader.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Types.h>
#include <Genesis/Core/Log/Log.h>
#include <Genesis/Core/Memory/FrameAllocator.h>
#include <Genesis/JobSystem/JobSystem.h>
#include <Genesis/Platform/Platform.h>
#include <Genesis/Platform/Window.h>
#include <Genesis/Platform/Input.h>
#include <Genesis/Platform/Timer.h>
#include <Genesis/Renderer/Renderer.h>
#include <Genesis/ECS/SystemScheduler.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/Scene/CameraComponent.h>
#include <Genesis/Scene/MeshComponent.h>
#include <Genesis/Scene/TransformSystem.h>
#include <Genesis/Scene/MaterialComponent.h>
#include <Genesis/Scene/SkeletalAnimationComponent.h>
#include <Genesis/Scene/RenderSettingsComponent.h>
#include <Genesis/Scene/PostProcessSettingsComponent.h>
#include <Genesis/Scene/LightComponent.h>
#include <Genesis/Core/Math/Frustum.h>
#include <Genesis/Core/Math/AABB.h>

#include <tracy/Tracy.hpp>

#include <chrono>
#include <cstring>
#include <algorithm>
#include <cmath>

namespace Genesis::Runtime
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Core;

[[nodiscard]] static Asset::AssetHandleBase GetPrimitiveMeshHandle(
    const EngineContext& ctx,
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

[[nodiscard]] static bool TryComputeLocalSubMeshBounds(
    Span<const u8> vertexData,
    Span<const u8> indexData,
    u32 vertexCount,
    u32 vertexStride,
    u32 indexElementSize,
    Span<const u8> subMeshData,
    u32 subMeshCount,
    u32 subMeshStride,
    u32 subMeshIndex,
    u32 fallbackIndexOffset,
    u32 fallbackIndexCount,
    AABB& outBounds)
{
    if (subMeshCount > 0 && subMeshStride >= sizeof(Asset::GenaMeshSubMeshEx)
        && subMeshIndex < subMeshCount)
    {
        const usize offset = static_cast<usize>(subMeshIndex) * static_cast<usize>(subMeshStride);
        if (offset <= subMeshData.Size() && (subMeshData.Size() - offset) >= sizeof(Asset::GenaMeshSubMeshEx))
        {
            Asset::GenaMeshSubMeshEx subMeshEx{};
            std::memcpy(&subMeshEx, subMeshData.Data() + offset, sizeof(Asset::GenaMeshSubMeshEx));
            const AABB authored(
                Vec3(subMeshEx.boundsMinX, subMeshEx.boundsMinY, subMeshEx.boundsMinZ),
                Vec3(subMeshEx.boundsMaxX, subMeshEx.boundsMaxY, subMeshEx.boundsMaxZ));
            if (authored.IsValid())
            {
                outBounds = authored;
                return true;
            }
        }
    }

    if (vertexStride < sizeof(float) * 3u || vertexCount == 0 || fallbackIndexCount == 0)
    {
        return false;
    }

    const usize indexElemSize = static_cast<usize>(indexElementSize);
    if (!(indexElemSize == sizeof(u16) || indexElemSize == sizeof(u32)))
    {
        return false;
    }

    const usize indexStart = static_cast<usize>(fallbackIndexOffset) * indexElemSize;
    const usize indexBytes = static_cast<usize>(fallbackIndexCount) * indexElemSize;
    if (indexStart > indexData.Size() || (indexData.Size() - indexStart) < indexBytes)
    {
        return false;
    }

    AABB computed{};
    for (u32 i = 0; i < fallbackIndexCount; ++i)
    {
        const usize indexByteOffset = indexStart + static_cast<usize>(i) * indexElemSize;
        u32 vertexIndex = 0;
        if (indexElemSize == sizeof(u16))
        {
            u16 idx = 0;
            std::memcpy(&idx, indexData.Data() + indexByteOffset, sizeof(u16));
            vertexIndex = static_cast<u32>(idx);
        }
        else
        {
            std::memcpy(&vertexIndex, indexData.Data() + indexByteOffset, sizeof(u32));
        }

        if (vertexIndex >= vertexCount)
        {
            return false;
        }

        const usize vertexByteOffset = static_cast<usize>(vertexIndex) * static_cast<usize>(vertexStride);
        if (vertexByteOffset > vertexData.Size() || (vertexData.Size() - vertexByteOffset) < sizeof(float) * 3u)
        {
            return false;
        }

        float px = 0.0f;
        float py = 0.0f;
        float pz = 0.0f;
        std::memcpy(&px, vertexData.Data() + vertexByteOffset + 0u, sizeof(float));
        std::memcpy(&py, vertexData.Data() + vertexByteOffset + sizeof(float), sizeof(float));
        std::memcpy(&pz, vertexData.Data() + vertexByteOffset + (sizeof(float) * 2u), sizeof(float));
        computed.Expand(Vec3(px, py, pz));
    }

    if (!computed.IsValid())
    {
        return false;
    }

    outBounds = computed;
    return true;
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
} // anonymous namespace

void MainLoop::Initialize(EngineContext& ctx)
{
    GEN_ASSERT(ctx.config != nullptr,   "MainLoop: config is null");
    GEN_ASSERT(ctx.platform != nullptr, "MainLoop: platform is null");
    GEN_ASSERT(ctx.renderer != nullptr, "MainLoop: renderer is null");

    m_ctx           = &ctx;
    m_isRunning     = false;
    m_quitRequested = false;
    m_frameCount    = 0;
    m_accumulator   = 0.0;
    m_lastFramebufferWidth  = 0;
    m_lastFramebufferHeight = 0;
    ClearMeshViewCache();

    GEN_LOG_INFO(kLogCategory, "[MainLoop] Initialized (fixed dt=%.4fs, max steps=%u)",
                 ctx.config->fixedTimestep, ctx.config->maxFixedStepsPerFrame);
}

bool MainLoop::TryGetCachedMeshView(Asset::AssetHandleBase handle, MeshViewCacheEntry& outMesh)
{
    if (m_ctx == nullptr || m_ctx->assetRegistry == nullptr || !handle.IsValid())
    {
        return false;
    }

    const auto stateResult = m_ctx->assetRegistry->GetState(handle);
    if (stateResult.IsError())
    {
        return false;
    }

    const Asset::AssetLoadState currentState = stateResult.Value();
    const u64 meshKey = BuildMeshKey(handle);
    auto [it, wasInserted] = m_meshViewCache.try_emplace(meshKey);
    (void)wasInserted;
    MeshViewCacheEntry& cache = it->second;

    if (cache.lastObservedState != currentState)
    {
        cache.lastObservedState = currentState;
        cache.loadedParseResolved = false;
        cache.valid = false;
        cache.vertexCount = 0;
        cache.indexCount = 0;
        cache.vertexStride = 0;
        cache.indexElementSize = 0;
        cache.dependencies = Span<const u8>{};
        cache.dependencyCount = 0;
        cache.vertexData = Span<const u8>{};
        cache.indexData = Span<const u8>{};
        cache.subMeshData = Span<const u8>{};
        cache.subMeshCount = 0;
        cache.subMeshStride = 0;
        cache.hasWindMask = false;
        cache.windDistribution = Asset::GenaWindDistribution::None;
    }

    if (currentState != Asset::AssetLoadState::Loaded)
    {
        return false;
    }

    if (!cache.loadedParseResolved)
    {
        cache.loadedParseResolved = true;

        const auto docResult = Asset::ParseGenaFromRegistry(*m_ctx->assetRegistry, handle);
        if (docResult.IsOk())
        {
            const auto meshResult = Asset::ParseGenaMesh(docResult.Value());
            if (meshResult.IsOk())
            {
                const Asset::GenaMeshView meshView = meshResult.Value();
                cache.vertexCount = meshView.vertexCount;
                cache.indexCount = meshView.indexCount;
                cache.vertexStride = meshView.vertexStride;
                cache.indexElementSize = meshView.indexElementSize;
                cache.dependencies = meshView.dependencies;
                cache.dependencyCount = meshView.dependencyCount;
                cache.vertexData = meshView.vertexData;
                cache.indexData = meshView.indexData;
                cache.subMeshData = meshView.subMeshData;
                cache.subMeshCount = meshView.subMeshCount;
                cache.subMeshStride = meshView.subMeshStride;
                cache.hasWindMask = meshView.hasWindMask;
                cache.windDistribution = meshView.windDistribution;
                cache.valid = true;
            }
        }
    }

    if (!cache.valid)
    {
        return false;
    }

    outMesh = cache;
    return true;
}

void MainLoop::ClearMeshViewCache()
{
    m_meshViewCache.clear();
}

void MainLoop::Run()
{
    GEN_ASSERT(m_ctx != nullptr, "MainLoop: not initialized");

    using Clock = std::chrono::high_resolution_clock;

    auto durationMs = [](const Clock::time_point& start, const Clock::time_point& end) -> double
    {
        return std::chrono::duration<double, std::milli>(end - start).count();
    };

    m_isRunning = true;
    m_quitRequested = false;

    GEN_LOG_INFO(kLogCategory, "[MainLoop] Entering main loop");

    const f64 fixedDt      = m_ctx->config->fixedTimestep;
    const u32 maxFixedSteps = m_ctx->config->maxFixedStepsPerFrame;

    Platform::Platform& platform  = *m_ctx->platform;
    Render::Renderer&   renderer  = *m_ctx->renderer;

    while (!m_quitRequested)
    {
        ZoneScopedN("MainLoop::Frame");
        CPU_SCOPED_TIMER("Engine main loop");

        auto frameT0 = Clock::now();
        double platformBeginMs      = 0.0;
        double updateAndPrepMs      = 0.0;
        double rendererBeginFrameMs = 0.0;
        double rendererWorkMs       = 0.0;
        double rendererEndFrameMs   = 0.0;
        double renderAccepted       = 0.0;

        // ── Frame begin ─────────────────────────────────────────────────
        // Platform::BeginFrame() polls events, updates input, ticks timer.
        auto tPlatform0 = Clock::now();
        platform.BeginFrame();
        auto tPlatform1 = Clock::now();
        platformBeginMs = durationMs(tPlatform0, tPlatform1);

        auto tUpdate0 = Clock::now();

        // Reset frame allocator — all previous frame's temp data is gone.
        if (m_ctx->frameAllocator)
        {
            m_ctx->frameAllocator->Swap();
        }

        // Reset the job pool so slots from the previous frame can be reused.
        if (m_ctx->jobSystem)
        {
            m_ctx->jobSystem->ResetPool();
        }

        // Pump asynchronous asset jobs and integrate completed loads.
        if (m_ctx->assetLoader)
        {
            const u32 completed = m_ctx->assetLoader->PumpCompleted();
            if (completed > 0)
            {
                GEN_LOG_INFO(kLogCategory, "[MainLoop] AssetLoader integrated %u completed request(s)", completed);
            }
        }

        // Parse loaded demo texture through handle-based registry access.
        if (m_ctx->assetRegistry
            && m_ctx->demoTextureHandle.IsValid()
            && !m_ctx->demoTextureParsed)
        {
            auto stateResult = m_ctx->assetRegistry->GetState(m_ctx->demoTextureHandle);
            if (stateResult.IsOk() && stateResult.Value() == Asset::AssetLoadState::Loaded)
            {
                auto docResult = Asset::ParseGenaFromRegistry(*m_ctx->assetRegistry, m_ctx->demoTextureHandle);
                if (docResult.IsOk())
                {
                    auto texResult = Asset::ParseGenaTexture(docResult.Value());
                    if (texResult.IsOk())
                    {
                        const Asset::GenaTextureView& tex = texResult.Value();
                        GEN_LOG_INFO(
                            kLogCategory,
                            "[MainLoop] Demo texture loaded via handle (%ux%u, %zu bytes)",
                            tex.width,
                            tex.height,
                            tex.pixelData.Size());
                    }
                    else
                    {
                        GEN_LOG_WARN(kLogCategory, "[MainLoop] Demo texture parse failed");
                    }
                }
                else
                {
                    GEN_LOG_WARN(kLogCategory, "[MainLoop] Demo texture document parse failed");
                }

                m_ctx->demoTextureParsed = true;
            }
        }

        // Parse loaded demo mesh through handle-based registry access.
        if (m_ctx->assetRegistry
            && m_ctx->demoMeshHandle.IsValid()
            && !m_ctx->demoMeshParsed)
        {
            auto stateResult = m_ctx->assetRegistry->GetState(m_ctx->demoMeshHandle);
            if (stateResult.IsOk() && stateResult.Value() == Asset::AssetLoadState::Loaded)
            {
                auto docResult = Asset::ParseGenaFromRegistry(*m_ctx->assetRegistry, m_ctx->demoMeshHandle);
                if (docResult.IsOk())
                {
                    auto meshResult = Asset::ParseGenaMesh(docResult.Value());
                    if (meshResult.IsOk())
                    {
                        const Asset::GenaMeshView& mesh = meshResult.Value();
                        GEN_LOG_INFO(
                            kLogCategory,
                            "[MainLoop] Demo mesh loaded via handle (%u verts, %u indices)",
                            mesh.vertexCount,
                            mesh.indexCount);
                    }
                    else
                    {
                        GEN_LOG_WARN(kLogCategory, "[MainLoop] Demo mesh parse failed");
                    }
                }
                else
                {
                    GEN_LOG_WARN(kLogCategory, "[MainLoop] Demo mesh document parse failed");
                }

                m_ctx->demoMeshParsed = true;
            }
        }

        // ── Check for quit ──────────────────────────────────────────────
        if (platform.GetWindow().ShouldClose())
        {
            m_quitRequested = true;
            break;
        }

        // ── Input handling ──────────────────────────────────────────────
        // Escape key closes the window (default behavior, can be overridden).
        if (platform.GetWindow().IsFocused() &&
            platform.GetInput().IsKeyPressed(Platform::Key::Escape))
        {
            platform.GetWindow().RequestClose();
        }

        // ── Delta time ──────────────────────────────────────────────────
        const f64 dt = platform.GetTimer().DeltaTime();
        const f32 dtF = static_cast<f32>(dt);

        // ── Fixed update (physics, gameplay) ────────────────────────────
        // Accumulator-based fixed timestep. Caps steps to prevent spiral of death.
        m_accumulator += dt;
        u32 fixedSteps = 0;
        while (m_accumulator >= fixedDt && fixedSteps < maxFixedSteps)
        {
            if (m_ctx->scheduler)
            {
                CPU_SCOPED_TIMER("Scene update");
                m_ctx->scheduler->Execute(static_cast<f32>(fixedDt), *m_ctx->registry);
            }
            m_accumulator -= fixedDt;
            ++fixedSteps;
        }

        // If accumulator still exceeds the budget, clamp to prevent runaway.
        if (m_accumulator > fixedDt * 2.0)
        {
            GEN_LOG_WARN(kLogCategory, "[MainLoop] Fixed update falling behind (accumulator=%.4fs)", m_accumulator);
            m_accumulator = 0.0;
        }

        // ── Variable update (animation, camera, UI) ─────────────────────
        // FlyCamera: update position/rotation from keyboard + mouse input.
        if (m_ctx->flyCamera)
        {
            m_ctx->flyCamera->Update(dtF);
        }

        // ── Render preparation (ECS → RenderList) ──────────────────────
        // The RenderPrepSystem (registered as an ECS system) extracts
        // visible entities and feeds render data to the renderer.
        // This happens during the scheduler Execute() call above, or
        // can be explicitly invoked here for render-specific passes.

        // ── Window resize handling ──────────────────────────────────────
        u32 fbW = platform.GetWindow().FramebufferWidth();
        u32 fbH = platform.GetWindow().FramebufferHeight();
        if (fbW > 0 && fbH > 0)
        {
            const bool framebufferChanged =
                (fbW != m_lastFramebufferWidth) ||
                (fbH != m_lastFramebufferHeight);

            if (framebufferChanged)
            {
                renderer.OnResize(fbW, fbH);
                m_lastFramebufferWidth  = fbW;
                m_lastFramebufferHeight = fbH;

                // Update fly camera aspect ratio only when size changes.
                if (m_ctx->flyCamera)
                {
                    m_ctx->flyCamera->GetCamera().SetAspectRatio(fbW, fbH);
                }
            }
        }

        // ── Camera → Renderer (Phase 11.5d, main-thread submit) ────────
        // FlyCamera has priority for debug navigation.
        // Fallback: ECS active camera cached by RenderPrepSystem.
        if (m_ctx->flyCamera && m_ctx->flyCamera->IsInitialized())
        {
            const auto& cam = m_ctx->flyCamera->GetCamera();
            renderer.SetViewProjection(cam.GetViewProjectionMatrix());
            renderer.SetCameraData(
                cam.GetViewMatrix(),
                cam.GetProjectionMatrix(),
                cam.nearPlane,
                cam.farPlane,
                cam.position);
        }
        else if (m_ctx->renderPrepSystem && m_ctx->renderPrepSystem->HasActiveCamera())
        {
            renderer.SetViewProjection(m_ctx->renderPrepSystem->GetCachedViewProjection());
        }

            bool enableFrustumCulling = true;
            bool enableOcclusionCulling = false;
            Render::WindSettings windSettings{};
            if (m_ctx->registry != nullptr)
            {
                ECS::Query<ECS::Read<Scene::RenderSettingsComponent>> renderSettingsQuery(*m_ctx->registry);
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
            }
            renderer.SetWindSettings(windSettings);

            Frustum cameraFrustum{};
            bool hasCameraFrustum = false;
            if (enableFrustumCulling)
            {
                if (m_ctx->flyCamera && m_ctx->flyCamera->IsInitialized())
                {
                    cameraFrustum = Frustum(m_ctx->flyCamera->GetCamera().GetViewProjectionMatrix());
                    hasCameraFrustum = true;
                }
                else if (m_ctx->renderPrepSystem && m_ctx->renderPrepSystem->HasActiveCamera())
                {
                    cameraFrustum = Frustum(m_ctx->renderPrepSystem->GetCachedViewProjection());
                    hasCameraFrustum = true;
                }
            }

        // ── Directional light → Renderer (Phase 15) ──────────────────────
        if (m_ctx->registry != nullptr)
        {
            bool hasDirectionalLight = false;
            ECS::Query<ECS::Read<Scene::DirectionalLightComponent>> lightQuery(
                *m_ctx->registry);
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
            ECS::Query<ECS::Read<Scene::SkyboxComponent>> skyboxQuery(*m_ctx->registry);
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
            ECS::Query<ECS::Read<Scene::SkylightComponent>> skylightQuery(*m_ctx->registry);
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

            const Vec3 cameraPos =
                (m_ctx->flyCamera != nullptr && m_ctx->flyCamera->IsInitialized())
                    ? m_ctx->flyCamera->GetCamera().position
                    : Vec3::Zero();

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

            ECS::Query<ECS::Read<Scene::PointLightComponent>> pointQuery(*m_ctx->registry);
            pointQuery.ForEachWithEntity(
                [&insertTopPoint, &cameraPos, registry = m_ctx->registry](ECS::Entity entity,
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

            ECS::Query<ECS::Read<Scene::SpotLightComponent>> spotQuery(*m_ctx->registry);
            spotQuery.ForEachWithEntity(
                [&insertTopSpot, &cameraPos, registry = m_ctx->registry](ECS::Entity entity,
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

        // ── Render ──────────────────────────────────────────────────────
        auto tUpdate1 = Clock::now();
        updateAndPrepMs = durationMs(tUpdate0, tUpdate1);

        auto tBegin0 = Clock::now();
        const bool beginFrameAccepted = renderer.BeginFrame();
        auto tBegin1 = Clock::now();
        rendererBeginFrameMs = durationMs(tBegin0, tBegin1);

        if (beginFrameAccepted)
        {
            renderAccepted = 1.0;
            CPU_SCOPED_TIMER("Runtime Render Frame");
            const bool imguiEnabled = (m_ctx->config != nullptr) ? m_ctx->config->enableImGui : true;

            auto tRenderWork0 = Clock::now();

            // ImGui: begin new frame (must be before any ImGui:: calls)
            if (imguiEnabled)
            {
                renderer.ImGuiNewFrame();
            }

            // Debug overlay — draws ImGui windows for FPS, memory, ECS stats
            if (imguiEnabled && m_ctx->debugOverlay)
            {
                m_ctx->debugOverlay->Draw(*m_ctx);
            }

            // Phase 14: scene primitive submission (ECS -> bindless mesh draws).
            if (m_ctx->registry != nullptr && m_ctx->assetRegistry != nullptr)
            {
                CPU_SCOPED_TIMER("Runtime Scene Submission");
                bool enableSSAO = false;
                f32 ssaoRadius = 0.5f;
                f32 ssaoBias = 0.025f;
                f32 ssaoIntensity = 1.0f;
                Scene::AntiAliasingMode antiAliasingMode = Scene::AntiAliasingMode::None;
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

                (void)enableOcclusionCulling;

                ECS::Query<ECS::Read<Scene::PostProcessSettingsComponent>> postProcessQuery(*m_ctx->registry);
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

                ECS::Query<ECS::Read<Scene::MeshComponent>, ECS::Read<Scene::TransformComponent>> meshQuery(*m_ctx->registry);
                meshQuery.ForEachWithEntity(
                    [this, &renderer, &cameraFrustum, hasCameraFrustum, enableFrustumCulling]
                    (ECS::Entity entity, const Scene::MeshComponent& mesh, const Scene::TransformComponent& transform)
                    {
                        if (!mesh.visible)
                        {
                            return;
                        }

                        const Asset::AssetHandleBase handle =
                            GetPrimitiveMeshHandle(*m_ctx, mesh.geometryType);
                        const bool usingBuiltInPrimitiveMesh = true;

                        if (!handle.IsValid())
                        {
                            return;
                        }

                        if (usingBuiltInPrimitiveMesh)
                        {
                            const u32 primitiveIndex = static_cast<u32>(mesh.geometryType);
                            if (primitiveIndex >= 6)
                            {
                                return;
                            }

                            MeshViewCacheEntry cachedMesh{};
                            if (!TryGetCachedMeshView(handle, cachedMesh) || cachedMesh.indexCount == 0)
                            {
                                return;
                            }

                            Mat4x4 model = transform.worldMatrix;

                            Render::BindlessMeshDrawDesc draw{};
                            draw.meshKey = BuildMeshKey(handle);
                            draw.vertexData = cachedMesh.vertexData;
                            draw.indexData = cachedMesh.indexData;
                            draw.vertexStride = cachedMesh.vertexStride;
                            draw.indexElementSize = cachedMesh.indexElementSize;
                            draw.model = model;

                            const Scene::SkeletalMeshComponent* skeletalMeshComp =
                                m_ctx->registry->TryGetComponent<Scene::SkeletalMeshComponent>(entity);
                            const Scene::SkeletalPoseComponent* skeletalPoseComp =
                                m_ctx->registry->TryGetComponent<Scene::SkeletalPoseComponent>(entity);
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

                            const u32 subMeshCount = cachedMesh.subMeshCount > 0
                                ? cachedMesh.subMeshCount
                                : 1u;
                            if (cachedMesh.subMeshCount == 0 && mesh.meshAssetId.IsValid() && mesh.materialSlots.size() > 1)
                            {
                                static u64 s_lastNoSubmeshWarnMeshKey = 0;
                                if (s_lastNoSubmeshWarnMeshKey != draw.meshKey)
                                {
                                    s_lastNoSubmeshWarnMeshKey = draw.meshKey;
                                    GEN_LOG_WARN(
                                        kLogCategory,
                                        "[SubmeshDebug] meshKey=%llu has materialSlotCount=%u but no submesh metadata; rendering single material range. Reimport mesh to regenerate .gena with submeshes.",
                                        static_cast<unsigned long long>(draw.meshKey),
                                        static_cast<unsigned int>(mesh.materialSlots.size()));
                                }
                            }

                            const Scene::MaterialComponent* material =
                                m_ctx->registry->TryGetComponent<Scene::MaterialComponent>(entity);

                            for (u32 subMeshIndex = 0; subMeshIndex < subMeshCount; ++subMeshIndex)
                            {
                                Render::BindlessMeshDrawDesc subDraw = draw;
                                const bool subMeshCastShadows = mesh.GetSubMeshCastShadows(subMeshIndex);
                                subDraw.castShadows = mesh.castShadows && subMeshCastShadows;
                                subDraw.enableSkinning = entityEnableSkinning;
                                subDraw.bonePaletteOffset = entityBonePaletteOffset;
                                subDraw.boneCount = entityBoneCount;
                                if (cachedMesh.subMeshCount > 0)
                                {
                                    Asset::GenaMeshSubMesh subMesh{};
                                    std::memcpy(
                                        &subMesh,
                                        cachedMesh.subMeshData.Data() + (static_cast<usize>(subMeshIndex) * cachedMesh.subMeshStride),
                                        sizeof(Asset::GenaMeshSubMesh));
                                    subDraw.indexOffset = subMesh.indexOffset;
                                    subDraw.indexCount = subMesh.indexCount;
                                }
                                else
                                {
                                    subDraw.indexOffset = 0;
                                    subDraw.indexCount = cachedMesh.indexCount;
                                }

                                AABB localBounds{};
                                if (TryComputeLocalSubMeshBounds(
                                        cachedMesh.vertexData,
                                        cachedMesh.indexData,
                                        cachedMesh.vertexCount,
                                        cachedMesh.vertexStride,
                                        cachedMesh.indexElementSize,
                                        cachedMesh.subMeshData,
                                        cachedMesh.subMeshCount,
                                        cachedMesh.subMeshStride,
                                        subMeshIndex,
                                        subDraw.indexOffset,
                                        subDraw.indexCount,
                                        localBounds)
                                    && !IsSubMeshVisibleInFrustum(
                                        cameraFrustum,
                                        hasCameraFrustum,
                                        enableFrustumCulling,
                                        localBounds,
                                        model))
                                {
                                    continue;
                                }

                                subDraw.textureIndex = 0;
                                subDraw.baseColor = Vec4::One();
                                if (material)
                                {
                                    subDraw.textureIndex = material->textureIndex;
                                    subDraw.baseColor = material->baseColor;
                                    subDraw.materialType = static_cast<Render::BindlessMeshDrawDesc::MaterialType>(
                                        static_cast<u32>(material->materialType));
                                    subDraw.roughness = material->roughness;
                                    subDraw.specular = material->specular;
                                    subDraw.metallic = material->metallic;
                                    subDraw.alphaType = static_cast<Render::BindlessMeshDrawDesc::AlphaType>(
                                        static_cast<u32>(material->alphaType));
                                    subDraw.alphaCutoff = material->alphaCutoff;
                                    subDraw.uvType = static_cast<Render::BindlessMeshDrawDesc::UVType>(
                                        static_cast<u32>(material->uvType));
                                    subDraw.uvTiling = material->uvTiling;
                                    subDraw.uvOffset = material->uvOffset;
                                    subDraw.uvScrollSpeed = material->uvScrollSpeed;
                                    subDraw.uvRotationSpeed = material->uvRotationSpeed;
                                    subDraw.emissiveColor = material->emissiveColor;
                                    subDraw.emissiveIntensity = material->emissiveIntensity;
                                    subDraw.emissiveTextureIndex = Genesis::kInvalidIndex;
                                    subDraw.windEnabled = material->windEnabled;
                                    subDraw.windDistributionType = static_cast<Render::BindlessMeshDrawDesc::WindDistributionType>(
                                        static_cast<u32>(material->windDistributionType));
                                    subDraw.windAmplitude = material->windAmplitude;
                                    subDraw.windFrequency = material->windFrequency;
                                    subDraw.windStiffness = material->windStiffness;
                                    subDraw.windGustStrength = material->windGustStrength;
                                }
                                renderer.SubmitBindlessMeshDraw(subDraw);
                            }
                            return;
                        }

                        MeshViewCacheEntry meshView{};
                        if (!TryGetCachedMeshView(handle, meshView))
                        {
                            return;
                        }

                        if (meshView.indexCount == 0)
                        {
                            return;
                        }

                        Mat4x4 model = transform.worldMatrix;

                        Render::BindlessMeshDrawDesc draw{};
                        draw.meshKey = BuildMeshKey(handle);
                        draw.vertexData = meshView.vertexData;
                        draw.indexData = meshView.indexData;
                        draw.vertexStride = meshView.vertexStride;
                        draw.indexElementSize = meshView.indexElementSize;
                        draw.model = model;

                        const Scene::SkeletalMeshComponent* skeletalMeshComp =
                            m_ctx->registry->TryGetComponent<Scene::SkeletalMeshComponent>(entity);
                        const Scene::SkeletalPoseComponent* skeletalPoseComp =
                            m_ctx->registry->TryGetComponent<Scene::SkeletalPoseComponent>(entity);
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

                        const u32 subMeshCount = meshView.subMeshCount > 0
                            ? meshView.subMeshCount
                            : 1u;
                        if (meshView.subMeshCount == 0 && mesh.meshAssetId.IsValid() && mesh.materialSlots.size() > 1)
                        {
                            static u64 s_lastNoSubmeshWarnMeshKey = 0;
                            if (s_lastNoSubmeshWarnMeshKey != draw.meshKey)
                            {
                                s_lastNoSubmeshWarnMeshKey = draw.meshKey;
                                GEN_LOG_WARN(
                                    kLogCategory,
                                    "[SubmeshDebug] meshKey=%llu has materialSlotCount=%u but no submesh metadata; rendering single material range. Reimport mesh to regenerate .gena with submeshes.",
                                    static_cast<unsigned long long>(draw.meshKey),
                                    static_cast<unsigned int>(mesh.materialSlots.size()));
                            }
                        }

                            const Scene::MaterialComponent* material =
                                m_ctx->registry->TryGetComponent<Scene::MaterialComponent>(entity);

                        for (u32 subMeshIndex = 0; subMeshIndex < subMeshCount; ++subMeshIndex)
                        {
                            Render::BindlessMeshDrawDesc subDraw = draw;
                            const bool subMeshCastShadows = mesh.GetSubMeshCastShadows(subMeshIndex);
                            subDraw.castShadows = mesh.castShadows && subMeshCastShadows;
                            subDraw.enableSkinning = entityEnableSkinning;
                            subDraw.bonePaletteOffset = entityBonePaletteOffset;
                            subDraw.boneCount = entityBoneCount;
                            if (meshView.subMeshCount > 0)
                            {
                                Asset::GenaMeshSubMesh subMesh{};
                                std::memcpy(
                                    &subMesh,
                                    meshView.subMeshData.Data() + (static_cast<usize>(subMeshIndex) * meshView.subMeshStride),
                                    sizeof(Asset::GenaMeshSubMesh));
                                subDraw.indexOffset = subMesh.indexOffset;
                                subDraw.indexCount = subMesh.indexCount;
                            }
                            else
                            {
                                subDraw.indexOffset = 0;
                                subDraw.indexCount = meshView.indexCount;
                            }

                            AABB localBounds{};
                                if (TryComputeLocalSubMeshBounds(
                                    meshView.vertexData,
                                    meshView.indexData,
                                    meshView.vertexCount,
                                    meshView.vertexStride,
                                    meshView.indexElementSize,
                                    meshView.subMeshData,
                                    meshView.subMeshCount,
                                    meshView.subMeshStride,
                                    subMeshIndex,
                                    subDraw.indexOffset,
                                    subDraw.indexCount,
                                    localBounds)
                                && !IsSubMeshVisibleInFrustum(
                                    cameraFrustum,
                                    hasCameraFrustum,
                                    enableFrustumCulling,
                                    localBounds,
                                    model))
                            {
                                continue;
                            }

                            subDraw.textureIndex = 0;
                            subDraw.baseColor = Vec4::One();
                            if (material)
                            {
                                subDraw.textureIndex = material->textureIndex;
                                subDraw.baseColor = material->baseColor;
                                subDraw.materialType = static_cast<Render::BindlessMeshDrawDesc::MaterialType>(
                                    static_cast<u32>(material->materialType));
                                subDraw.roughness = material->roughness;
                                subDraw.specular = material->specular;
                                subDraw.metallic = material->metallic;
                                subDraw.alphaType = static_cast<Render::BindlessMeshDrawDesc::AlphaType>(
                                    static_cast<u32>(material->alphaType));
                                subDraw.alphaCutoff = material->alphaCutoff;
                                subDraw.uvType = static_cast<Render::BindlessMeshDrawDesc::UVType>(
                                    static_cast<u32>(material->uvType));
                                subDraw.uvTiling = material->uvTiling;
                                subDraw.uvOffset = material->uvOffset;
                                subDraw.uvScrollSpeed = material->uvScrollSpeed;
                                subDraw.uvRotationSpeed = material->uvRotationSpeed;
                                subDraw.emissiveColor = material->emissiveColor;
                                subDraw.emissiveIntensity = material->emissiveIntensity;
                                subDraw.emissiveTextureIndex = Genesis::kInvalidIndex;
                                subDraw.windEnabled = material->windEnabled;
                                subDraw.windDistributionType = static_cast<Render::BindlessMeshDrawDesc::WindDistributionType>(
                                    static_cast<u32>(material->windDistributionType));
                                subDraw.windAmplitude = material->windAmplitude;
                                subDraw.windFrequency = material->windFrequency;
                                subDraw.windStiffness = material->windStiffness;
                                subDraw.windGustStrength = material->windGustStrength;
                            }
                            renderer.SubmitBindlessMeshDraw(subDraw);
                        }
                    });
            }

            {
                CPU_SCOPED_TIMER("Runtime DrawSubmittedMeshes");
                renderer.DrawSubmittedBindlessMeshes();
            }

            // ImGui: render pass (draws overlay on backbuffer)
            if (imguiEnabled)
            {
                renderer.ImGuiRenderPass();
            }

            auto tRenderWork1 = Clock::now();
            rendererWorkMs = durationMs(tRenderWork0, tRenderWork1);

            {
                CPU_SCOPED_TIMER("Runtime Renderer EndFrame");
                auto tEnd0 = Clock::now();
                renderer.EndFrame();
                auto tEnd1 = Clock::now();
                rendererEndFrameMs = durationMs(tEnd0, tEnd1);
            }
        }

        auto frameT1 = Clock::now();
        const double frameMs = durationMs(frameT0, frameT1);
        const double rendererTotalMs = rendererBeginFrameMs + rendererWorkMs + rendererEndFrameMs;
        const double nonRenderGapMs = (frameMs > rendererTotalMs) ? (frameMs - rendererTotalMs) : 0.0;

        TracyPlot("Runtime/MainLoop/FrameMs", frameMs);
        TracyPlot("Runtime/MainLoop/PlatformBeginMs", platformBeginMs);
        TracyPlot("Runtime/MainLoop/UpdateAndPrepMs", updateAndPrepMs);
        TracyPlot("Runtime/MainLoop/RendererBeginFrameMs", rendererBeginFrameMs);
        TracyPlot("Runtime/MainLoop/RendererWorkMs", rendererWorkMs);
        TracyPlot("Runtime/MainLoop/RendererEndFrameMs", rendererEndFrameMs);
        TracyPlot("Runtime/MainLoop/RendererTotalMs", rendererTotalMs);
        TracyPlot("Runtime/MainLoop/NonRenderGapMs", nonRenderGapMs);
        TracyPlot("Runtime/MainLoop/RenderAccepted", renderAccepted);

        ++m_frameCount;
    }

    m_isRunning = false;
    GEN_LOG_INFO(kLogCategory, "[MainLoop] Exited after %llu frames", m_frameCount);
}

void MainLoop::Shutdown()
{
    ClearMeshViewCache();

    m_ctx = nullptr;
    m_isRunning = false;
    m_quitRequested = false;

    GEN_LOG_INFO(kLogCategory, "[MainLoop] Shutdown");
}

void MainLoop::RequestQuit()
{
    m_quitRequested = true;
}

} // namespace Genesis::Runtime
