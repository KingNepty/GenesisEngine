/// @file MainLoop.cpp
/// @brief Implementation of the engine main loop.
/// @details Fixed + variable timestep loop with render preparation.
///          PollInput → FixedUpdate → Update → RenderPrep → Render → Present

#include <Genesis/Runtime/MainLoop.h>
#include <Genesis/Runtime/EngineContext.h>
#include <Genesis/Runtime/EngineConfig.h>
#include <Genesis/Runtime/DebugOverlay.h>
#include <Genesis/Runtime/FlyCamera.h>
#include <Genesis/Runtime/MaterialResolver.h>
#include <Genesis/Runtime/RenderPrepSystem.h>
#include <Genesis/Runtime/Profiling/CPUTimer.h>

#include <Genesis/Asset/AssetRegistry.h>
#include <Genesis/Asset/AssetLoader.h>
#include <Genesis/Asset/GenaReader.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Types.h>
#include <Genesis/Core/Log/Log.h>
#include <Genesis/Core/Memory/SystemAllocator.h>
#include <Genesis/Core/Memory/FrameAllocator.h>
#include <Genesis/JobSystem/JobSystem.h>
#include <Genesis/Platform/Platform.h>
#include <Genesis/Platform/Window.h>
#include <Genesis/Platform/Input.h>
#include <Genesis/Platform/Timer.h>
#include <Genesis/Renderer/Renderer.h>
#include <Genesis/ECS/SystemScheduler.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/Physics/PhysicsSystem.h>
#include <Genesis/Scene/CameraComponent.h>
#include <Genesis/Scene/ActiveComponent.h>
#include <Genesis/Scene/MeshComponent.h>
#include <Genesis/Scene/TransformSystem.h>
#include <Genesis/Scene/MaterialComponent.h>
#include <Genesis/Scene/SkeletalAnimationComponent.h>
#include <Genesis/Scene/SkeletalAnimationBinding.h>
#include <Genesis/Scene/ParticleSystemComponent.h>
#include <Genesis/Scene/RenderSettingsComponent.h>
#include <Genesis/Scene/PostProcessSettingsComponent.h>
#include <Genesis/Scene/LightComponent.h>
#include <Genesis/Scene/TerrainComponent.h>
#include <Genesis/Scene/TerrainSystem.h>
#include <Genesis/Core/Math/Frustum.h>
#include <Genesis/Core/Math/AABB.h>

#include <glm/common.hpp>

#include <tracy/Tracy.hpp>

#include <chrono>
#include <cstring>
#include <algorithm>
#include <cmath>
#include <unordered_set>
#include <vector>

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
        case Scene::MeshGeometryType::TerrainPatch: return ctx.terrainMeshHandle;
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

void PrepareTerrainPaintDrawData(Scene::TerrainComponent& terrain,
                                 MaterialResolver& materialResolver,
                                 Render::Renderer& renderer,
                                 Render::BindlessMeshDrawDesc& draw)
{
    Scene::EnsureTerrainSplatMaps(terrain);

    const u32 maxLayerCount = std::min(
        static_cast<u32>(Scene::TerrainComponent::MaxPaintLayers),
        Render::BindlessMeshDrawDesc::kMaxTerrainPaintLayers);
    u32 terrainLayerSpan = 0u;
    for (u32 layerIndex = 0; layerIndex < maxLayerCount; ++layerIndex)
    {
        if (terrain.paintLayerUsed[layerIndex])
        {
            terrainLayerSpan = layerIndex + 1u;
        }
    }

    draw.terrainPaintLayerCount = terrainLayerSpan;
    draw.terrainSplatMapCount = 0u;

    std::fill(
        draw.terrainSplatTextureIndices,
        draw.terrainSplatTextureIndices + Render::BindlessMeshDrawDesc::kMaxTerrainSplatMaps,
        Genesis::kInvalidIndex);
    std::fill(
        draw.terrainLayerAlbedoTextureIndices,
        draw.terrainLayerAlbedoTextureIndices + Render::BindlessMeshDrawDesc::kMaxTerrainPaintLayers,
        Genesis::kInvalidIndex);
    std::fill(
        draw.terrainLayerNormalTextureIndices,
        draw.terrainLayerNormalTextureIndices + Render::BindlessMeshDrawDesc::kMaxTerrainPaintLayers,
        Genesis::kInvalidIndex);
    std::fill(
        draw.terrainLayerOrmTextureIndices,
        draw.terrainLayerOrmTextureIndices + Render::BindlessMeshDrawDesc::kMaxTerrainPaintLayers,
        Genesis::kInvalidIndex);
    std::fill(
        draw.terrainLayerBaseColors,
        draw.terrainLayerBaseColors + Render::BindlessMeshDrawDesc::kMaxTerrainPaintLayers,
        Vec4(0.0f));
    std::fill(
        draw.terrainLayerTiling,
        draw.terrainLayerTiling + Render::BindlessMeshDrawDesc::kMaxTerrainPaintLayers,
        1.0f);

    if (!terrain.weightmaps.empty() && terrain.weightmaps[0].gpuTexture.IsValid())
    {
        draw.terrainSplatMapCount = 1u;
        draw.terrainSplatTextureIndices[0] = terrain.weightmaps[0].gpuTexture.index;
    }

    auto resolveTextureAsset = [&](Asset::AssetID textureAssetId, u32& outTextureIndex)
    {
        outTextureIndex = Genesis::kInvalidIndex;
        if (!textureAssetId.IsValid())
        {
            return;
        }

        u32 resolvedTextureIndex = 0u;
        if (materialResolver.TryResolveTextureIndex(textureAssetId, renderer, resolvedTextureIndex))
        {
            outTextureIndex = resolvedTextureIndex;
        }
    };

    bool assignedFallbackMaterial = false;
    for (u32 layerIndex = 0; layerIndex < maxLayerCount; ++layerIndex)
    {
        if (!terrain.paintLayerUsed[layerIndex])
        {
            continue;
        }

        if (terrain.paintLayers[layerIndex].weightmapIndex != 0u
            || terrain.paintLayers[layerIndex].channelIndex != layerIndex)
        {
            GEN_LOG_WARN(
                kLogCategory,
                "[TerrainPaint] Unexpected layer mapping in runtime draw prep. slot=%u weightmap=%u channel=%u (expected 0/%u).",
                layerIndex,
                terrain.paintLayers[layerIndex].weightmapIndex,
                terrain.paintLayers[layerIndex].channelIndex,
                layerIndex);
        }

        const Scene::TerrainMaterialLayer& layer = terrain.paintLayers[layerIndex];
        draw.terrainLayerTiling[layerIndex] = std::max(layer.tiling, 0.01f);

        if (!layer.visible)
        {
            continue;
        }

        // Keep unresolved but visible layers paint-visible via a flat fallback color.
        draw.terrainLayerBaseColors[layerIndex] = Vec4(1.0f, 1.0f, 1.0f, 1.0f);

        if (!layer.material.IsValid())
        {
            continue;
        }

        Scene::MaterialComponent layerMaterial{};
        if (!materialResolver.TryResolveMaterialAsset(layer.material, layerMaterial))
        {
            continue;
        }

        draw.terrainLayerBaseColors[layerIndex] = layerMaterial.baseColor;

        u32 albedoTextureIndex = layerMaterial.textureIndex;
        if (layerMaterial.albedoTextureAssetId.IsValid())
        {
            u32 resolvedAlbedo = 0u;
            if (materialResolver.TryResolveTextureIndex(layerMaterial.albedoTextureAssetId, renderer, resolvedAlbedo))
            {
                albedoTextureIndex = resolvedAlbedo;
            }
        }
        draw.terrainLayerAlbedoTextureIndices[layerIndex] = albedoTextureIndex;

        if (layerMaterial.normalTextureAssetId.IsValid())
        {
            resolveTextureAsset(layerMaterial.normalTextureAssetId, draw.terrainLayerNormalTextureIndices[layerIndex]);
        }
        else
        {
            resolveTextureAsset(layer.normalTexture, draw.terrainLayerNormalTextureIndices[layerIndex]);
        }
        resolveTextureAsset(layer.ormTexture, draw.terrainLayerOrmTextureIndices[layerIndex]);

        if (!assignedFallbackMaterial)
        {
            draw.textureIndex = albedoTextureIndex;
            draw.uvTiling = Vec2(draw.terrainLayerTiling[layerIndex], draw.terrainLayerTiling[layerIndex]);
            draw.roughness = layerMaterial.roughness;
            draw.specular = layerMaterial.specular;
            draw.metallic = layerMaterial.metallic;
            assignedFallbackMaterial = true;
        }
    }
}

[[nodiscard]] static u64 BuildStableAssetKey(Asset::AssetID assetId)
{
    if (!assetId.IsValid())
    {
        return 0;
    }

    return assetId.high ^ (assetId.low + 0x9e3779b97f4a7c15ull + (assetId.high << 6ull) + (assetId.high >> 2ull));
}

[[nodiscard]] static u32 PackFloatBits(f32 value)
{
    u32 bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

[[nodiscard]] static u64 HashCombine(u64 seed, u64 value)
{
    return seed ^ (value + 0x9e3779b97f4a7c15ull + (seed << 6ull) + (seed >> 2ull));
}

[[nodiscard]] static u64 BuildSubmissionMaterialKey(const Scene::MaterialComponent& material)
{
    u64 key = 0xcbf29ce484222325ull;
    key = HashCombine(key, static_cast<u64>(material.textureIndex));
    key = HashCombine(key, BuildStableAssetKey(material.albedoTextureAssetId));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(material.baseColor.x)));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(material.baseColor.y)));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(material.baseColor.z)));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(material.baseColor.w)));
    key = HashCombine(key, static_cast<u64>(material.materialType));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(material.roughness)));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(material.specular)));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(material.metallic)));
    key = HashCombine(key, static_cast<u64>(material.alphaType));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(material.alphaCutoff)));
    key = HashCombine(key, static_cast<u64>(material.uvType));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(material.uvTiling.x)));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(material.uvTiling.y)));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(material.uvOffset.x)));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(material.uvOffset.y)));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(material.uvScrollSpeed.x)));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(material.uvScrollSpeed.y)));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(material.uvRotationSpeed)));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(material.emissiveColor.x)));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(material.emissiveColor.y)));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(material.emissiveColor.z)));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(material.emissiveIntensity)));
    key = HashCombine(key, BuildStableAssetKey(material.emissiveTextureAssetId));
    key = HashCombine(key, material.windEnabled ? 1ull : 0ull);
    key = HashCombine(key, static_cast<u64>(material.windDistributionType));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(material.windAmplitude)));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(material.windFrequency)));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(material.windStiffness)));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(material.windGustStrength)));
    return key;
}

[[nodiscard]] static bool IsTransparentSubmissionMaterial(const Scene::MaterialComponent& material)
{
    return material.alphaType == Scene::AlphaType::Transparent
        || material.materialType == Scene::MaterialType::Translucent;
}

[[nodiscard]] static u64 BuildSubmissionBatchKey(u64 meshKey,
                                                 u32 indexOffset,
                                                 u32 indexCount,
                                                 bool transparent,
                                                 bool enableSkinning,
                                                 u64 materialKey)
{
    u64 key = 0xcbf29ce484222325ull;
    key = HashCombine(key, transparent ? 1ull : 0ull);
    key = HashCombine(key, enableSkinning ? 1ull : 0ull);
    key = HashCombine(key, meshKey);
    key = HashCombine(key, static_cast<u64>(indexOffset));
    key = HashCombine(key, static_cast<u64>(indexCount));
    key = HashCombine(key, materialKey);
    return key;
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

struct RuntimeParticleInstance
{
    Vec3 position = Vec3::Zero();
    Vec3 velocity = Vec3::Zero();
    Vec3 gravity = Vec3::Zero();
    Vec4 startColor = Vec4::One();
    Vec4 endColor = Vec4::One();
    f32 startSize = 0.1f;
    f32 endSize = 0.1f;
    f32 age = 0.0f;
    f32 lifetime = 1.0f;
    bool localSpace = false;
};

struct ParticleEmitterRuntimeState
{
    f32 simTime = 0.0f;
    f32 spawnAccumulator = 0.0f;
    u32 spawnCounter = 0;
    std::vector<RuntimeParticleInstance> aliveParticles{};
};

struct ParticleSpawnSample
{
    Vec3 localPosition = Vec3::Zero();
    Vec3 localDirection = Vec3::Up();
};

static std::unordered_map<u64, ParticleEmitterRuntimeState> s_runtimeParticleEmitterStates;

[[nodiscard]] static u64 BuildParticleEmitterRuntimeKey(ECS::Entity entity)
{
    return (static_cast<u64>(entity.generation) << 32ull) | static_cast<u64>(entity.index);
}

[[nodiscard]] static u32 HashParticleSeed(u32 value)
{
    value ^= value >> 16u;
    value *= 0x7feb352du;
    value ^= value >> 15u;
    value *= 0x846ca68bu;
    value ^= value >> 16u;
    return value;
}

[[nodiscard]] static f32 ParticleRandomUnit(u32 seed)
{
    const u32 hashed = HashParticleSeed(seed);
    return static_cast<f32>(hashed & 0x00ffffffu) / 16777215.0f;
}

[[nodiscard]] static f32 ParticleRandomRange(u32 seed, f32 minValue, f32 maxValue)
{
    return minValue + ((maxValue - minValue) * ParticleRandomUnit(seed));
}

[[nodiscard]] static Vec3 GenerateParticleLocalDirection(u32 seed)
{
    const f32 theta = ParticleRandomUnit(seed ^ 0x9e3779b9u) * Genesis::kTwoPi;
    const f32 y = 0.35f + (ParticleRandomUnit(seed ^ 0x68bc21ebu) * 0.65f);
    const f32 radial = std::sqrt(std::max(0.0f, 1.0f - (y * y)));
    const Vec3 direction(radial * std::cos(theta), y, radial * std::sin(theta));
    const Vec3 normalized = direction.NormalizedSafe();
    return normalized.LengthSquared() > kEpsilon ? normalized : Vec3::Up();
}

[[nodiscard]] static ParticleSpawnSample GenerateParticleSpawnSample(const Scene::ParticleSystemComponent& particleSystem,
                                                                    u32 seedBase)
{
    ParticleSpawnSample sample{};

    switch (particleSystem.shapeType)
    {
        case Scene::ParticleShapeType::Cone:
        {
            const f32 coneLength = std::max(particleSystem.coneLength, 0.001f);
            const f32 coneRadius = std::max(particleSystem.coneRadius, 0.001f);
            const f32 angleRad = DegToRad(std::max(0.0f, std::min(particleSystem.coneAngleDegrees, 89.0f)));

            const f32 h = particleSystem.coneEmitFromVolume
                ? ParticleRandomRange(seedBase ^ 0x4d2c6dfbu, 0.0f, coneLength)
                : coneLength;
            const f32 ringRadiusAtHeight = coneRadius * (h / coneLength);
            const f32 radial = std::sqrt(ParticleRandomUnit(seedBase ^ 0x7f4a7c15u)) * ringRadiusAtHeight;
            const f32 theta = ParticleRandomUnit(seedBase ^ 0x85ebca6bu) * Genesis::kTwoPi;

            sample.localPosition = Vec3(std::cos(theta) * radial,
                                        h,
                                        std::sin(theta) * radial);

            const f32 dirTheta = ParticleRandomUnit(seedBase ^ 0xc2b2ae35u) * Genesis::kTwoPi;
            const f32 sinA = std::sin(angleRad);
            const f32 cosA = std::cos(angleRad);
            sample.localDirection = Vec3(std::cos(dirTheta) * sinA,
                                         cosA,
                                         std::sin(dirTheta) * sinA).NormalizedSafe();
            break;
        }
        case Scene::ParticleShapeType::Sphere:
        {
            const f32 radius = std::max(particleSystem.sphereRadius, 0.001f);
            const f32 y = ParticleRandomRange(seedBase ^ 0x27d4eb2fu, -1.0f, 1.0f);
            const f32 theta = ParticleRandomUnit(seedBase ^ 0x165667b1u) * Genesis::kTwoPi;
            const f32 ring = std::sqrt(std::max(0.0f, 1.0f - (y * y)));
            const Vec3 dir(std::cos(theta) * ring, y, std::sin(theta) * ring);
            const f32 distance = particleSystem.sphereEmitFromVolume
                ? (radius * std::cbrt(ParticleRandomUnit(seedBase ^ 0x9e3779b9u)))
                : radius;
            sample.localDirection = dir.NormalizedSafe();
            sample.localPosition = sample.localDirection * distance;
            break;
        }
        case Scene::ParticleShapeType::Box:
        {
            const Vec3 extents(
                std::max(particleSystem.boxExtents.x, 0.0f),
                std::max(particleSystem.boxExtents.y, 0.0f),
                std::max(particleSystem.boxExtents.z, 0.0f));

            sample.localPosition = Vec3(
                ParticleRandomRange(seedBase ^ 0x243f6a88u, -extents.x, extents.x),
                ParticleRandomRange(seedBase ^ 0x85a308d3u, -extents.y, extents.y),
                ParticleRandomRange(seedBase ^ 0x13198a2eu, -extents.z, extents.z));
            sample.localDirection = sample.localPosition.NormalizedSafe();
            break;
        }
        case Scene::ParticleShapeType::Cylinder:
        {
            const f32 radius = std::max(particleSystem.cylinderRadius, 0.001f);
            const f32 height = std::max(particleSystem.cylinderHeight, 0.001f);
            const f32 theta = ParticleRandomUnit(seedBase ^ 0xa4093822u) * Genesis::kTwoPi;
            const f32 radial = particleSystem.cylinderEmitFromVolume
                ? (std::sqrt(ParticleRandomUnit(seedBase ^ 0x299f31d0u)) * radius)
                : radius;
            const f32 y = ParticleRandomRange(seedBase ^ 0x082efa98u, -height * 0.5f, height * 0.5f);
            sample.localPosition = Vec3(std::cos(theta) * radial,
                                        y,
                                        std::sin(theta) * radial);
            sample.localDirection = Vec3(std::cos(theta), 0.15f, std::sin(theta)).NormalizedSafe();
            break;
        }
        case Scene::ParticleShapeType::Hemisphere:
        {
            const f32 radius = std::max(particleSystem.hemisphereRadius, 0.001f);
            const f32 y = ParticleRandomUnit(seedBase ^ 0x452821e6u);
            const f32 theta = ParticleRandomUnit(seedBase ^ 0x38d01377u) * Genesis::kTwoPi;
            const f32 ring = std::sqrt(std::max(0.0f, 1.0f - (y * y)));
            const Vec3 dir(std::cos(theta) * ring, y, std::sin(theta) * ring);
            const f32 distance = particleSystem.hemisphereEmitFromVolume
                ? (radius * std::cbrt(ParticleRandomUnit(seedBase ^ 0xbe5466cfu)))
                : radius;
            sample.localDirection = dir.NormalizedSafe();
            sample.localPosition = sample.localDirection * distance;
            break;
        }
        default:
            sample.localDirection = GenerateParticleLocalDirection(seedBase ^ 0x36ac13fdu);
            sample.localPosition = Vec3::Zero();
            break;
    }

    if (sample.localDirection.LengthSquared() <= kEpsilon)
    {
        sample.localDirection = Vec3::Up();
    }

    return sample;
}

[[nodiscard]] static Mat4x4 BuildBillboardPlaneModel(const Vec3& worldPosition,
                                                      f32 size,
                                                      const Vec3& cameraPosition)
{
    const Vec3 toCamera = Vec3(cameraPosition - worldPosition);
    Vec3 forward = toCamera.NormalizedSafe();
    if (forward.LengthSquared() <= kEpsilon)
    {
        forward = Vec3::Forward();
    }

    Vec3 upReference = Vec3::Up();
    if (std::fabs(Dot(forward, upReference)) > 0.98f)
    {
        upReference = Vec3::Forward();
    }

    Vec3 right = Cross(upReference, forward).NormalizedSafe();
    if (right.LengthSquared() <= kEpsilon)
    {
        right = Vec3::Right();
    }

    Vec3 up = Cross(forward, right).NormalizedSafe();
    if (up.LengthSquared() <= kEpsilon)
    {
        up = Vec3::Up();
    }

    const Vec3 c0 = right * size;
    const Vec3 c1 = forward * size;
    const Vec3 c2 = up * size;

    return Mat4x4(
        c0.x, c1.x, c2.x, worldPosition.x,
        c0.y, c1.y, c2.y, worldPosition.y,
        c0.z, c1.z, c2.z, worldPosition.z,
        0.0f, 0.0f, 0.0f, 1.0f);
}

[[nodiscard]] static bool EnsureDefaultSoftParticleTexture(Render::Renderer& renderer,
                                                           u32& outTextureIndex)
{
    static bool s_registered = false;
    static u32 s_textureIndex = 0;

    if (s_registered)
    {
        outTextureIndex = s_textureIndex;
        return true;
    }

    constexpr u32 kSize = 64u;
    std::vector<u8> pixels(static_cast<usize>(kSize) * static_cast<usize>(kSize) * 4u, 0u);
    for (u32 y = 0; y < kSize; ++y)
    {
        for (u32 x = 0; x < kSize; ++x)
        {
            const f32 nx = ((static_cast<f32>(x) + 0.5f) / static_cast<f32>(kSize)) * 2.0f - 1.0f;
            const f32 ny = ((static_cast<f32>(y) + 0.5f) / static_cast<f32>(kSize)) * 2.0f - 1.0f;
            const f32 distance = std::sqrt(nx * nx + ny * ny);

            const f32 edge0 = 1.0f;
            const f32 edge1 = 0.2f;
            const f32 t = Clamp((edge0 - distance) / (edge0 - edge1), 0.0f, 1.0f);
            const f32 alpha = t * t * (3.0f - 2.0f * t);

            const usize base = (static_cast<usize>(y) * static_cast<usize>(kSize) + static_cast<usize>(x)) * 4u;
            pixels[base + 0] = 255u;
            pixels[base + 1] = 255u;
            pixels[base + 2] = 255u;
            pixels[base + 3] = static_cast<u8>(Clamp(alpha, 0.0f, 1.0f) * 255.0f);
        }
    }

    if (!renderer.RegisterRuntimeTextureRgba8(
            Span<const u8>(pixels.data(), pixels.size()),
            kSize,
            kSize,
            s_textureIndex))
    {
        return false;
    }

    s_registered = true;
    outTextureIndex = s_textureIndex;
    return true;
}

static void UpdateParticleEmitterRuntimeState(const Scene::ParticleSystemComponent& particleSystem,
                                              const Scene::TransformComponent& transform,
                                              f32 deltaTime,
                                              ParticleEmitterRuntimeState& ioState)
{
    const f32 dt = std::max(deltaTime, 0.0f);

    for (usize i = 0; i < ioState.aliveParticles.size();)
    {
        RuntimeParticleInstance& particle = ioState.aliveParticles[i];
        if (particleSystem.playing)
        {
            particle.age += dt;
            particle.velocity = particle.velocity + (particle.gravity * dt);
            particle.position = particle.position + (particle.velocity * dt);
        }

        if (particle.age >= particle.lifetime)
        {
            ioState.aliveParticles[i] = ioState.aliveParticles.back();
            ioState.aliveParticles.pop_back();
            continue;
        }

        ++i;
    }

    if (!particleSystem.playing || particleSystem.maxParticles == 0u || dt <= 0.0f)
    {
        return;
    }

    ioState.simTime += dt;

    const f32 emissionRate = std::max(particleSystem.emissionRate, 0.0f);
    if (emissionRate <= kEpsilon)
    {
        return;
    }

    const f32 clampedDuration = std::max(particleSystem.duration, 0.0f);
    if (!particleSystem.looping)
    {
        if (clampedDuration <= kEpsilon || ioState.simTime > clampedDuration)
        {
            return;
        }
    }

    ioState.spawnAccumulator += emissionRate * dt;
    u32 spawnCount = static_cast<u32>(ioState.spawnAccumulator);
    if (spawnCount == 0u)
    {
        return;
    }
    ioState.spawnAccumulator -= static_cast<f32>(spawnCount);

    const u32 maxParticles = particleSystem.maxParticles;
    const u32 aliveCount = static_cast<u32>(ioState.aliveParticles.size());
    const u32 availableSlots = maxParticles > aliveCount ? (maxParticles - aliveCount) : 0u;
    spawnCount = std::min(spawnCount, availableSlots);
    if (spawnCount == 0u)
    {
        return;
    }

    ioState.aliveParticles.reserve(maxParticles);

    const f32 minLifetime = std::max(0.01f, std::min(particleSystem.lifetimeMin, particleSystem.lifetimeMax));
    const f32 maxLifetime = std::max(minLifetime, std::max(particleSystem.lifetimeMin, particleSystem.lifetimeMax));
    const f32 speedRandomness = std::max(particleSystem.speedRandomness, 0.0f);

    for (u32 i = 0; i < spawnCount; ++i)
    {
        const u32 spawnId = ioState.spawnCounter++;
        const u32 seedBase = particleSystem.randomSeed ^ (spawnId * 747796405u + 2891336453u);

        const f32 lifetime = std::max(0.01f, ParticleRandomRange(seedBase ^ 0xa511e9b3u, minLifetime, maxLifetime));
        const f32 speedScale = 1.0f + ParticleRandomRange(seedBase ^ 0x63d83595u, -speedRandomness, speedRandomness);
        const f32 speed = std::max(0.0f, particleSystem.startSpeed * speedScale);

        const ParticleSpawnSample spawnSample = GenerateParticleSpawnSample(particleSystem, seedBase);

        RuntimeParticleInstance particle{};
        particle.lifetime = lifetime;
        particle.startSize = std::max(0.001f, particleSystem.startSize);
        particle.endSize = std::max(0.001f, particleSystem.endSize);
        particle.startColor = particleSystem.startColor;
        particle.endColor = particleSystem.endColor;
        particle.localSpace = !particleSystem.worldSpace;

        if (particle.localSpace)
        {
            particle.position = spawnSample.localPosition;
            particle.velocity = spawnSample.localDirection * speed;
            particle.gravity = particleSystem.gravity;
        }
        else
        {
            Vec3 worldDirection = transform.worldMatrix.TransformDirection(spawnSample.localDirection).NormalizedSafe();
            if (worldDirection.LengthSquared() <= kEpsilon)
            {
                worldDirection = Vec3::Up();
            }

            particle.position = transform.worldMatrix.TransformPoint(spawnSample.localPosition);
            particle.velocity = worldDirection * speed;
            particle.gravity = particleSystem.gravity;
        }

        ioState.aliveParticles.push_back(particle);
    }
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
    m_materialResolver.Configure(
        ctx.assetDatabase,
        ctx.assetRegistry,
        ctx.assetLoader,
        ctx.projectRootPath);
    m_visibleMeshSubmissions.clear();
    m_visibleMeshSubmissions.reserve(1024);

    GEN_LOG_INFO(kLogCategory, "[MainLoop] Initialized (fixed dt=%.4fs, max steps=%u)",
                 ctx.config->fixedTimestep, ctx.config->maxFixedStepsPerFrame);
}

bool MainLoop::TryGetCachedMeshView(Asset::AssetHandleBase handle, MeshViewCacheEntry& outMesh)
{
    ZoneScopedN("Runtime/TryGetCachedMeshView");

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
        ZoneScopedN("Runtime/ParseMeshViewFromRegistry");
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

void MainLoop::InvalidateMeshViewCache(Asset::AssetHandleBase handle)
{
    ZoneScopedN("Runtime/InvalidateMeshViewCache");

    if (!handle.IsValid())
    {
        return;
    }

    m_meshViewCache.erase(BuildMeshKey(handle));
}

bool MainLoop::TryResolveSubmissionMaterial(const Scene::MeshComponent& mesh,
                                            Asset::AssetID slotMaterialAssetId,
                                            u32 importedSlotIndex,
                                            const Scene::MaterialComponent* entityMaterial,
                                            Scene::MaterialComponent& outMaterial)
{
    const MaterialResolveRequest request{
        mesh.meshAssetId,
        mesh.materialAssetId,
        slotMaterialAssetId,
        importedSlotIndex,
        entityMaterial,
        nullptr};
    return m_materialResolver.TryResolveEffectiveMaterial(request, outMaterial);
}

bool MainLoop::TryGetEntitySkinningMatrices(ECS::Entity entity,
                                            Span<const Mat4x4>& outBoneMatrices)
{
    outBoneMatrices = Span<const Mat4x4>{};

    if (m_ctx == nullptr || m_ctx->registry == nullptr)
    {
        return false;
    }

    const Scene::SkeletalMeshComponent* skeletalMeshComp =
        m_ctx->registry->TryGetComponent<Scene::SkeletalMeshComponent>(entity);
    const Scene::SkeletalPoseComponent* skeletalPoseComp =
        m_ctx->registry->TryGetComponent<Scene::SkeletalPoseComponent>(entity);
    if (skeletalMeshComp == nullptr
        || !skeletalMeshComp->IsValid()
        || skeletalPoseComp == nullptr
        || !skeletalPoseComp->poseValid
        || skeletalPoseComp->finalBoneMatrices.empty())
    {
        return false;
    }

    outBoneMatrices = Span<const Mat4x4>(
        skeletalPoseComp->finalBoneMatrices.data(),
        skeletalPoseComp->finalBoneMatrices.size());
    return true;
}

void MainLoop::UploadTerrainWeightmapsIfDirty(Scene::TerrainComponent& terrain)
{
    if (m_ctx == nullptr || m_ctx->renderer == nullptr)
    {
        return;
    }

    Scene::EnsureTerrainSplatMaps(terrain);

    for (Scene::TerrainWeightmap& weightmap : terrain.weightmaps)
    {
        if (!weightmap.dirty)
        {
            continue;
        }

        const u32 width = std::max(weightmap.resolution, 1u);
        const u32 height = width;
        const usize texelCount = static_cast<usize>(width) * static_cast<usize>(height);
        if (weightmap.weights.size() < texelCount)
        {
            continue;
        }

        // Float upload path is not currently exposed by Renderer; use normalized RGBA8.
        std::vector<u8> pixels{};
        pixels.resize(texelCount * 4u);
        for (usize texelIndex = 0; texelIndex < texelCount; ++texelIndex)
        {
            const glm::vec4 weight = glm::clamp(weightmap.weights[texelIndex], glm::vec4(0.0f), glm::vec4(1.0f));
            const usize pixelBase = texelIndex * 4u;
            pixels[pixelBase + 0u] = static_cast<u8>(std::lround(weight.x * 255.0f));
            pixels[pixelBase + 1u] = static_cast<u8>(std::lround(weight.y * 255.0f));
            pixels[pixelBase + 2u] = static_cast<u8>(std::lround(weight.z * 255.0f));
            pixels[pixelBase + 3u] = static_cast<u8>(std::lround(weight.w * 255.0f));
        }

        u32 textureIndex = 0u;
        if (!m_ctx->renderer->RegisterRuntimeTextureRgba8(
                Span<const u8>(pixels.data(), pixels.size()),
                width,
                height,
                textureIndex,
                false))
        {
            continue;
        }

        weightmap.gpuTexture = Asset::AssetHandleBase{textureIndex, 1u};
        weightmap.dirty = false;
    }
}

void MainLoop::ApplyPreparedMaterialToDraw(const VisibleMeshSubmission& submission,
                                           Render::BindlessMeshDrawDesc& ioDraw)
{
    MaterialResolver::ApplyMaterialToDraw(
        submission.material,
        submission.albedoTextureIndex,
        submission.emissiveTextureIndex,
        ioDraw);
}

void MainLoop::QueueMeshViewSubmissions(ECS::Entity entity,
                                        const Scene::MeshComponent& mesh,
                                        const Scene::TransformComponent& transform,
                                        Asset::AssetHandleBase handle,
                                        const MeshViewCacheEntry& meshView,
                                        const Frustum& cameraFrustum,
                                        bool hasCameraFrustum,
                                        bool enableFrustumCulling,
                                        Scene::TerrainComponent* terrainOverride)
{
    if (m_ctx == nullptr || m_ctx->registry == nullptr || meshView.indexCount == 0)
    {
        return;
    }

    const u64 meshKey = BuildMeshKey(handle);
    const Mat4x4 model = transform.worldMatrix;
    Span<const Mat4x4> boneMatrices{};
    const bool entityEnableSkinning = TryGetEntitySkinningMatrices(entity, boneMatrices);

    const u32 subMeshCount = meshView.subMeshCount > 0
        ? meshView.subMeshCount
        : 1u;
    if (meshView.subMeshCount == 0 && mesh.meshAssetId.IsValid() && mesh.materialSlots.size() > 1)
    {
        static u64 s_lastNoSubmeshWarnMeshKey = 0;
        if (s_lastNoSubmeshWarnMeshKey != meshKey)
        {
            s_lastNoSubmeshWarnMeshKey = meshKey;
            GEN_LOG_WARN(
                kLogCategory,
                "[SubmeshDebug] meshKey=%llu has materialSlotCount=%u but no submesh metadata; rendering single material range. Reimport mesh to regenerate .gena with submeshes.",
                static_cast<unsigned long long>(meshKey),
                static_cast<unsigned int>(mesh.materialSlots.size()));
        }
    }

    const Scene::MaterialComponent* entityMaterial =
        m_ctx->registry->TryGetComponent<Scene::MaterialComponent>(entity);

    if (m_visibleMeshSubmissions.capacity() < (m_visibleMeshSubmissions.size() + subMeshCount))
    {
        m_visibleMeshSubmissions.reserve(m_visibleMeshSubmissions.size() + subMeshCount);
    }

    for (u32 subMeshIndex = 0; subMeshIndex < subMeshCount; ++subMeshIndex)
    {
        Asset::AssetID slotMaterialAssetId = Asset::AssetID::Invalid();
        u32 importedSlotIndex = MaterialResolver::kInvalidSlotIndex;
        const bool subMeshCastShadows = mesh.GetSubMeshCastShadows(subMeshIndex);
        u32 indexOffset = 0;
        u32 indexCount = 0;
        if (meshView.subMeshCount > 0)
        {
            Asset::GenaMeshSubMesh subMesh{};
            std::memcpy(
                &subMesh,
                meshView.subMeshData.Data() + (static_cast<usize>(subMeshIndex) * meshView.subMeshStride),
                sizeof(Asset::GenaMeshSubMesh));
            indexOffset = subMesh.indexOffset;
            indexCount = subMesh.indexCount;
            importedSlotIndex = subMesh.materialIndex;
            if (subMesh.materialIndex < mesh.materialSlots.size())
            {
                slotMaterialAssetId = mesh.materialSlots[subMesh.materialIndex];
            }
        }
        else
        {
            indexOffset = 0;
            indexCount = meshView.indexCount;
            if (subMeshIndex < mesh.materialSlots.size())
            {
                slotMaterialAssetId = mesh.materialSlots[subMeshIndex];
            }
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
                indexOffset,
                indexCount,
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

        VisibleMeshSubmission submission{};
        submission.meshKey = meshKey;
        submission.vertexData = meshView.vertexData;
        submission.indexData = meshView.indexData;
        submission.vertexStride = meshView.vertexStride;
        submission.indexElementSize = meshView.indexElementSize;
        submission.indexOffset = indexOffset;
        submission.indexCount = indexCount;
        submission.model = model;
        submission.boneMatrices = boneMatrices;
        submission.enableSkinning = entityEnableSkinning && !boneMatrices.IsEmpty();
        submission.castShadows = mesh.castShadows && subMeshCastShadows;
        submission.terrain = terrainOverride;
        submission.hasResolvedMaterial = TryResolveSubmissionMaterial(
            mesh,
            slotMaterialAssetId,
            importedSlotIndex,
            entityMaterial,
            submission.material);
        submission.materialKey = BuildSubmissionMaterialKey(submission.material);
        submission.transparent = IsTransparentSubmissionMaterial(submission.material);
        submission.batchKey = BuildSubmissionBatchKey(
            submission.meshKey,
            submission.indexOffset,
            submission.indexCount,
            submission.transparent,
            submission.enableSkinning,
            submission.materialKey);
        m_visibleMeshSubmissions.push_back(submission);
    }
}

void MainLoop::BuildVisibleSceneMeshSubmissions(const Frustum& cameraFrustum,
                                                bool hasCameraFrustum,
                                                bool enableFrustumCulling)
{
    m_visibleMeshSubmissions.clear();

    if (m_ctx == nullptr || m_ctx->registry == nullptr)
    {
        return;
    }

    ECS::Query<ECS::Read<Scene::MeshComponent>, ECS::Read<Scene::TransformComponent>> meshQuery(*m_ctx->registry);
    meshQuery.ForEachWithEntity(
        [this, &cameraFrustum, hasCameraFrustum, enableFrustumCulling]
        (ECS::Entity entity, const Scene::MeshComponent& mesh, const Scene::TransformComponent& transform)
        {
            if (!Scene::IsEntityActiveInHierarchy(entity, *m_ctx->registry) || !mesh.visible)
            {
                return;
            }

            Scene::TerrainComponent* terrain = m_ctx->registry->TryGetComponent<Scene::TerrainComponent>(entity);
            if (terrain != nullptr)
            {
                ZoneScopedN("Runtime/TerrainBuildSubmissions");
                u32 validChunkCount = 0u;
                for (const Scene::TerrainChunk& chunk : terrain->chunks)
                {
                    if (!chunk.mesh.IsValid())
                    {
                        continue;
                    }

                    MeshViewCacheEntry chunkMeshView{};
                    if (!TryGetCachedMeshView(chunk.mesh, chunkMeshView) || chunkMeshView.indexCount == 0)
                    {
                        continue;
                    }

                    ++validChunkCount;
                    QueueMeshViewSubmissions(
                        entity,
                        mesh,
                        transform,
                        chunk.mesh,
                        chunkMeshView,
                        cameraFrustum,
                        hasCameraFrustum,
                        enableFrustumCulling,
                        terrain);
                }
                TracyPlot("Runtime/Terrain/SubmittedChunks", static_cast<int64_t>(validChunkCount));
                TracyPlot(
                    "Runtime/Terrain/PendingChunks",
                    static_cast<int64_t>(terrain->pendingChunkRebuildCount));

                return;
            }

            const Asset::AssetHandleBase handle = GetPrimitiveMeshHandle(*m_ctx, mesh.geometryType);
            if (!handle.IsValid())
            {
                return;
            }

            const u32 primitiveIndex = static_cast<u32>(mesh.geometryType);
            if (primitiveIndex >= 6)
            {
                return;
            }

            MeshViewCacheEntry meshView{};
            if (!TryGetCachedMeshView(handle, meshView) || meshView.indexCount == 0)
            {
                return;
            }

            QueueMeshViewSubmissions(
                entity,
                mesh,
                transform,
                handle,
                meshView,
                cameraFrustum,
                hasCameraFrustum,
                enableFrustumCulling);
        });
}

void MainLoop::PrepareVisibleSceneMeshSubmissions(Render::Renderer& renderer)
{
    if (m_visibleMeshSubmissions.empty())
    {
        return;
    }

    std::stable_sort(
        m_visibleMeshSubmissions.begin(),
        m_visibleMeshSubmissions.end(),
        [](const VisibleMeshSubmission& lhs, const VisibleMeshSubmission& rhs)
        {
            if (lhs.transparent != rhs.transparent)
            {
                return !lhs.transparent;
            }
            if (lhs.enableSkinning != rhs.enableSkinning)
            {
                return !lhs.enableSkinning;
            }
            if (lhs.meshKey != rhs.meshKey)
            {
                return lhs.meshKey < rhs.meshKey;
            }
            if (lhs.indexOffset != rhs.indexOffset)
            {
                return lhs.indexOffset < rhs.indexOffset;
            }
            if (lhs.indexCount != rhs.indexCount)
            {
                return lhs.indexCount < rhs.indexCount;
            }
            return lhs.materialKey < rhs.materialKey;
        });

    std::unordered_map<u64, u32> preparedTextureSlots{};
    preparedTextureSlots.reserve(m_visibleMeshSubmissions.size() * 2u);

    u64 currentMeshKey = 0;
    bool hasCurrentMesh = false;
    bool currentMeshResident = false;
    for (VisibleMeshSubmission& submission : m_visibleMeshSubmissions)
    {
        submission.meshResident = false;
        submission.albedoTextureIndex = submission.material.textureIndex;
        submission.emissiveTextureIndex = Genesis::kInvalidIndex;

        if (!hasCurrentMesh || currentMeshKey != submission.meshKey)
        {
            Render::BindlessMeshResidentDesc meshDesc{};
            meshDesc.meshKey = submission.meshKey;
            meshDesc.vertexData = submission.vertexData;
            meshDesc.indexData = submission.indexData;
            meshDesc.vertexStride = submission.vertexStride;
            meshDesc.indexElementSize = submission.indexElementSize;

            currentMeshKey = submission.meshKey;
            hasCurrentMesh = true;
            currentMeshResident = renderer.EnsureBindlessMeshResident(meshDesc);
        }

        submission.meshResident = currentMeshResident;
        if (!submission.meshResident || !submission.hasResolvedMaterial)
        {
            continue;
        }

        auto prepareTextureSlot = [&](Asset::AssetID textureAssetId,
                                      u32 fallbackIndex,
                                      u32& outTextureIndex)
        {
            outTextureIndex = fallbackIndex;
            if (!textureAssetId.IsValid())
            {
                return;
            }

            const u64 textureKey = BuildStableAssetKey(textureAssetId);
            const auto cachedSlot = preparedTextureSlots.find(textureKey);
            if (cachedSlot != preparedTextureSlots.end())
            {
                if (cachedSlot->second != Genesis::kInvalidIndex)
                {
                    outTextureIndex = cachedSlot->second;
                }
                return;
            }

            u32 resolvedTextureIndex = 0;
            if (m_materialResolver.TryResolveTextureIndex(textureAssetId, renderer, resolvedTextureIndex))
            {
                outTextureIndex = resolvedTextureIndex;
                preparedTextureSlots.emplace(textureKey, resolvedTextureIndex);
                return;
            }

            preparedTextureSlots.emplace(textureKey, Genesis::kInvalidIndex);
        };

        prepareTextureSlot(
            submission.material.albedoTextureAssetId,
            submission.material.textureIndex,
            submission.albedoTextureIndex);
        prepareTextureSlot(
            submission.material.emissiveTextureAssetId,
            Genesis::kInvalidIndex,
            submission.emissiveTextureIndex);
    }
}

void MainLoop::FlushVisibleSceneMeshSubmissions(Render::Renderer& renderer)
{
    for (const VisibleMeshSubmission& submission : m_visibleMeshSubmissions)
    {
        if (!submission.meshResident)
        {
            continue;
        }

        Render::BindlessMeshDrawDesc draw{};
        draw.meshKey = submission.meshKey;
        draw.vertexData = submission.vertexData;
        draw.indexData = submission.indexData;
        draw.vertexStride = submission.vertexStride;
        draw.indexElementSize = submission.indexElementSize;
        draw.indexOffset = submission.indexOffset;
        draw.indexCount = submission.indexCount;
        draw.model = submission.model;
        draw.castShadows = submission.castShadows;
        draw.textureIndex = 0;
        draw.baseColor = Vec4::One();

        if (submission.enableSkinning && !submission.boneMatrices.IsEmpty())
        {
            const u32 bonePaletteOffset = renderer.UploadBoneMatrices(submission.boneMatrices);
            if (bonePaletteOffset != Render::Renderer::kInvalidBonePaletteOffset)
            {
                draw.enableSkinning = true;
                draw.bonePaletteOffset = bonePaletteOffset;
                draw.boneCount = static_cast<u32>(submission.boneMatrices.Size());
            }
        }

        ApplyPreparedMaterialToDraw(submission, draw);

        if (submission.terrain != nullptr)
        {
            UploadTerrainWeightmapsIfDirty(*submission.terrain);
            PrepareTerrainPaintDrawData(
                *submission.terrain,
                m_materialResolver,
                renderer,
                draw);
        }

        renderer.SubmitBindlessMeshDraw(draw);
    }

    m_visibleMeshSubmissions.clear();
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

    const f64 configuredFixedDt = (m_ctx != nullptr && m_ctx->config != nullptr)
        ? m_ctx->config->fixedTimestep
        : (1.0 / 60.0);
    const u32 configuredMaxFixedSteps = (m_ctx != nullptr && m_ctx->config != nullptr)
        ? m_ctx->config->maxFixedStepsPerFrame
        : 5u;
    const f64 fixedDt = (configuredFixedDt > 0.0) ? configuredFixedDt : (1.0 / 60.0);
    const u32 maxFixedSteps = (configuredMaxFixedSteps > 0u) ? configuredMaxFixedSteps : 1u;

    if (configuredFixedDt <= 0.0 || configuredMaxFixedSteps == 0u)
    {
        GEN_LOG_WARN(
            kLogCategory,
            "[MainLoop] Invalid fixed-step config detected (fixedTimestep=%.6f, maxFixedStepsPerFrame=%u). Using safe defaults.",
            configuredFixedDt,
            configuredMaxFixedSteps);
    }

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
                Scene::ClearSkeletalAnimationBindingCaches();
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

        if (m_ctx->registry != nullptr
            && m_ctx->assetDatabase != nullptr
            && m_ctx->assetRegistry != nullptr)
        {
            Scene::RefreshSkeletalAnimationBindings(
                *m_ctx->registry,
                *m_ctx->assetDatabase,
                *m_ctx->assetRegistry,
                m_ctx->assetLoader,
                m_ctx->projectRootPath);
        }

        // ── Fixed update (physics, gameplay) ────────────────────────────
        // Accumulator-based fixed timestep. Caps steps to prevent spiral of death.
        m_accumulator += dt;
        u32 fixedSteps = 0;
        while (m_accumulator >= fixedDt && fixedSteps < maxFixedSteps)
        {
            if (m_ctx->scheduler)
            {
                Physics::RestorePhysicsBodySimulationTransforms(*m_ctx->registry);
                CPU_SCOPED_TIMER("Scene update");
                m_ctx->scheduler->Execute(static_cast<f32>(fixedDt), *m_ctx->registry);
                Physics::AdvancePhysicsBodyInterpolationHistory(*m_ctx->registry);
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

        if (m_ctx->registry != nullptr)
        {
            const f32 fixedAlpha = static_cast<f32>(
                (fixedDt > 0.0)
                    ? std::clamp(m_accumulator / fixedDt, 0.0, 1.0)
                    : 0.0);
            Physics::ApplyPhysicsBodyPresentation(*m_ctx->registry, fixedAlpha, static_cast<f32>(fixedDt));
            Scene::EvaluateTransformHierarchyImmediate(*m_ctx->registry);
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

        Vec3 activeRenderCameraPosition = Vec3::Zero();
        bool hasActiveRenderCameraPosition = false;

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
            activeRenderCameraPosition = cam.position;
            hasActiveRenderCameraPosition = true;
        }
        else if (m_ctx->renderPrepSystem && m_ctx->renderPrepSystem->HasActiveCamera())
        {
            renderer.SetViewProjection(m_ctx->renderPrepSystem->GetCachedViewProjection());

            if (m_ctx->registry != nullptr)
            {
                bool foundCamera = false;
                ECS::Query<ECS::Read<Scene::CameraComponent>, ECS::Read<Scene::TransformComponent>> cameraQuery(*m_ctx->registry);
                cameraQuery.ForEachWithEntity([&](ECS::Entity entity,
                                                  const Scene::CameraComponent& camComponent,
                                                  const Scene::TransformComponent& tx)
                {
                    if (foundCamera
                        || !camComponent.isActive
                        || !Scene::IsEntityActiveInHierarchy(entity, *m_ctx->registry))
                    {
                        return;
                    }

                    activeRenderCameraPosition = tx.worldMatrix.GetTranslation();
                    hasActiveRenderCameraPosition = true;
                    foundCamera = true;
                });
            }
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
            lightQuery.ForEachWithEntity(
                [&renderer, &hasDirectionalLight, registry = m_ctx->registry](
                    ECS::Entity entity,
                    const Scene::DirectionalLightComponent& light)
                {
                    if (!Scene::IsEntityActiveInHierarchy(entity, *registry))
                    {
                        return;
                    }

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
            skyboxQuery.ForEachWithEntity(
                [&renderer, &hasSkybox, &skyboxAmbientColor, &skyboxAmbientIntensity, registry = m_ctx->registry](
                    ECS::Entity entity,
                    const Scene::SkyboxComponent& skybox)
                {
                    if (!Scene::IsEntityActiveInHierarchy(entity, *registry))
                    {
                        return;
                    }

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
            skylightQuery.ForEachWithEntity(
                [&renderer, &hasSkylight, registry = m_ctx->registry](
                    ECS::Entity entity,
                    const Scene::SkylightComponent& skylight)
                {
                    if (!Scene::IsEntityActiveInHierarchy(entity, *registry))
                    {
                        return;
                    }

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
                    if (!Scene::IsEntityActiveInHierarchy(entity, *registry))
                    {
                        return;
                    }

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
                    if (!Scene::IsEntityActiveInHierarchy(entity, *registry))
                    {
                        return;
                    }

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

                if (m_ctx->registry != nullptr)
                {
                    Scene::TerrainRebuildResult terrainRebuildResult{};
                    Scene::TerrainSystem terrainSystem(m_ctx->assetRegistry, m_ctx->systemAllocator);
                    {
                        ZoneScopedN("Runtime/TerrainSystemUpdate");
                        if (terrainSystem.Update(*m_ctx->registry, &terrainRebuildResult))
                        {
                            TracyPlot(
                                "Runtime/Terrain/RebuiltMeshCount",
                                static_cast<int64_t>(terrainRebuildResult.rebuiltMeshCount));
                            if (terrainRebuildResult.overflowed)
                            {
                                ZoneScopedN("Runtime/Terrain/ClearMeshViewCacheOverflow");
                                ClearMeshViewCache();
                            }
                            else
                            {
                                ZoneScopedN("Runtime/Terrain/InvalidateRebuiltMeshes");
                                for (u32 i = 0; i < terrainRebuildResult.rebuiltMeshCount; ++i)
                                {
                                    InvalidateMeshViewCache(terrainRebuildResult.rebuiltMeshes[i]);
                                    renderer.InvalidateBindlessMeshResident(BuildMeshKey(terrainRebuildResult.rebuiltMeshes[i]));
                                }
                            }
                        }
                    }
                }

                BuildVisibleSceneMeshSubmissions(
                    cameraFrustum,
                    hasCameraFrustum,
                    enableFrustumCulling);

                PrepareVisibleSceneMeshSubmissions(renderer);

                FlushVisibleSceneMeshSubmissions(renderer);

                auto tryResolvePrimitiveMesh = [&](Scene::MeshGeometryType primitiveType,
                                                   MeshViewCacheEntry& outMeshView,
                                                   u64& outMeshKey) -> bool
                {
                    outMeshView = MeshViewCacheEntry{};
                    outMeshKey = 0;

                    const Asset::AssetHandleBase handle = GetPrimitiveMeshHandle(*m_ctx, primitiveType);
                    if (!handle.IsValid())
                    {
                        return false;
                    }

                    if (!TryGetCachedMeshView(handle, outMeshView) || outMeshView.indexCount == 0)
                    {
                        return false;
                    }

                    outMeshKey = BuildMeshKey(handle);
                    return true;
                };

                u32 defaultSoftParticleTextureIndex = 0;
                const bool hasDefaultSoftParticleTexture =
                    EnsureDefaultSoftParticleTexture(renderer, defaultSoftParticleTextureIndex);

                std::unordered_set<u64> activeParticleEmitterKeys{};
                ECS::Query<ECS::Read<Scene::ParticleSystemComponent>, ECS::Read<Scene::TransformComponent>> particleQuery(*m_ctx->registry);
                particleQuery.ForEachWithEntity(
                    [&](ECS::Entity entity,
                        const Scene::ParticleSystemComponent& particleSystem,
                        const Scene::TransformComponent& transform)
                {
                    if (!Scene::IsEntityActiveInHierarchy(entity, *m_ctx->registry))
                    {
                        return;
                    }

                    const u64 emitterKey = BuildParticleEmitterRuntimeKey(entity);
                    activeParticleEmitterKeys.insert(emitterKey);

                    ParticleEmitterRuntimeState& state = s_runtimeParticleEmitterStates[emitterKey];
                    UpdateParticleEmitterRuntimeState(particleSystem, transform, dtF, state);

                    const bool renderAsBillboard = particleSystem.renderType == Scene::ParticleRenderType::Billboard;
                    const Scene::MeshGeometryType primitiveType = renderAsBillboard
                        ? Scene::MeshGeometryType::Plane
                        : particleSystem.meshGeometryType;

                    MeshViewCacheEntry particleMeshView{};
                    u64 particleMeshKey = 0;
                    if (!tryResolvePrimitiveMesh(primitiveType, particleMeshView, particleMeshKey))
                    {
                        return;
                    }

                    Scene::MaterialComponent resolvedMaterial{};
                    bool hasResolvedMaterial = false;
                    if (particleSystem.spriteMaterialAssetId.IsValid())
                    {
                        hasResolvedMaterial = m_materialResolver.TryResolveMaterialAsset(
                            particleSystem.spriteMaterialAssetId,
                            resolvedMaterial);
                    }

                    for (const RuntimeParticleInstance& particle : state.aliveParticles)
                    {
                        const f32 safeLifetime = std::max(particle.lifetime, 0.01f);
                        const f32 lifeT = std::clamp(particle.age / safeLifetime, 0.0f, 1.0f);
                        const f32 particleSize = std::max(
                            0.001f,
                            particle.startSize + ((particle.endSize - particle.startSize) * lifeT));

                        const Vec3 worldPosition = particle.localSpace
                            ? transform.worldMatrix.TransformPoint(particle.position)
                            : particle.position;

                        if (enableFrustumCulling && hasCameraFrustum)
                        {
                            const f32 particleRadius = std::max(0.01f, particleSize * 0.5f);
                            if (cameraFrustum.TestSphere(worldPosition, particleRadius) == FrustumResult::Outside)
                            {
                                continue;
                            }
                        }

                        const Vec4 lifeColor = Vec4::Lerp(particle.startColor, particle.endColor, lifeT);

                        Render::BindlessMeshDrawDesc draw{};
                        draw.meshKey = particleMeshKey;
                        draw.vertexData = particleMeshView.vertexData;
                        draw.indexData = particleMeshView.indexData;
                        draw.vertexStride = particleMeshView.vertexStride;
                        draw.indexElementSize = particleMeshView.indexElementSize;
                        draw.indexOffset = 0;
                        draw.indexCount = particleMeshView.indexCount;
                        draw.model = renderAsBillboard
                            ? BuildBillboardPlaneModel(
                                worldPosition,
                                particleSize,
                                hasActiveRenderCameraPosition ? activeRenderCameraPosition : worldPosition + Vec3::Forward())
                            : Mat4x4::TRS(worldPosition, Quat::Identity(), Vec3(particleSize));
                        draw.baseColor = lifeColor;
                        draw.baseColor.w = Clamp(draw.baseColor.w, 0.0f, 1.0f);
                        draw.materialType = Render::BindlessMeshDrawDesc::MaterialType::Unlit;
                        draw.alphaType = Render::BindlessMeshDrawDesc::AlphaType::Transparent;
                        draw.castShadows = false;

                        if (hasResolvedMaterial)
                        {
                            u32 albedoTextureIndex = resolvedMaterial.textureIndex;
                            if (resolvedMaterial.albedoTextureAssetId.IsValid())
                            {
                                u32 resolvedTextureIndex = 0;
                                if (m_materialResolver.TryResolveTextureIndex(
                                        resolvedMaterial.albedoTextureAssetId,
                                        renderer,
                                        resolvedTextureIndex))
                                {
                                    albedoTextureIndex = resolvedTextureIndex;
                                }
                            }

                            u32 emissiveTextureIndex = Genesis::kInvalidIndex;
                            if (resolvedMaterial.emissiveTextureAssetId.IsValid())
                            {
                                u32 resolvedEmissiveIndex = 0;
                                if (m_materialResolver.TryResolveTextureIndex(
                                        resolvedMaterial.emissiveTextureAssetId,
                                        renderer,
                                        resolvedEmissiveIndex))
                                {
                                    emissiveTextureIndex = resolvedEmissiveIndex;
                                }
                            }

                            Runtime::MaterialResolver::ApplyMaterialToDraw(
                                resolvedMaterial,
                                albedoTextureIndex,
                                emissiveTextureIndex,
                                draw);
                            draw.baseColor = Vec4(
                                draw.baseColor.x * lifeColor.x,
                                draw.baseColor.y * lifeColor.y,
                                draw.baseColor.z * lifeColor.z,
                                draw.baseColor.w * lifeColor.w);
                        }
                        else if (renderAsBillboard && hasDefaultSoftParticleTexture)
                        {
                            draw.textureIndex = defaultSoftParticleTextureIndex;
                        }

                        renderer.SubmitBindlessMeshDraw(draw);
                    }
                });

                for (auto it = s_runtimeParticleEmitterStates.begin(); it != s_runtimeParticleEmitterStates.end();)
                {
                    if (activeParticleEmitterKeys.find(it->first) == activeParticleEmitterKeys.end())
                    {
                        it = s_runtimeParticleEmitterStates.erase(it);
                        continue;
                    }
                    ++it;
                }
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
    m_visibleMeshSubmissions.clear();
    m_materialResolver.Reset();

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
