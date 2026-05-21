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
#include <Genesis/Asset/AssetDatabase.h>
#include <Genesis/Asset/AssetDescriptor.h>
#include <Genesis/Asset/GenaReader.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Types.h>
#include <Genesis/Core/Log/Log.h>
#include <Genesis/Core/String/StringView.h>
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
#include <Genesis/Scene/LodSelection.h>
#include <Genesis/Core/Math/Frustum.h>
#include <Genesis/Core/Math/AABB.h>

#include <glm/common.hpp>
#include <glm/vec2.hpp>

#include <tracy/Tracy.hpp>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <cmath>
#include <limits>
#include <unordered_set>
#include <vector>

namespace Genesis::Runtime
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Core;
static constexpr bool kEnableTerrainPaintLayerDebugLogs = true;

struct RuntimeSceneMeshAssetTag
{
};

[[nodiscard]] static bool IsAbsolutePath(const char* path)
{
    if (path == nullptr || path[0] == '\0')
    {
        return false;
    }

    const bool hasDriveLetter =
        (((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) && path[1] == ':');
    return hasDriveLetter || path[0] == '/' || path[0] == '\\';
}

[[nodiscard]] static bool ResolveRuntimePath(const Asset::AssetDescriptor& descriptor,
                                             const char* projectRoot,
                                             char* outPath,
                                             usize outPathSize)
{
    if (outPath == nullptr || outPathSize == 0 || descriptor.runtimePath[0] == '\0')
    {
        return false;
    }

    if (IsAbsolutePath(descriptor.runtimePath))
    {
        std::snprintf(outPath, outPathSize, "%s", descriptor.runtimePath);
        return true;
    }

    if (projectRoot == nullptr || projectRoot[0] == '\0')
    {
        std::snprintf(outPath, outPathSize, "%s", descriptor.runtimePath);
        return true;
    }

    std::snprintf(outPath, outPathSize, "%s/%s", projectRoot, descriptor.runtimePath);
    return true;
}

[[nodiscard]] static std::vector<Asset::MeshLOD> BuildEffectiveMeshLods(const Asset::AssetDescriptor& descriptor)
{
    if (descriptor.assetType != Asset::GenaAssetType::Mesh)
    {
        return {};
    }

    std::vector<Asset::MeshLOD> lods = descriptor.lods;
    if (lods.empty())
    {
        Asset::MeshLOD lod0{};
        lod0.mesh = descriptor.assetId;
        lods.push_back(lod0);
    }

    if (!lods.empty() && !lods[0].mesh.IsValid())
    {
        lods[0].mesh = descriptor.assetId;
    }

    return lods;
}

[[nodiscard]] static Vec4 GetTerrainLayerDebugColor(u32 layerIndex)
{
    switch (layerIndex)
    {
        case 0u: return Vec4(1.0f, 0.1f, 0.1f, 1.0f);
        case 1u: return Vec4(0.1f, 1.0f, 0.1f, 1.0f);
        case 2u: return Vec4(0.1f, 0.3f, 1.0f, 1.0f);
        case 3u: return Vec4(1.0f, 0.9f, 0.1f, 1.0f);
        default: return Vec4(1.0f, 0.0f, 1.0f, 1.0f);
    }
}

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

[[nodiscard]] static u32 ResolveMaterialAlbedoFallbackTextureIndex(const Scene::MaterialComponent& material)
{
    // Legacy materials may still carry a numeric texture slot, but `0` is the
    // default/unset value for many authored materials. Treat 0 as "no albedo"
    // so base-color-only materials do not silently sample slot 0.
    if (material.textureIndex == 0u || material.textureIndex == Genesis::kInvalidIndex)
    {
        return Genesis::kInvalidIndex;
    }

    return material.textureIndex;
}

template<typename TValue>
void ReserveWithDoubling(std::vector<TValue>& vector, usize requiredCapacity, u32* outReallocCounter)
{
    if (requiredCapacity <= vector.capacity())
    {
        return;
    }

    usize newCapacity = (vector.capacity() > 0u) ? vector.capacity() : 64u;
    while (newCapacity < requiredCapacity)
    {
        newCapacity *= 2u;
    }

    vector.reserve(newCapacity);
    if (outReallocCounter != nullptr)
    {
        *outReallocCounter += 1u;
    }
}

[[nodiscard]] static i32 EncodeFoliageCellCoordByType(i32 coord, bool isGrass)
{
    static constexpr i32 kTreeCellCoordOffset = 1 << 27;
    return isGrass ? coord : (coord + kTreeCellCoordOffset);
}

[[nodiscard]] static f32 MaxTypeCullDistance(const Scene::TerrainFoliageComponent& foliage,
                                             Scene::FoliageRenderType renderType,
                                             bool& outHasUnlimitedRange)
{
    outHasUnlimitedRange = false;
    f32 maxDistance = 0.0f;
    for (const Scene::FoliageType& type : foliage.foliageTypes)
    {
        if (!type.enabled || type.renderType != renderType)
        {
            continue;
        }

        const f32 cullEndDistance = std::max(type.cullEndDistance, 0.0f);
        if (cullEndDistance <= 0.0f)
        {
            outHasUnlimitedRange = true;
            return 0.0f;
        }

        maxDistance = std::max(maxDistance, cullEndDistance);
    }

    return maxDistance;
}

void BuildVisibleFoliageCellKeyList(const Scene::TerrainComponent& terrain,
                                    const Scene::TransformComponent& terrainTransform,
                                    const Vec3& cameraPosition,
                                    bool hasCameraPosition,
                                    std::vector<Scene::FoliageCellKey>& outCellKeys,
                                    u32& outCellsChecked,
                                    u32* outReallocCounter)
{
    outCellKeys.clear();
    outCellsChecked = 0u;

    const Scene::TerrainFoliageComponent& foliage = terrain.foliage;
    if (foliage.cells.empty())
    {
        return;
    }

    if (!hasCameraPosition)
    {
        return;
    }

    bool grassUnlimited = false;
    bool treeUnlimited = false;
    const f32 grassMaxCullDistance = MaxTypeCullDistance(foliage, Scene::FoliageRenderType::Grass, grassUnlimited);
    const f32 treeMaxCullDistance = MaxTypeCullDistance(foliage, Scene::FoliageRenderType::Mesh, treeUnlimited);

    const Mat4x4 inverseWorld = terrainTransform.worldMatrix.Inverse();
    const Vec3 localCamera = inverseWorld.TransformPoint(cameraPosition);

    auto appendCellsForType = [&](f32 maxCullDistance, bool unlimitedRange, f32 cellSize, bool isGrass)
    {
        if (cellSize <= 0.0f)
        {
            return;
        }

        const f32 safeCellSize = std::max(cellSize, 1.0f);
        f32 effectiveCullDistance = std::max(maxCullDistance, 0.0f);
        if (unlimitedRange)
        {
            effectiveCullDistance = std::max(terrain.maxRenderDistance, safeCellSize);
        }
        if (effectiveCullDistance <= 0.0f)
        {
            return;
        }

        const i32 centerX = static_cast<i32>(std::floor(localCamera.x / safeCellSize));
        const i32 centerZ = static_cast<i32>(std::floor(localCamera.z / safeCellSize));
        const i32 radius = std::max(0, static_cast<i32>(std::ceil(effectiveCullDistance / safeCellSize)));
        const usize candidateCount = static_cast<usize>((radius * 2 + 1) * (radius * 2 + 1));
        ReserveWithDoubling(outCellKeys, outCellKeys.size() + candidateCount, outReallocCounter);

        for (i32 z = centerZ - radius; z <= centerZ + radius; ++z)
        {
            for (i32 x = centerX - radius; x <= centerX + radius; ++x)
            {
                ++outCellsChecked;
                outCellKeys.push_back(Scene::FoliageCellKey{
                    EncodeFoliageCellCoordByType(x, isGrass),
                    0,
                    EncodeFoliageCellCoordByType(z, isGrass) });
            }
        }
    };

    appendCellsForType(grassMaxCullDistance, grassUnlimited, foliage.grassCellSize, true);
    appendCellsForType(treeMaxCullDistance, treeUnlimited, foliage.treeCellSize, false);
}

[[nodiscard]] static Asset::AssetHandleBase ResolveTerrainChunkRenderMeshWithOverride(
    const Scene::TerrainChunk& chunk,
    i32 forcedLod,
    u32* outResolvedLod)
{
    u32 startLod = std::min(chunk.currentLOD, Scene::TerrainComponent::MaxLODLevels - 1u);
    if (forcedLod >= 0)
    {
        startLod = std::min(static_cast<u32>(forcedLod), Scene::TerrainComponent::MaxLODLevels - 1u);
    }

    for (i32 lodIndex = static_cast<i32>(startLod); lodIndex >= 0; --lodIndex)
    {
        const Asset::AssetHandleBase candidate = chunk.lodMeshes[static_cast<usize>(lodIndex)];
        if (candidate.IsValid())
        {
            if (outResolvedLod != nullptr)
            {
                *outResolvedLod = static_cast<u32>(lodIndex);
            }
            return candidate;
        }
    }

    if (outResolvedLod != nullptr)
    {
        *outResolvedLod = 0u;
    }

    return Asset::AssetHandleBase::Invalid();
}

[[nodiscard]] static Asset::AssetHandleBase ResolveTerrainChunkSharedIndexWithLod(
    const Scene::TerrainChunk& chunk,
    u32 resolvedLod)
{
    const u32 clampedLod = std::min(resolvedLod, Scene::TerrainComponent::MaxLODLevels - 1u);
    for (i32 lodIndex = static_cast<i32>(clampedLod); lodIndex >= 0; --lodIndex)
    {
        const Asset::AssetHandleBase candidate = chunk.lodSharedIndexBuffers[static_cast<usize>(lodIndex)];
        if (candidate.IsValid())
        {
            return candidate;
        }
    }

    return Asset::AssetHandleBase::Invalid();
}

void PrepareTerrainPaintDrawData(Scene::TerrainComponent& terrain,
                                 MaterialResolver& materialResolver,
                                 Render::Renderer& renderer,
                                 Render::BindlessMeshDrawDesc& draw,
                                 bool disableLayerBlending)
{
    Scene::RegenerateTerrainEffectiveWeightmaps(terrain);

    const u32 maxLayerCount = std::min(
        static_cast<u32>(Scene::TerrainComponent::MaxPaintLayers),
        Render::BindlessMeshDrawDesc::kMaxTerrainPaintLayers);
    u32 terrainLayerSpan = 0u;
    for (u32 layerIndex = 0; layerIndex < maxLayerCount; ++layerIndex)
    {
        if (Scene::IsTerrainRenderChannelUsed(terrain, layerIndex))
        {
            terrainLayerSpan = layerIndex + 1u;
        }
    }

    draw.terrainPaintLayerCount = terrainLayerSpan;
    if (disableLayerBlending)
    {
        draw.terrainPaintLayerCount = std::min(terrainLayerSpan, 1u);
    }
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

    if (!terrain.effectiveWeightmaps.empty() && terrain.effectiveWeightmaps[0].gpuTexture.IsValid())
    {
        draw.terrainSplatMapCount = 1u;
        draw.terrainSplatTextureIndices[0] = terrain.effectiveWeightmaps[0].gpuTexture.index;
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
        if (disableLayerBlending && layerIndex > 0u)
        {
            continue;
        }

        const Scene::TerrainMaterialLayer& layer = terrain.paintLayers[layerIndex];
        const bool paintLayerUsed = Scene::IsTerrainRenderChannelUsed(terrain, layerIndex);
        draw.terrainLayerTiling[layerIndex] = Scene::ResolveTerrainRenderLayerTiling(terrain, layerIndex);

        bool materialResolved = false;
        bool hasMaterialAsset = false;

        if (terrain.paintLayerUsed[layerIndex]
            && layer.type == Scene::TerrainLayerType::ManualPaint
            && (layer.weightmapIndex != 0u || layer.channelIndex != layerIndex))
        {
            GEN_LOG_WARN(
                kLogCategory,
                "[TerrainPaint] Unexpected layer mapping in runtime draw prep. slot=%u weightmap=%u channel=%u (expected 0/%u).",
                layerIndex,
                layer.weightmapIndex,
                layer.channelIndex,
                layerIndex);
        }

        if (paintLayerUsed && layer.visible)
        {
            // Keep unresolved visible layers distinct so missing slots are obvious and never white-by-default.
            draw.terrainLayerBaseColors[layerIndex] = GetTerrainLayerDebugColor(layerIndex);

            const Asset::AssetID renderLayerMaterial = Scene::ResolveTerrainRenderLayerMaterial(terrain, layerIndex);
            hasMaterialAsset = renderLayerMaterial.IsValid();
            if (hasMaterialAsset)
            {
                Scene::MaterialComponent layerMaterial{};
                materialResolved = materialResolver.TryResolveMaterialAsset(renderLayerMaterial, layerMaterial);
                if (materialResolved)
                {
                    Vec4 terrainLayerBaseColor = layerMaterial.baseColor;
                    // Terrain layer blending is opaque; do not gate visibility on imported base alpha.
                    terrainLayerBaseColor.w = 1.0f;
                    draw.terrainLayerBaseColors[layerIndex] = terrainLayerBaseColor;

                    u32 albedoTextureIndex = Genesis::kInvalidIndex;
                    if (layerMaterial.albedoTextureAssetId.IsValid())
                    {
                        u32 resolvedAlbedo = 0u;
                        if (materialResolver.TryResolveTextureIndex(layerMaterial.albedoTextureAssetId, renderer, resolvedAlbedo))
                        {
                            albedoTextureIndex = resolvedAlbedo;
                        }
                    }
                    else
                    {
                        albedoTextureIndex = ResolveMaterialAlbedoFallbackTextureIndex(layerMaterial);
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
                        if (albedoTextureIndex != Genesis::kInvalidIndex)
                        {
                            draw.textureIndex = albedoTextureIndex;
                        }
                        draw.uvTiling = Vec2(draw.terrainLayerTiling[layerIndex], draw.terrainLayerTiling[layerIndex]);
                        draw.roughness = layerMaterial.roughness;
                        draw.specular = layerMaterial.specular;
                        draw.metallic = layerMaterial.metallic;
                        assignedFallbackMaterial = true;
                    }
                }
            }
        }

        if (kEnableTerrainPaintLayerDebugLogs)
        {
            const Vec4& baseColor = draw.terrainLayerBaseColors[layerIndex];
            GEN_LOG_INFO(
                kLogCategory,
                "[TerrainPaint][RuntimePrep] layer=%u used=%u visible=%u materialAssetValid=%u materialResolved=%u albedoTex=%u baseColor=(%.3f, %.3f, %.3f, %.3f) tiling=%.3f",
                layerIndex,
                paintLayerUsed ? 1u : 0u,
                layer.visible ? 1u : 0u,
                hasMaterialAsset ? 1u : 0u,
                materialResolved ? 1u : 0u,
                draw.terrainLayerAlbedoTextureIndices[layerIndex],
                baseColor.x,
                baseColor.y,
                baseColor.z,
                baseColor.w,
                draw.terrainLayerTiling[layerIndex]);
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

[[nodiscard]] static u64 BuildMatrixHash(const Mat4x4& matrix)
{
    u64 hash = 0xcbf29ce484222325ull;
    for (u32 row = 0u; row < 4u; ++row)
    {
        for (u32 column = 0u; column < 4u; ++column)
        {
            hash = HashCombine(hash, static_cast<u64>(PackFloatBits(matrix[row][column])));
        }
    }
    return hash;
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
    key = HashCombine(key, material.twoSided ? 1ull : 0ull);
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
    key = HashCombine(key, material.foliageGradientEnabled ? 1ull : 0ull);
    key = HashCombine(key, static_cast<u64>(PackFloatBits(material.foliageRootColor.x)));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(material.foliageRootColor.y)));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(material.foliageRootColor.z)));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(material.foliageTipColor.x)));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(material.foliageTipColor.y)));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(material.foliageTipColor.z)));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(material.foliageGradientStrength)));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(material.foliageAlbedoInfluence)));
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

[[nodiscard]] static glm::ivec3 ComputeHismVisibilityCell(const Vec3& cameraPosition, f32 cellSize)
{
    const f32 safeCellSize = std::max(cellSize, 1.0f);
    return glm::ivec3(
        static_cast<i32>(std::floor(cameraPosition.x / safeCellSize)),
        static_cast<i32>(std::floor(cameraPosition.y / safeCellSize)),
        static_cast<i32>(std::floor(cameraPosition.z / safeCellSize)));
}

[[nodiscard]] static u64 BuildHismCullSettingsHash(const Scene::FoliageTypeRuntime& runtimeType,
                                                   bool hasCameraFrustum,
                                                   bool enableFrustumCulling,
                                                   bool hasCameraPosition)
{
    u64 key = 0xcbf29ce484222325ull;
    key = HashCombine(key, runtimeType.enabled ? 1ull : 0ull);
    key = HashCombine(key, runtimeType.castShadows ? 1ull : 0ull);
    key = HashCombine(key, static_cast<u64>(runtimeType.renderType));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(runtimeType.cullStartDistance)));
    key = HashCombine(key, static_cast<u64>(PackFloatBits(runtimeType.cullEndDistance)));
    key = HashCombine(key, hasCameraFrustum ? 1ull : 0ull);
    key = HashCombine(key, enableFrustumCulling ? 1ull : 0ull);
    key = HashCombine(key, hasCameraPosition ? 1ull : 0ull);
    return key;
}

[[nodiscard]] static u64 BuildHismFrustumHash(const Frustum& frustum, bool hasCameraFrustum)
{
    if (!hasCameraFrustum)
    {
        return 0ull;
    }

    // Quantise frustum planes to ~0.11° normal precision and 1/16 world-unit distance precision.
    // This prevents spurious visibility-cache misses caused by floating-point noise in the VP matrix.
    static constexpr f32 kNormalQ   = 512.0f;   // 1/512 rad ≈ 0.11°
    static constexpr f32 kDistanceQ = 16.0f;    // 1/16 world unit
    u64 key = 0xcbf29ce484222325ull;
    for (u8 planeIndex = 0u; planeIndex < static_cast<u8>(FrustumPlane::Count); ++planeIndex)
    {
        const Plane& plane = frustum.planes[planeIndex];
        key = HashCombine(key, static_cast<u64>(static_cast<i64>(plane.normal.x * kNormalQ)));
        key = HashCombine(key, static_cast<u64>(static_cast<i64>(plane.normal.y * kNormalQ)));
        key = HashCombine(key, static_cast<u64>(static_cast<i64>(plane.normal.z * kNormalQ)));
        key = HashCombine(key, static_cast<u64>(static_cast<i64>(plane.distance * kDistanceQ)));
    }
    return key;
}

[[nodiscard]] static u64 BuildHismRenderStateHash(u64 meshKey,
                                                  u64 materialKey,
                                                  u32 subMeshIndex,
                                                  u32 indexOffset,
                                                  u32 indexCount,
                                                  Asset::AssetID shader,
                                                  u32 lod,
                                                  bool castShadows)
{
    u64 key = 0xcbf29ce484222325ull;
    key = HashCombine(key, meshKey);
    key = HashCombine(key, materialKey);
    key = HashCombine(key, static_cast<u64>(subMeshIndex));
    key = HashCombine(key, static_cast<u64>(indexOffset));
    key = HashCombine(key, static_cast<u64>(indexCount));
    key = HashCombine(key, BuildStableAssetKey(shader));
    key = HashCombine(key, static_cast<u64>(lod));
    key = HashCombine(key, castShadows ? 1ull : 0ull);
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
    m_hismResolvedStateCache.clear();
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
                                            Asset::AssetID meshAssetOverride,
                                            Scene::MaterialComponent& outMaterial)
{
    const MaterialResolveRequest request{
        meshAssetOverride.IsValid() ? meshAssetOverride : mesh.meshAssetId,
        mesh.materialAssetId,
        slotMaterialAssetId,
        importedSlotIndex,
        entityMaterial,
        nullptr};
    return m_materialResolver.TryResolveEffectiveMaterial(request, outMaterial);
}

[[nodiscard]] static Asset::AssetID ResolveFoliageSubMeshMaterialSlot(
    const std::vector<Asset::AssetID>& materialSlots,
    u32 importedSlotIndex,
    u32 subMeshIndex,
    u32 subMeshCount)
{
    if (materialSlots.empty())
    {
        return Asset::AssetID::Invalid();
    }

    const bool hasPerSubMeshAssignments =
        subMeshCount > 0u && materialSlots.size() >= static_cast<usize>(subMeshCount);
    if (hasPerSubMeshAssignments && subMeshIndex < materialSlots.size())
    {
        return materialSlots[subMeshIndex];
    }

    if (importedSlotIndex != MaterialResolver::kInvalidSlotIndex
        && importedSlotIndex < materialSlots.size())
    {
        return materialSlots[importedSlotIndex];
    }

    if (subMeshIndex < materialSlots.size())
    {
        return materialSlots[subMeshIndex];
    }

    return Asset::AssetID::Invalid();
}

bool MainLoop::TryResolveRuntimeMeshHandle(Asset::AssetID meshAssetId,
                                           Asset::AssetHandleBase& outHandle)
{
    outHandle = Asset::AssetHandleBase::Invalid();

    if (!meshAssetId.IsValid()
        || m_ctx == nullptr
        || m_ctx->assetDatabase == nullptr
        || m_ctx->assetRegistry == nullptr)
    {
        return false;
    }

    const Asset::AssetDescriptor* descriptor = m_ctx->assetDatabase->FindByID(meshAssetId);
    if (descriptor == nullptr || descriptor->runtimePath[0] == '\0')
    {
        return false;
    }

    char resolvedRuntimePath[1024] = {};
    if (!ResolveRuntimePath(*descriptor, m_ctx->projectRootPath, resolvedRuntimePath, sizeof(resolvedRuntimePath)))
    {
        return false;
    }

    const auto registerResult = m_ctx->assetRegistry->RegisterAsset<RuntimeSceneMeshAssetTag>(StringView(resolvedRuntimePath));
    if (registerResult.IsError())
    {
        return false;
    }

    const Asset::AssetHandleBase handle = registerResult.Value().ToBase();
    const auto stateResult = m_ctx->assetRegistry->GetState(handle);
    if (stateResult.IsError())
    {
        return false;
    }

    const Asset::AssetLoadState state = stateResult.Value();
    if ((state == Asset::AssetLoadState::Unloaded || state == Asset::AssetLoadState::Failed)
        && m_ctx->assetLoader != nullptr)
    {
        static_cast<void>(m_ctx->assetLoader->RequestLoad(handle, StringView(resolvedRuntimePath)));
        return false;
    }

    if (state != Asset::AssetLoadState::Loaded)
    {
        return false;
    }

    outHandle = handle;
    return true;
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

    static std::unordered_map<Scene::TerrainComponent*, u64> s_lastDescriptorUpdateFrame{};
    static std::unordered_map<Scene::TerrainComponent*, u32> s_descriptorUpdateStreak{};

    Scene::RegenerateTerrainEffectiveWeightmaps(terrain);
    bool uploadedAnyWeightmap = false;

    for (u32 weightmapIndex = 0; weightmapIndex < static_cast<u32>(terrain.effectiveWeightmaps.size()); ++weightmapIndex)
    {
        ZoneScopedN("Runtime/Terrain/UploadWeightmapIfDirty");
        Scene::TerrainWeightmap& weightmap = terrain.effectiveWeightmaps[weightmapIndex];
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

        const auto uploadStart = std::chrono::steady_clock::now();

        auto buildFullPixels = [&]() -> std::vector<u8>
        {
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

            return pixels;
        };

        bool uploaded = false;
        bool usedRegionUpload = false;
        u32 uploadX = 0u;
        u32 uploadZ = 0u;
        u32 uploadWidth = width;
        u32 uploadHeight = height;
        usize uploadedBytes = 0u;
        if (!weightmap.gpuTexture.IsValid())
        {
            std::vector<u8> pixels = buildFullPixels();
            uploadedBytes = pixels.size();
            u32 textureIndex = 0u;
            uploaded = m_ctx->renderer->RegisterRuntimeTextureRgba8(
                Span<const u8>(pixels.data(), pixels.size()),
                width,
                height,
                textureIndex,
                false);
            if (uploaded)
            {
                weightmap.gpuTexture = Asset::AssetHandleBase{textureIndex, 1u};
                GEN_LOG_INFO(
                    kLogCategory,
                    "[TerrainPaint] Upload terrain splat texture (weightmap=%u, textureIndex=%u, mode=full, size=%ux%u, region=%ux%u, bytes=%zu).",
                    weightmapIndex,
                    textureIndex,
                    width,
                    height,
                    uploadWidth,
                    uploadHeight,
                    uploadedBytes);
                TracyPlot("Runtime/Terrain/UploadBytes", static_cast<int64_t>(uploadedBytes));
                TracyPlot("Runtime/Terrain/UploadWidth", static_cast<int64_t>(uploadWidth));
                TracyPlot("Runtime/Terrain/UploadHeight", static_cast<int64_t>(uploadHeight));
                TracyPlot("Runtime/Terrain/UploadModeFull", static_cast<int64_t>(1));
            }
        }
        else
        {
            const u32 textureIndex = weightmap.gpuTexture.index;
            if (weightmap.dirtyRegionValid)
            {
                const u32 maxCoord = width - 1u;
                const u32 minX = std::min(weightmap.dirtyMinX, maxCoord);
                const u32 minZ = std::min(weightmap.dirtyMinZ, maxCoord);
                const u32 maxX = std::min(weightmap.dirtyMaxX, maxCoord);
                const u32 maxZ = std::min(weightmap.dirtyMaxZ, maxCoord);
                if (minX <= maxX && minZ <= maxZ)
                {
                    uploadX = minX;
                    uploadZ = minZ;
                    uploadWidth = (maxX - minX) + 1u;
                    uploadHeight = (maxZ - minZ) + 1u;

                    const usize regionTexelCount =
                        static_cast<usize>(uploadWidth) * static_cast<usize>(uploadHeight);
                    std::vector<u8> pixels{};
                    pixels.resize(regionTexelCount * 4u);
                    for (u32 row = 0u; row < uploadHeight; ++row)
                    {
                        for (u32 col = 0u; col < uploadWidth; ++col)
                        {
                            const usize srcIndex =
                                static_cast<usize>(uploadZ + row) * static_cast<usize>(width)
                                + static_cast<usize>(uploadX + col);
                            const usize dstIndex =
                                static_cast<usize>(row) * static_cast<usize>(uploadWidth)
                                + static_cast<usize>(col);
                            const glm::vec4 weight = glm::clamp(weightmap.weights[srcIndex], glm::vec4(0.0f), glm::vec4(1.0f));
                            const usize pixelBase = dstIndex * 4u;
                            pixels[pixelBase + 0u] = static_cast<u8>(std::lround(weight.x * 255.0f));
                            pixels[pixelBase + 1u] = static_cast<u8>(std::lround(weight.y * 255.0f));
                            pixels[pixelBase + 2u] = static_cast<u8>(std::lround(weight.z * 255.0f));
                            pixels[pixelBase + 3u] = static_cast<u8>(std::lround(weight.w * 255.0f));
                        }
                    }

                    uploadedBytes = pixels.size();
                    uploaded = m_ctx->renderer->UpdateRuntimeTextureRegionRgba8(
                        textureIndex,
                        Span<const u8>(pixels.data(), pixels.size()),
                        uploadX,
                        uploadZ,
                        uploadWidth,
                        uploadHeight);
                    usedRegionUpload = uploaded;
                }
            }

            if (!uploaded)
            {
                std::vector<u8> pixels = buildFullPixels();
                uploadX = 0u;
                uploadZ = 0u;
                uploadWidth = width;
                uploadHeight = height;
                uploadedBytes = pixels.size();
                uploaded = m_ctx->renderer->UpdateRuntimeTextureRgba8(
                    textureIndex,
                    Span<const u8>(pixels.data(), pixels.size()),
                    width,
                    height);
                usedRegionUpload = false;
            }

            if (uploaded)
            {
                GEN_LOG_INFO(
                    kLogCategory,
                    "[TerrainPaint] Upload terrain splat texture (weightmap=%u, textureIndex=%u, mode=%s, size=%ux%u, region=%ux%u @ (%u,%u), bytes=%zu).",
                    weightmapIndex,
                    textureIndex,
                    usedRegionUpload ? "region" : "full",
                    width,
                    height,
                    uploadWidth,
                    uploadHeight,
                    uploadX,
                    uploadZ,
                    uploadedBytes);
                TracyPlot("Runtime/Terrain/UploadBytes", static_cast<int64_t>(uploadedBytes));
                TracyPlot("Runtime/Terrain/UploadWidth", static_cast<int64_t>(uploadWidth));
                TracyPlot("Runtime/Terrain/UploadHeight", static_cast<int64_t>(uploadHeight));
                TracyPlot("Runtime/Terrain/UploadModeFull", static_cast<int64_t>(usedRegionUpload ? 0 : 1));
            }
        }

        if (uploaded)
        {
            uploadedAnyWeightmap = true;
            weightmap.dirty = false;
            Scene::ClearWeightmapDirtyRegion(weightmap);

            const auto uploadEnd = std::chrono::steady_clock::now();
            const auto uploadCpuUs =
                std::chrono::duration_cast<std::chrono::microseconds>(uploadEnd - uploadStart).count();
            TracyPlot("Runtime/Terrain/UploadCpuUs", static_cast<int64_t>(uploadCpuUs));
        }
    }

    if (uploadedAnyWeightmap)
    {
        const u64 currentFrame = m_frameCount;
        const auto lastFrameIt = s_lastDescriptorUpdateFrame.find(&terrain);
        u32 streak = 1u;
        if (lastFrameIt != s_lastDescriptorUpdateFrame.end() && (lastFrameIt->second + 1u) == currentFrame)
        {
            const auto streakIt = s_descriptorUpdateStreak.find(&terrain);
            if (streakIt != s_descriptorUpdateStreak.end())
            {
                streak = streakIt->second + 1u;
            }
        }

        s_lastDescriptorUpdateFrame[&terrain] = currentFrame;
        s_descriptorUpdateStreak[&terrain] = streak;
        if (streak >= 60u && (streak % 60u) == 0u)
        {
            GEN_LOG_WARN(
                kLogCategory,
                "[Terrain] Terrain descriptors/weightmaps have updated every frame for %u consecutive frames.",
                streak);
        }
    }
    else
    {
        s_descriptorUpdateStreak[&terrain] = 0u;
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
                                        Asset::AssetID meshAssetOverride,
                                        Scene::TerrainComponent* terrainOverride,
                                        u64 sharedIndexBufferKey,
                                        u32 terrainResolvedLod)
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
            slotMaterialAssetId = ResolveFoliageSubMeshMaterialSlot(
                mesh.materialSlots,
                subMesh.materialIndex,
                subMeshIndex,
                subMeshCount);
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
        submission.sharedIndexBufferKey = sharedIndexBufferKey;
        submission.model = model;
        submission.boneMatrices = boneMatrices;
        submission.enableSkinning = entityEnableSkinning && !boneMatrices.IsEmpty();
        submission.castShadows = mesh.castShadows && subMeshCastShadows;
        if (terrainOverride != nullptr && m_terrainDebugOptions.enabled && m_terrainDebugOptions.disableShadows)
        {
            submission.castShadows = false;
        }
        submission.terrain = terrainOverride;
        submission.useTerrainDrawPath = (terrainOverride != nullptr);
        submission.terrainResolvedLod = terrainResolvedLod;
        submission.hasResolvedMaterial = TryResolveSubmissionMaterial(
            mesh,
            slotMaterialAssetId,
            importedSlotIndex,
            entityMaterial,
            meshAssetOverride,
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

#if 0
void MainLoop::QueueTerrainFoliageSubmissions(ECS::Entity terrainEntity,
                                              const Scene::TransformComponent& terrainTransform,
                                              Scene::TerrainComponent& terrain,
                                              const Frustum& cameraFrustum,
                                              bool hasCameraFrustum,
                                              bool enableFrustumCulling,
                                              const Vec3& cameraPosition,
                                              bool hasCameraPosition)
{
    ZoneScopedN("Renderer foliage submission");

    if (m_ctx == nullptr || m_ctx->registry == nullptr)
    {
        return;
    }

    if (terrain.foliage.dirty)
    {
        Scene::RebuildFoliageBatches(terrain);
    }

    if (terrain.foliage.cells.empty())
    {
        return;
    }

    m_foliageDebugStats.totalInstances += static_cast<u32>(terrain.foliage.instances.size());
    m_foliageDebugStats.totalCells += static_cast<u32>(terrain.foliage.cells.size());
    m_foliageDebugStats.dirtyClusters += static_cast<u32>(terrain.foliage.dirtyCellSet.size());
    m_foliageDebugStats.dirtyCells += static_cast<u32>(terrain.foliage.dirtyCellSet.size());
    m_foliageDebugStats.grassInstanceCount += terrain.foliage.stats.grassInstanceCount;
    m_foliageDebugStats.treeInstanceCount += terrain.foliage.stats.treeInstanceCount;

    u32 terrainVisibleInstances = 0u;
    u32 terrainCulledInstances = 0u;
    u32 terrainFoliageDrawCalls = 0u;
    u32 terrainFoliageBatchCount = 0u;
    u32 terrainShadowCastingInstances = 0u;
    u32 terrainFoliageShadowDrawCalls = 0u;
    u32 terrainGrassShadowDrawCalls = 0u;
    u32 terrainInstanceUploads = 0u;
    u32 terrainGrassInstanceUploads = 0u;
    u64 terrainUploadBytes = 0u;
    u64 terrainGrassUploadBytes = 0u;
    terrain.foliage.stats.visibleCells = 0u;
    terrain.foliage.stats.visibleGrassCells = 0u;
    terrain.foliage.stats.visibleGrassInstances = 0u;
    terrain.foliage.stats.grassCellsChecked = 0u;
    terrain.foliage.stats.rebuiltCellBatches = 0u;
    terrain.foliage.stats.rebuiltGrassBatches = 0u;
    terrain.foliage.stats.submittedInstances = 0u;
    terrain.foliage.stats.skippedByCellCulling = 0u;
    terrain.foliage.stats.cellCullCpuMs = 0.0f;
    terrain.foliage.stats.batchRebuildCpuMs = 0.0f;
    terrain.foliage.stats.instanceUploadCpuMs = 0.0f;
    terrain.foliage.stats.submissionCpuMs = 0.0f;
    terrain.foliage.stats.instanceBufferUploads = 0u;
    terrain.foliage.stats.grassInstanceBufferUploads = 0u;
    terrain.foliage.stats.uploadBytes = 0u;
    terrain.foliage.stats.grassUploadBytes = 0u;
    terrain.foliage.stats.vectorReallocations = 0u;
    terrain.foliage.stats.descriptorUpdates = 0u;
    terrain.foliage.stats.materialBinds = 0u;
    terrain.foliage.stats.shaderBinds = 0u;
    terrain.foliage.stats.grassSortingCount = 0u;
    terrain.foliage.stats.grassCollisionRegistrations = 0u;
    terrain.foliage.stats.grassRaycastRegistrations = 0u;
    terrain.foliage.stats.grassDebugRowsDrawn = 0u;
    terrain.foliage.stats.grassDrawCalls = 0u;
    terrain.foliage.stats.grassIndirectDrawCalls = 0u;
    terrain.foliage.stats.grassBatchesSubmitted = 0u;
    terrain.foliage.stats.grassPipelineBinds = 0u;
    terrain.foliage.stats.grassDescriptorBinds = 0u;
    terrain.foliage.stats.grassVertexBufferBinds = 0u;
    terrain.foliage.stats.grassIndexBufferBinds = 0u;
    terrain.foliage.stats.grassInstanceBufferBinds = 0u;
    terrain.foliage.stats.grassSubmissionInstances = 0u;
    terrain.foliage.stats.grassSubmissionCpuMs = 0.0f;

    struct GrassSubmissionCacheEntry
    {
        std::vector<VisibleMeshSubmission> submissions{};
        u32 visibleGrassCells = 0u;
        u32 grassCellsChecked = 0u;
        u32 grassDrawCalls = 0u;
        u32 grassBatchesSubmitted = 0u;
        u32 grassPipelineBinds = 0u;
        u32 grassDescriptorBinds = 0u;
        u32 grassVertexBufferBinds = 0u;
        u32 grassIndexBufferBinds = 0u;
        u32 grassInstanceBufferBinds = 0u;
        u32 grassSubmissionInstances = 0u;
        u32 grassInstancesSubmitted = 0u;
        u32 grassInstancesSkippedByCellCulling = 0u;
        u32 grassShadowDrawCalls = 0u;
        f32 grassSubmissionCpuMs = 0.0f;
    };

    static std::unordered_map<u64, GrassSubmissionCacheEntry> s_grassSubmissionCache{};
    const u64 terrainRuntimeKey = (static_cast<u64>(terrainEntity.generation) << 32ull)
        | static_cast<u64>(terrainEntity.index);
    GrassSubmissionCacheEntry& grassCache = s_grassSubmissionCache[terrainRuntimeKey];

    auto computeGrassVisibilityCell = [&]() -> glm::ivec2
    {
        if (!hasCameraPosition)
        {
            return glm::ivec2(std::numeric_limits<i32>::min());
        }

        const Mat4x4 inverseWorld = terrainTransform.worldMatrix.Inverse();
        const Vec3 localCamera = inverseWorld.TransformPoint(cameraPosition);
        const f32 safeCellSize = std::max(terrain.foliage.grassCellSize, 1.0f);
        return glm::ivec2(
            static_cast<i32>(std::floor(localCamera.x / safeCellSize)),
            static_cast<i32>(std::floor(localCamera.z / safeCellSize)));
    };

    bool grassUnlimitedRange = false;
    f32 grassMaxCullDistance = MaxTypeCullDistance(terrain.foliage, Scene::FoliageRenderType::Grass, grassUnlimitedRange);
    if (grassUnlimitedRange)
    {
        grassMaxCullDistance = std::max(terrain.maxRenderDistance, std::max(terrain.foliage.grassCellSize, 1.0f));
    }

    bool treeUnlimitedRange = false;
    f32 treeMaxCullDistance = MaxTypeCullDistance(terrain.foliage, Scene::FoliageRenderType::Mesh, treeUnlimitedRange);
    if (treeUnlimitedRange)
    {
        treeMaxCullDistance = std::max(terrain.maxRenderDistance, std::max(terrain.foliage.treeCellSize, 1.0f));
    }

    Scene::GrassVisibilityCache& grassVisibilityCache = terrain.foliage.grassVisibilityCache;
    const glm::ivec2 currentGrassVisibilityCell = computeGrassVisibilityCell();
    const bool sameGrassCell = grassVisibilityCache.lastCameraCell == currentGrassVisibilityCell;
    const bool sameGrassCullDistance = std::abs(grassVisibilityCache.lastCullDistance - grassMaxCullDistance) <= 0.001f;
    const bool canReuseCandidateCells = hasCameraPosition
        && !grassVisibilityCache.dirty
        && sameGrassCell
        && sameGrassCullDistance;

    std::vector<VisibleMeshSubmission> rebuiltGrassSubmissions{};
    rebuiltGrassSubmissions.clear();
    static thread_local std::vector<Scene::FoliageCellKey> s_candidateCellKeys{};
    static thread_local std::vector<Scene::FoliageCellKey> s_visibleCellKeys{};

    if (canReuseCandidateCells)
    {
        s_candidateCellKeys = grassVisibilityCache.candidateCells;
        terrain.foliage.stats.grassCellsChecked = grassCache.grassCellsChecked;
    }
    else
    {
        {
            ZoneScopedN("GrassBuildCandidateCellRange");
            u32 cellsChecked = 0u;
            BuildVisibleFoliageCellKeyList(
                terrain,
                terrainTransform,
                cameraPosition,
                hasCameraPosition,
                s_candidateCellKeys,
                cellsChecked,
                &terrain.foliage.stats.vectorReallocations);
            terrain.foliage.stats.grassCellsChecked = cellsChecked;
        }

        {
            ZoneScopedN("GrassCandidateCellCacheUpdate");
            grassVisibilityCache.candidateCells = s_candidateCellKeys;
            grassVisibilityCache.lastCameraCell = currentGrassVisibilityCell;
            grassVisibilityCache.lastCullDistance = grassMaxCullDistance;
            grassVisibilityCache.dirty = false;
            grassCache.grassCellsChecked = terrain.foliage.stats.grassCellsChecked;
        }
    }

    {
        ZoneScopedN("GrassCellFrustumTests");
        const auto cellCullStart = std::chrono::high_resolution_clock::now();
        s_visibleCellKeys.clear();
        ReserveWithDoubling(
            s_visibleCellKeys,
            s_candidateCellKeys.size(),
            &terrain.foliage.stats.vectorReallocations);
        for (const Scene::FoliageCellKey& cellKey : s_candidateCellKeys)
        {
            auto cellIt = terrain.foliage.cells.find(cellKey);
            if (cellIt == terrain.foliage.cells.end())
            {
                continue;
            }

            Scene::FoliageCell& cell = cellIt->second;
            cell.visible = false;
            if (cell.instanceIds.empty())
            {
                continue;
            }

            if (hasCameraPosition && cell.bounds.IsValid())
            {
                const bool isTreeCell = IsTreeFoliageCellKey(cellKey);
                const f32 cellCullDistance = isTreeCell ? treeMaxCullDistance : grassMaxCullDistance;
                if (cellCullDistance > 0.0f)
                {
                    const Vec3 worldCenter = terrainTransform.worldMatrix.TransformPoint(cell.bounds.Center());
                    const Vec3 worldScale = terrainTransform.worldMatrix.GetScale();
                    const f32 maxWorldScale = std::max(
                        std::max(std::abs(worldScale.x), std::abs(worldScale.y)),
                        std::max(std::abs(worldScale.z), 0.001f));
                    const f32 worldRadius = cell.bounds.Extents().Length() * maxWorldScale;
                    const f32 maxDistance = cellCullDistance + worldRadius;
                    const Vec3 toCamera = worldCenter - cameraPosition;
                    if (toCamera.LengthSquared() > (maxDistance * maxDistance))
                    {
                        m_foliageDebugStats.culledInstances += static_cast<u32>(cell.instanceIds.size());
                        terrain.foliage.stats.skippedByCellCulling += static_cast<u32>(cell.instanceIds.size());
                        terrainCulledInstances += static_cast<u32>(cell.instanceIds.size());
                        continue;
                    }
                }
            }

            if (cell.bounds.IsValid()
                && !IsSubMeshVisibleInFrustum(
                    cameraFrustum,
                    hasCameraFrustum,
                    enableFrustumCulling,
                    cell.bounds,
                    terrainTransform.worldMatrix))
            {
                m_foliageDebugStats.culledInstances += static_cast<u32>(cell.instanceIds.size());
                terrain.foliage.stats.skippedByCellCulling += static_cast<u32>(cell.instanceIds.size());
                terrainCulledInstances += static_cast<u32>(cell.instanceIds.size());
                continue;
            }

            cell.visible = true;
            s_visibleCellKeys.push_back(cellKey);
            ++terrain.foliage.stats.visibleCells;
        }

        const auto cellCullEnd = std::chrono::high_resolution_clock::now();
        terrain.foliage.stats.cellCullCpuMs += static_cast<f32>(
            std::chrono::duration<double, std::milli>(cellCullEnd - cellCullStart).count());
    }

    {
        // Hash the frustum-visible cell set; dirty the submission cache when it changes.
        u64 newVisibleHash = 0xcbf29ce484222325ull;
        for (const Scene::FoliageCellKey& k : s_visibleCellKeys)
        {
            newVisibleHash ^= static_cast<u64>(static_cast<u32>(k.x));
            newVisibleHash *= 1099511628211ull;
            newVisibleHash ^= static_cast<u64>(static_cast<u32>(k.z));
            newVisibleHash *= 1099511628211ull;
        }
        if (newVisibleHash != grassVisibilityCache.lastFrustumVisibleHash)
        {
            grassVisibilityCache.lastFrustumVisibleHash = newVisibleHash;
            terrain.foliage.grassSubmissionCache.dirty = true;
        }
    }
    const bool canReuseGrassSubmissions = !terrain.foliage.grassSubmissionCache.dirty
        && !grassCache.submissions.empty();

    if (terrain.foliage.grassSubmissionCache.dirty)
    {
        ZoneScopedN("GrassSubmissionCacheBuild");
        auto& submissionCache = terrain.foliage.grassSubmissionCache;
        submissionCache.groups.clear();

        std::unordered_map<Scene::GrassRenderGroupKey, usize, Scene::GrassRenderGroupKeyHasher> groupLookup{};
        groupLookup.reserve(s_visibleCellKeys.size());

        for (const Scene::FoliageCellKey& cellKey : s_visibleCellKeys)
        {
            const auto cellIt = terrain.foliage.cells.find(cellKey);
            if (cellIt == terrain.foliage.cells.end())
            {
                continue;
            }

            const Scene::FoliageCell& cell = cellIt->second;
            for (const auto& [batchKey, batch] : cell.batches)
            {
                (void)batch;
                if (batchKey.renderType != Scene::FoliageRenderType::Grass)
                {
                    continue;
                }

                Scene::GrassRenderGroupKey groupKey{};
                groupKey.mesh = batchKey.mesh;
                groupKey.materialSlots = batchKey.materialSlots;
                groupKey.material = batchKey.material;
                groupKey.shader = batchKey.shader;
                groupKey.lod = 0u;
                groupKey.castShadows = batchKey.castShadows;

                usize groupIndex = 0u;
                const auto existing = groupLookup.find(groupKey);
                if (existing == groupLookup.end())
                {
                    groupIndex = submissionCache.groups.size();
                    groupLookup.emplace(groupKey, groupIndex);
                    submissionCache.groups.push_back(Scene::GrassRenderGroup{});
                    submissionCache.groups.back().key = groupKey;
                }
                else
                {
                    groupIndex = existing->second;
                }

                submissionCache.groups[groupIndex].sources.push_back(Scene::GrassRenderGroupSource{ cellKey, batchKey });
            }
        }
    }

    struct SubMeshPrep
    {
        u32 indexOffset = 0u;
        u32 indexCount = 0u;
        u32 importedSlotIndex = MaterialResolver::kInvalidSlotIndex;
        Asset::AssetID slotMaterialAssetId = Asset::AssetID::Invalid();
        AABB localBounds{};
        bool hasLocalBounds = false;
        bool materialResolved = false;
        bool transparent = false;
        u64 submissionMaterialKey = 0ull;
        Scene::MaterialComponent resolvedMaterial{};
        VisibleMeshSubmission templateSubmission{};
    };
    static thread_local std::vector<SubMeshPrep> s_subMeshPrepScratch{};
    static thread_local std::vector<u8> s_subMeshSubmittedScratch{};
    static thread_local std::vector<u8> s_subMeshShadowSubmittedScratch{};

    if (canReuseGrassSubmissions)
    {
        ZoneScopedN("GrassSubmitCachedGroups");
        ReserveWithDoubling(
            m_visibleFoliageSubmissions,
            m_visibleFoliageSubmissions.size() + grassCache.submissions.size(),
            &terrain.foliage.stats.vectorReallocations);
        m_visibleFoliageSubmissions.insert(
            m_visibleFoliageSubmissions.end(),
            grassCache.submissions.begin(),
            grassCache.submissions.end());

        terrain.foliage.stats.visibleGrassCells = grassCache.visibleGrassCells;
        terrain.foliage.stats.grassDrawCalls = grassCache.grassDrawCalls;
        terrain.foliage.stats.grassIndirectDrawCalls = grassCache.grassDrawCalls;
        terrain.foliage.stats.grassBatchesSubmitted = grassCache.grassBatchesSubmitted;
        terrain.foliage.stats.grassPipelineBinds = grassCache.grassPipelineBinds;
        terrain.foliage.stats.grassDescriptorBinds = grassCache.grassDescriptorBinds;
        terrain.foliage.stats.grassVertexBufferBinds = grassCache.grassVertexBufferBinds;
        terrain.foliage.stats.grassIndexBufferBinds = grassCache.grassIndexBufferBinds;
        terrain.foliage.stats.grassInstanceBufferBinds = grassCache.grassInstanceBufferBinds;
        terrain.foliage.stats.grassSubmissionInstances = grassCache.grassSubmissionInstances;
        terrain.foliage.stats.grassSubmissionCpuMs = 0.0f;
        terrain.foliage.stats.visibleGrassInstances += grassCache.grassInstancesSubmitted;
        terrain.foliage.stats.submittedInstances += grassCache.grassInstancesSubmitted;
        terrain.foliage.stats.skippedByCellCulling += grassCache.grassInstancesSkippedByCellCulling;
        terrainVisibleInstances += grassCache.grassInstancesSubmitted;
        terrainFoliageDrawCalls += grassCache.grassDrawCalls;
        terrainFoliageBatchCount += grassCache.grassBatchesSubmitted;
        terrainGrassShadowDrawCalls += grassCache.grassShadowDrawCalls;

        m_foliageDebugStats.visibleGrassCells += grassCache.visibleGrassCells;
        m_foliageDebugStats.drawCalls += grassCache.grassDrawCalls;
        m_foliageDebugStats.grassDrawCalls += grassCache.grassDrawCalls;
        m_foliageDebugStats.grassIndirectDrawCalls += grassCache.grassDrawCalls;
        m_foliageDebugStats.grassBatchesSubmitted += grassCache.grassBatchesSubmitted;
        m_foliageDebugStats.grassPipelineBinds += grassCache.grassPipelineBinds;
        m_foliageDebugStats.grassDescriptorBinds += grassCache.grassDescriptorBinds;
        m_foliageDebugStats.grassVertexBufferBinds += grassCache.grassVertexBufferBinds;
        m_foliageDebugStats.grassIndexBufferBinds += grassCache.grassIndexBufferBinds;
        m_foliageDebugStats.grassInstanceBufferBinds += grassCache.grassInstanceBufferBinds;
        m_foliageDebugStats.grassSubmissionInstances += grassCache.grassSubmissionInstances;
        m_foliageDebugStats.grassInstancesSubmitted += grassCache.grassInstancesSubmitted;
        m_foliageDebugStats.grassSubmittedInstances += grassCache.grassInstancesSubmitted;
        m_foliageDebugStats.visibleInstances += grassCache.grassInstancesSubmitted;
        m_foliageDebugStats.submittedInstances += grassCache.grassInstancesSubmitted;
        m_foliageDebugStats.grassInstancesSkippedByCellCulling += grassCache.grassInstancesSkippedByCellCulling;
        m_foliageDebugStats.grassShadowDrawCalls += grassCache.grassShadowDrawCalls;
        m_foliageDebugStats.foliageShadowDrawCalls += grassCache.grassShadowDrawCalls;
    }

    const auto submissionStart = std::chrono::high_resolution_clock::now();
    if (!canReuseGrassSubmissions)
    {
        ZoneScopedN("GrassSubmissionCacheBuild");
    }
    {
        ZoneScopedN("GrassSubmitCachedGroups");
        for (const Scene::FoliageCellKey& cellKey : s_visibleCellKeys)
        {
        auto cellIt = terrain.foliage.cells.find(cellKey);
        if (cellIt == terrain.foliage.cells.end())
        {
            continue;
        }

        Scene::FoliageCell& cell = cellIt->second;

        if (cell.dirty)
        {
            Scene::RebuildFoliageCellBatches(terrain, cellKey);
        }

        bool cellContainsGrass = false;
        for (const auto& [batchKey, batch] : cell.batches)
        {
            (void)batch;
            if (batchKey.renderType == Scene::FoliageRenderType::Grass)
            {
                cellContainsGrass = true;
                break;
            }
        }
        if (cellContainsGrass)
        {
            ++terrain.foliage.stats.visibleGrassCells;
            ++m_foliageDebugStats.visibleGrassCells;
        }

        for (auto& [batchKey, batch] : cell.batches)
        {
            (void)batchKey;
            if (!batch.key.mesh.IsValid() || batch.instanceIds.empty())
            {
                continue;
            }

            ++m_foliageDebugStats.batches;
            ++m_foliageDebugStats.submittedBatches;
            ++terrainFoliageBatchCount;

            const usize typeIndex = static_cast<usize>(batch.key.foliageTypeIndex);
            if (typeIndex >= terrain.foliage.foliageTypes.size())
            {
                continue;
            }

            const Scene::FoliageType& foliageType = terrain.foliage.foliageTypes[typeIndex];
            if (!foliageType.enabled)
            {
                continue;
            }
            const bool isGrassRenderType = (batch.key.renderType == Scene::FoliageRenderType::Grass);
            if (isGrassRenderType && canReuseGrassSubmissions)
            {
                continue;
            }

            if (isGrassRenderType)
            {
                terrain.foliage.stats.grassBatchesSubmitted += 1u;
                terrain.foliage.stats.grassPipelineBinds += 1u;
                terrain.foliage.stats.grassDescriptorBinds += 1u;
                terrain.foliage.stats.grassVertexBufferBinds += 1u;
                terrain.foliage.stats.grassIndexBufferBinds += 1u;
                terrain.foliage.stats.grassInstanceBufferBinds += 1u;
            }

            if (hasCameraPosition && cell.bounds.IsValid())
            {
                ZoneScopedN("Grass distance culling");
                const Vec3 cellCenterWorld = terrainTransform.worldMatrix.TransformPoint(cell.bounds.Center());
                const Vec3 toCamera = cellCenterWorld - cameraPosition;
                const f32 cullEndDistance = std::max(foliageType.cullEndDistance, 0.0f);
                if (cullEndDistance > 0.0f
                    && toCamera.LengthSquared() > (cullEndDistance * cullEndDistance))
                {
                    terrain.foliage.stats.skippedByCellCulling += static_cast<u32>(batch.instanceIds.size());
                    if (isGrassRenderType)
                    {
                        m_foliageDebugStats.grassInstancesSkippedByCellCulling += static_cast<u32>(batch.instanceIds.size());
                    }
                    terrainCulledInstances += static_cast<u32>(batch.instanceIds.size());
                    continue;
                }
            }

            Asset::AssetHandleBase meshHandle = Asset::AssetHandleBase::Invalid();
            if (!TryResolveRuntimeMeshHandle(batch.key.mesh, meshHandle))
            {
                continue;
            }

            MeshViewCacheEntry meshView{};
            if (!TryGetCachedMeshView(meshHandle, meshView) || meshView.indexCount == 0)
            {
                continue;
            }

            if (batch.dirty)
            {
                ZoneScopedN("GrassInstanceBufferUploads");
                const auto uploadStart = std::chrono::high_resolution_clock::now();
                ++terrainInstanceUploads;
                batch.uploadRevision += 1u;
                batch.dirty = false;
                const u64 uploadBytes = sizeof(Scene::FoliageInstance) * static_cast<u64>(batch.instanceIndices.size());
                terrainUploadBytes += uploadBytes;
                terrain.foliage.stats.descriptorUpdates += 1u;
                if (isGrassRenderType)
                {
                    ++terrainGrassInstanceUploads;
                    terrainGrassUploadBytes += uploadBytes;
                    terrain.foliage.grassSubmissionCache.dirty = true;
                }
                const auto uploadEnd = std::chrono::high_resolution_clock::now();
                terrain.foliage.stats.instanceUploadCpuMs += static_cast<f32>(
                    std::chrono::duration<double, std::milli>(uploadEnd - uploadStart).count());
            }

            const u32 subMeshCount = meshView.subMeshCount > 0 ? meshView.subMeshCount : 1u;
            ReserveWithDoubling(
                s_subMeshPrepScratch,
                subMeshCount,
                &terrain.foliage.stats.vectorReallocations);
            s_subMeshPrepScratch.resize(subMeshCount);
            Scene::MeshComponent foliageMesh{};
            foliageMesh.meshAssetId = batch.key.mesh;
            foliageMesh.materialSlots = batch.key.materialSlots;
            foliageMesh.materialAssetId = batch.key.material;
            foliageMesh.visible = true;
            foliageMesh.castShadows = batch.key.castShadows;

            const u64 foliageMeshKey = BuildMeshKey(meshHandle);
            const u32 grassShaderAssetHigh = static_cast<u32>(batch.key.shader.high & 0xFFFFFFFFull);
            const u32 grassShaderAssetLow = static_cast<u32>(batch.key.shader.low & 0xFFFFFFFFull);
            const u32 batchGrassFloatCount = std::min(batch.grassFloatCount, Render::BindlessMeshDrawDesc::kMaxGrassFloatParameters);
            const u32 batchGrassVectorCount = std::min(batch.grassVectorCount, Render::BindlessMeshDrawDesc::kMaxGrassVectorParameters);
            const u32 batchGrassTextureCount = std::min(batch.grassTextureCount, Render::BindlessMeshDrawDesc::kMaxGrassTextureParameters);

            for (u32 subMeshIndex = 0u; subMeshIndex < subMeshCount; ++subMeshIndex)
            {
                SubMeshPrep& prep = s_subMeshPrepScratch[subMeshIndex];
                if (meshView.subMeshCount > 0)
                {
                    Asset::GenaMeshSubMesh subMesh{};
                    std::memcpy(
                        &subMesh,
                        meshView.subMeshData.Data() + (static_cast<usize>(subMeshIndex) * meshView.subMeshStride),
                        sizeof(Asset::GenaMeshSubMesh));
                    prep.indexOffset = subMesh.indexOffset;
                    prep.indexCount = subMesh.indexCount;
                    prep.importedSlotIndex = subMesh.materialIndex;
                }
                else
                {
                    prep.indexOffset = 0u;
                    prep.indexCount = meshView.indexCount;
                }

                prep.slotMaterialAssetId = ResolveFoliageSubMeshMaterialSlot(
                    foliageMesh.materialSlots,
                    prep.importedSlotIndex,
                    subMeshIndex,
                    expectedSubMeshCount);

                prep.hasLocalBounds = TryComputeLocalSubMeshBounds(
                    meshView.vertexData,
                    meshView.indexData,
                    meshView.vertexCount,
                    meshView.vertexStride,
                    meshView.indexElementSize,
                    meshView.subMeshData,
                    meshView.subMeshCount,
                    meshView.subMeshStride,
                    subMeshIndex,
                    prep.indexOffset,
                    prep.indexCount,
                    prep.localBounds);

                prep.materialResolved = TryResolveSubmissionMaterial(
                    foliageMesh,
                    prep.slotMaterialAssetId,
                    prep.importedSlotIndex,
                    nullptr,
                    batch.key.mesh,
                    prep.resolvedMaterial);

                const Scene::MaterialComponent& submissionMaterial =
                    prep.materialResolved ? prep.resolvedMaterial : Scene::MaterialComponent{};
                prep.transparent = IsTransparentSubmissionMaterial(submissionMaterial);

                u64 materialKey = BuildSubmissionMaterialKey(submissionMaterial);
                for (const Asset::AssetID materialSlot : batch.key.materialSlots)
                {
                    materialKey = HashCombine(materialKey, BuildStableAssetKey(materialSlot));
                }
                materialKey = HashCombine(materialKey, BuildStableAssetKey(batch.key.shader));
                materialKey = HashCombine(materialKey, static_cast<u64>(batch.key.renderType));
                materialKey = HashCombine(materialKey, batch.key.castShadows ? 1ull : 0ull);
                materialKey = HashCombine(materialKey, batch.key.receiveShadows ? 1ull : 0ull);
                prep.submissionMaterialKey = materialKey;

                prep.templateSubmission = {};
                prep.templateSubmission.meshKey = foliageMeshKey;
                prep.templateSubmission.vertexData = meshView.vertexData;
                prep.templateSubmission.indexData = meshView.indexData;
                prep.templateSubmission.vertexStride = meshView.vertexStride;
                prep.templateSubmission.indexElementSize = meshView.indexElementSize;
                prep.templateSubmission.indexOffset = prep.indexOffset;
                prep.templateSubmission.indexCount = prep.indexCount;
                prep.templateSubmission.castShadows = batch.key.castShadows;
                prep.templateSubmission.isFoliage = true;
                prep.templateSubmission.terrain = nullptr;
                prep.templateSubmission.enableSkinning = false;
                prep.templateSubmission.boneMatrices = Span<const Mat4x4>{};
                prep.templateSubmission.transparent = prep.transparent;
                prep.templateSubmission.grassRenderEnabled = isGrassRenderType;
                prep.templateSubmission.grassShaderAssetHigh = grassShaderAssetHigh;
                prep.templateSubmission.grassShaderAssetLow = grassShaderAssetLow;
                prep.templateSubmission.grassFloatCount = batchGrassFloatCount;
                prep.templateSubmission.grassFloatValues.fill(0.0f);
                for (u32 i = 0u; i < prep.templateSubmission.grassFloatCount; ++i)
                {
                    prep.templateSubmission.grassFloatValues[i] = batch.grassFloatValues[i];
                }
                prep.templateSubmission.grassVectorCount = batchGrassVectorCount;
                prep.templateSubmission.grassVectorValues.fill(Vec4::Zero());
                for (u32 i = 0u; i < prep.templateSubmission.grassVectorCount; ++i)
                {
                    const glm::vec4 value = batch.grassVectorValues[i];
                    prep.templateSubmission.grassVectorValues[i] = Vec4(value.x, value.y, value.z, value.w);
                }
                prep.templateSubmission.grassTextureCount = batchGrassTextureCount;
                prep.templateSubmission.grassTextureAssetIds.fill(Asset::AssetID::Invalid());
                prep.templateSubmission.grassTextureIndices.fill(Genesis::kInvalidIndex);
                for (u32 i = 0u; i < prep.templateSubmission.grassTextureCount; ++i)
                {
                    prep.templateSubmission.grassTextureAssetIds[i] = batch.grassTextureValues[i];
                }
                if (prep.materialResolved)
                {
                    prep.templateSubmission.material = prep.resolvedMaterial;
                    prep.templateSubmission.hasResolvedMaterial = true;
                }
                prep.templateSubmission.materialKey = prep.submissionMaterialKey;
                prep.templateSubmission.batchKey = BuildSubmissionBatchKey(
                    prep.templateSubmission.meshKey,
                    prep.templateSubmission.indexOffset,
                    prep.templateSubmission.indexCount,
                    prep.templateSubmission.transparent,
                    prep.templateSubmission.enableSkinning,
                    prep.templateSubmission.materialKey);
            }

            ReserveWithDoubling(
                s_subMeshSubmittedScratch,
                subMeshCount,
                &terrain.foliage.stats.vectorReallocations);
            ReserveWithDoubling(
                s_subMeshShadowSubmittedScratch,
                subMeshCount,
                &terrain.foliage.stats.vectorReallocations);
            s_subMeshSubmittedScratch.assign(subMeshCount, 0u);
            s_subMeshShadowSubmittedScratch.assign(subMeshCount, 0u);
            const usize worstCaseSubmissionCount = static_cast<usize>(batch.instanceIndices.size()) * static_cast<usize>(subMeshCount);
            ReserveWithDoubling(
                m_visibleFoliageSubmissions,
                m_visibleFoliageSubmissions.size() + worstCaseSubmissionCount,
                &terrain.foliage.stats.vectorReallocations);

            for (const u32 instanceIndex : batch.instanceIndices)
            {
                if (instanceIndex >= terrain.foliage.instances.size())
                {
                    continue;
                }

                const Scene::FoliageInstance& instance = terrain.foliage.instances[instanceIndex];
                const Vec3 localPosition(instance.position.x, instance.position.y, instance.position.z);
                const Vec3 localScale(instance.scale.x, instance.scale.y, instance.scale.z);
                const Mat4x4 localModel = Mat4x4::TRS(localPosition, Quat(instance.rotation), localScale);
                const Mat4x4 model = terrainTransform.worldMatrix * localModel;

                bool instanceSubmitted = false;
                bool instanceShadowSubmitted = false;
                for (u32 subMeshIndex = 0u; subMeshIndex < subMeshCount; ++subMeshIndex)
                {
                    const SubMeshPrep& prep = s_subMeshPrepScratch[subMeshIndex];
                    if (!isGrassRenderType
                        && prep.hasLocalBounds
                        && !IsSubMeshVisibleInFrustum(
                            cameraFrustum,
                            hasCameraFrustum,
                            enableFrustumCulling,
                            prep.localBounds,
                            model))
                    {
                        continue;
                    }

                    VisibleMeshSubmission submission = prep.templateSubmission;
                    submission.model = model;
                    m_visibleFoliageSubmissions.push_back(submission);
                    if (isGrassRenderType && !canReuseGrassSubmissions)
                    {
                        rebuiltGrassSubmissions.push_back(submission);
                    }
                    instanceSubmitted = true;
                    s_subMeshSubmittedScratch[subMeshIndex] = 1u;
                    if (submission.castShadows)
                    {
                        instanceShadowSubmitted = true;
                        s_subMeshShadowSubmittedScratch[subMeshIndex] = 1u;
                    }
                }

                if (instanceSubmitted)
                {
                    ++m_foliageDebugStats.visibleInstances;
                    ++m_foliageDebugStats.submittedInstances;
                    ++terrainVisibleInstances;
                    ++terrain.foliage.stats.submittedInstances;
                    if (foliageType.renderType == Scene::FoliageRenderType::Grass)
                    {
                        terrain.foliage.stats.grassSubmissionInstances += 1u;
                        ++terrain.foliage.stats.visibleGrassInstances;
                        ++m_foliageDebugStats.grassInstancesSubmitted;
                        ++m_foliageDebugStats.grassSubmittedInstances;
                    }
                    else
                    {
                        ++m_foliageDebugStats.treeSubmittedInstances;
                    }
                }
                else
                {
                    ++m_foliageDebugStats.culledInstances;
                    ++terrainCulledInstances;
                }

                if (instanceShadowSubmitted)
                {
                    ++m_foliageDebugStats.shadowCastingInstances;
                    ++terrainShadowCastingInstances;
                }
            }

            for (u32 subMeshIndex = 0u; subMeshIndex < subMeshCount; ++subMeshIndex)
            {
                if (s_subMeshSubmittedScratch[subMeshIndex] != 0u)
                {
                    ++m_foliageDebugStats.drawCalls;
                    ++terrainFoliageDrawCalls;
                    terrain.foliage.stats.materialBinds += 1u;
                    if (isGrassRenderType)
                    {
                        terrain.foliage.stats.grassDrawCalls += 1u;
                        terrain.foliage.stats.grassIndirectDrawCalls += 1u;
                        terrain.foliage.stats.shaderBinds += 1u;
                    }
                }

                if (s_subMeshShadowSubmittedScratch[subMeshIndex] != 0u)
                {
                    ++m_foliageDebugStats.foliageShadowDrawCalls;
                    ++terrainFoliageShadowDrawCalls;
                    if (isGrassRenderType)
                    {
                        ++m_foliageDebugStats.grassShadowDrawCalls;
                        ++terrainGrassShadowDrawCalls;
                    }
                }
            }
        }
    }
    }
    const auto submissionEnd = std::chrono::high_resolution_clock::now();
    const f32 submissionCpuMs = static_cast<f32>(
        std::chrono::duration<double, std::milli>(submissionEnd - submissionStart).count());
    terrain.foliage.stats.submissionCpuMs += submissionCpuMs;
    if (!canReuseGrassSubmissions)
    {
        terrain.foliage.stats.grassSubmissionCpuMs += submissionCpuMs;
        terrain.foliage.grassSubmissionCache.dirty = false;

        grassCache.submissions = rebuiltGrassSubmissions;
        grassCache.visibleGrassCells = terrain.foliage.stats.visibleGrassCells;
        grassCache.grassCellsChecked = terrain.foliage.stats.grassCellsChecked;
        grassCache.grassDrawCalls = terrain.foliage.stats.grassDrawCalls;
        grassCache.grassBatchesSubmitted = terrain.foliage.stats.grassBatchesSubmitted;
        grassCache.grassPipelineBinds = terrain.foliage.stats.grassPipelineBinds;
        grassCache.grassDescriptorBinds = terrain.foliage.stats.grassDescriptorBinds;
        grassCache.grassVertexBufferBinds = terrain.foliage.stats.grassVertexBufferBinds;
        grassCache.grassIndexBufferBinds = terrain.foliage.stats.grassIndexBufferBinds;
        grassCache.grassInstanceBufferBinds = terrain.foliage.stats.grassInstanceBufferBinds;
        grassCache.grassSubmissionInstances = terrain.foliage.stats.grassSubmissionInstances;
        grassCache.grassInstancesSubmitted = terrain.foliage.stats.visibleGrassInstances;
        grassCache.grassInstancesSkippedByCellCulling = 0u;
        grassCache.grassShadowDrawCalls = terrain.foliage.stats.grassShadowDrawCalls;
        grassCache.grassSubmissionCpuMs = terrain.foliage.stats.grassSubmissionCpuMs;

        if (hasCameraPosition)
        {
            grassVisibilityCache.lastCameraCell = currentGrassVisibilityCell;
            grassVisibilityCache.lastCullDistance = grassMaxCullDistance;
            grassVisibilityCache.dirty = false;
        }
    }

    {
        ZoneScopedN("Grass debug stats collection");
        m_foliageDebugStats.instanceBufferUploads += terrainInstanceUploads;
        m_foliageDebugStats.grassInstanceBufferUploads += terrainGrassInstanceUploads;
        m_foliageDebugStats.uploadBytes += terrainUploadBytes;
        m_foliageDebugStats.grassUploadBytes += terrainGrassUploadBytes;
        m_foliageDebugStats.vectorReallocations += terrain.foliage.stats.vectorReallocations;
        m_foliageDebugStats.descriptorUpdates += terrain.foliage.stats.descriptorUpdates;
        m_foliageDebugStats.materialBinds += terrain.foliage.stats.materialBinds;
        m_foliageDebugStats.shaderBinds += terrain.foliage.stats.shaderBinds;
        m_foliageDebugStats.grassCellsChecked += terrain.foliage.stats.grassCellsChecked;
        m_foliageDebugStats.visibleGrassInstances += terrain.foliage.stats.visibleGrassInstances;
        m_foliageDebugStats.grassCellsTotal += terrain.foliage.stats.grassCellsTotal;
        m_foliageDebugStats.grassDrawCalls += terrain.foliage.stats.grassDrawCalls;
        m_foliageDebugStats.grassIndirectDrawCalls += terrain.foliage.stats.grassIndirectDrawCalls;
        m_foliageDebugStats.grassBatchesSubmitted += terrain.foliage.stats.grassBatchesSubmitted;
        m_foliageDebugStats.grassPipelineBinds += terrain.foliage.stats.grassPipelineBinds;
        m_foliageDebugStats.grassDescriptorBinds += terrain.foliage.stats.grassDescriptorBinds;
        m_foliageDebugStats.grassVertexBufferBinds += terrain.foliage.stats.grassVertexBufferBinds;
        m_foliageDebugStats.grassIndexBufferBinds += terrain.foliage.stats.grassIndexBufferBinds;
        m_foliageDebugStats.grassInstanceBufferBinds += terrain.foliage.stats.grassInstanceBufferBinds;
        m_foliageDebugStats.grassSubmissionInstances += terrain.foliage.stats.grassSubmissionInstances;
        m_foliageDebugStats.rebuiltGrassBatches += terrain.foliage.stats.rebuiltGrassBatches;
        m_foliageDebugStats.grassCollisionRegistrations += terrain.foliage.stats.grassCollisionRegistrations;
        m_foliageDebugStats.grassRaycastRegistrations += terrain.foliage.stats.grassRaycastRegistrations;
        m_foliageDebugStats.grassDebugRowsDrawn += terrain.foliage.stats.grassDebugRowsDrawn;
        m_foliageDebugStats.uploadedInstanceBuffersThisFrame += terrainInstanceUploads;
        m_foliageDebugStats.visibleCells += terrain.foliage.stats.visibleCells;
        m_foliageDebugStats.visibleClusters += terrain.foliage.stats.visibleCells;
        m_foliageDebugStats.rebuiltCellBatches += terrain.foliage.stats.rebuiltCellBatches;
        m_foliageDebugStats.rebuiltClustersThisFrame += terrain.foliage.stats.rebuiltCellBatches > 0u ? 1u : 0u;
        m_foliageDebugStats.cellCullCpuMs += terrain.foliage.stats.cellCullCpuMs;
        m_foliageDebugStats.batchRebuildCpuMs += terrain.foliage.stats.batchRebuildCpuMs;
        m_foliageDebugStats.instanceUploadCpuMs += terrain.foliage.stats.instanceUploadCpuMs;
        m_foliageDebugStats.submissionCpuMs += terrain.foliage.stats.submissionCpuMs;
        m_foliageDebugStats.grassSubmissionCpuMs += terrain.foliage.stats.grassSubmissionCpuMs;
        m_foliageDebugStats.foliageCpuTimeMs += terrain.foliage.stats.foliageUpdateCpuMs
            + terrain.foliage.stats.cellCullCpuMs
            + terrain.foliage.stats.batchRebuildCpuMs
            + terrain.foliage.stats.instanceUploadCpuMs
            + terrain.foliage.stats.submissionCpuMs;
        m_foliageDebugStats.paintingCpuMs += terrain.foliage.stats.paintingCpuMs;
        m_foliageDebugStats.eraseQueryCpuMs += terrain.foliage.stats.eraseQueryCpuMs;
    }
    terrain.foliage.stats.totalCells = static_cast<u32>(terrain.foliage.cells.size());
    terrain.foliage.stats.dirtyCells = static_cast<u32>(terrain.foliage.dirtyCellSet.size());
    terrain.foliage.stats.visibleInstances = terrainVisibleInstances;
    terrain.foliage.stats.culledInstances = terrainCulledInstances;
    terrain.foliage.stats.foliageDrawCalls = terrainFoliageDrawCalls;
    terrain.foliage.stats.foliageBatches = terrainFoliageBatchCount;
    terrain.foliage.stats.totalBatches = terrainFoliageBatchCount;
    terrain.foliage.stats.shadowCastingInstances = terrainShadowCastingInstances;
    terrain.foliage.stats.foliageShadowDrawCalls = terrainFoliageShadowDrawCalls;
    terrain.foliage.stats.grassShadowDrawCalls = terrainGrassShadowDrawCalls;
    terrain.foliage.stats.instanceBufferUploads = terrainInstanceUploads;
    terrain.foliage.stats.grassInstanceBufferUploads = terrainGrassInstanceUploads;
    terrain.foliage.stats.uploadBytes = terrainUploadBytes;
    terrain.foliage.stats.grassUploadBytes = terrainGrassUploadBytes;
    terrain.foliage.stats.foliageVisibleClusters = terrain.foliage.stats.visibleCells;
    terrain.foliage.stats.foliageDirtyClusters = terrain.foliage.stats.dirtyCells;
    terrain.foliage.stats.submittedBatches = terrainFoliageBatchCount;
    terrain.foliage.stats.uploadedInstanceBuffersThisFrame = terrainInstanceUploads;
}
#endif

void MainLoop::QueueTerrainFoliageSubmissions(ECS::Entity terrainEntity,
                                              const Scene::TransformComponent& terrainTransform,
                                              Scene::TerrainComponent& terrain,
                                              const Frustum& cameraFrustum,
                                              bool hasCameraFrustum,
                                              bool enableFrustumCulling,
                                              const Vec3& cameraPosition,
                                              bool hasCameraPosition)
{
    ZoneScopedN("HISMRenderSubmit");

    if (m_ctx == nullptr || m_ctx->registry == nullptr)
    {
        return;
    }

    if (terrain.foliage.dirty && !terrain.foliage.deferHismRebuilds)
    {
        Scene::RebuildFoliageBatches(terrain);
    }

    if (terrain.foliage.hismTrees.empty())
    {
        return;
    }

    terrain.foliage.stats.visibleCells = 0u;
    terrain.foliage.stats.visibleGrassCells = 0u;
    terrain.foliage.stats.visibleGrassInstances = 0u;
    terrain.foliage.stats.visibleInstances = 0u;
    terrain.foliage.stats.submittedInstances = 0u;
    terrain.foliage.stats.culledInstances = 0u;
    terrain.foliage.stats.foliageDrawCalls = 0u;
    terrain.foliage.stats.foliageBatches = 0u;
    terrain.foliage.stats.grassDrawCalls = 0u;
    terrain.foliage.stats.grassIndirectDrawCalls = 0u;
    terrain.foliage.stats.grassBatchesSubmitted = 0u;
    terrain.foliage.stats.instanceBufferUploads = 0u;
    terrain.foliage.stats.grassInstanceBufferUploads = 0u;
    terrain.foliage.stats.uploadBytes = 0u;
    terrain.foliage.stats.grassUploadBytes = 0u;
    terrain.foliage.stats.foliageShadowDrawCalls = 0u;
    terrain.foliage.stats.grassShadowDrawCalls = 0u;
    terrain.foliage.stats.shadowCastingInstances = 0u;
    terrain.foliage.stats.visibleLeafNodes = 0u;
    terrain.foliage.stats.uploadedClusterBuffers = 0u;
    terrain.foliage.stats.hismDrawCalls = 0u;
    terrain.foliage.stats.hismSubmittedInstances = 0u;
    terrain.foliage.stats.foliageVisibleClusters = 0u;
    terrain.foliage.stats.uploadedInstanceBuffersThisFrame = 0u;
    terrain.foliage.stats.submittedBatches = 0u;
    terrain.foliage.stats.grassSubmittedInstances = 0u;
    terrain.foliage.stats.treeSubmittedInstances = 0u;
    terrain.foliage.stats.cellCullCpuMs = 0.0f;
    terrain.foliage.stats.submissionCpuMs = 0.0f;
    terrain.foliage.stats.hismCullCpuMs = 0.0f;
    terrain.foliage.stats.hismSubmitCpuMs = 0.0f;

    m_foliageDebugStats.totalInstances += static_cast<u32>(terrain.foliage.instances.size());
    m_foliageDebugStats.totalCells += terrain.foliage.stats.totalClusterNodes;
    m_foliageDebugStats.grassInstanceCount += terrain.foliage.stats.grassInstanceCount;
    m_foliageDebugStats.treeInstanceCount += terrain.foliage.stats.treeInstanceCount;
    m_foliageDebugStats.foliageTypeCount += terrain.foliage.stats.foliageTypeCount;
    m_foliageDebugStats.hismTreeCount += terrain.foliage.stats.hismTreeCount;
    m_foliageDebugStats.clusterNodeCount += terrain.foliage.stats.totalClusterNodes;
    m_foliageDebugStats.dirtyClusters += terrain.foliage.stats.foliageDirtyClusters;
    m_foliageDebugStats.dirtyCells += terrain.foliage.stats.foliageDirtyClusters;

    const u64 terrainRuntimeKey = (static_cast<u64>(terrainEntity.generation) << 32ull)
        | static_cast<u64>(terrainEntity.index);

    double cullCpuMs = 0.0;
    double submitCpuMs = 0.0;
    for (u32 typeIndex = 0u; typeIndex < static_cast<u32>(terrain.foliage.runtimeTypes.size()); ++typeIndex)
    {
        const auto treeIt = terrain.foliage.hismTrees.find(typeIndex);
        if (treeIt == terrain.foliage.hismTrees.end())
        {
            continue;
        }

        Scene::FoliageHISMTree& tree = treeIt->second;
        if (tree.nodes.empty())
        {
            continue;
        }

        const Scene::FoliageTypeRuntime& runtimeType = terrain.foliage.runtimeTypes[typeIndex];
        const Scene::FoliageType& authoredType = terrain.foliage.foliageTypes[typeIndex];
        if (!runtimeType.enabled || !runtimeType.mesh.IsValid())
        {
            continue;
        }

        // ── Visibility cache (Part 5: relaxed frustum hash applied in BuildHismFrustumHash) ─────
        const glm::ivec3 cameraCell = hasCameraPosition
            ? ComputeHismVisibilityCell(
                cameraPosition,
                runtimeType.renderType == Scene::FoliageRenderType::Grass
                    ? terrain.foliage.grassCellSize
                    : terrain.foliage.treeCellSize)
            : glm::ivec3(std::numeric_limits<i32>::min());
        const u64 cullSettingsHash = BuildHismCullSettingsHash(
            runtimeType,
            hasCameraFrustum,
            enableFrustumCulling,
            hasCameraPosition);
        const u64 frustumHash = BuildHismFrustumHash(cameraFrustum, hasCameraFrustum && enableFrustumCulling);
        Scene::HISMVisibilityCache& visibilityCache = tree.visibilityCache;
        const bool updateVisibleLeaves =
            visibilityCache.dirty
            || visibilityCache.foliageRevision != terrain.foliage.foliageRevision
            || visibilityCache.lastCameraCell != cameraCell
            || visibilityCache.cullSettingsHash != cullSettingsHash
            || visibilityCache.frustumHash != frustumHash;

        const auto cullStart = std::chrono::high_resolution_clock::now();
        if (updateVisibleLeaves)
        {
            ZoneScopedN("HISMVisibleLeafCacheUpdate");
            ++m_foliageDebugStats.visibilityCacheMisses;
            Scene::CullFoliageTree(
                tree,
                runtimeType,
                cameraFrustum,
                terrainTransform.worldMatrix,
                hasCameraFrustum,
                enableFrustumCulling,
                cameraPosition.Glm(),
                hasCameraPosition,
                visibilityCache.visibleLeafNodes);
            visibilityCache.lastCameraCell = cameraCell;
            visibilityCache.foliageRevision = terrain.foliage.foliageRevision;
            visibilityCache.cullSettingsHash = cullSettingsHash;
            visibilityCache.frustumHash = frustumHash;
            ++visibilityCache.visibilityRevision;
            visibilityCache.dirty = false;
            tree.renderGroupCache.dirty = true;
        }
        else
        {
            ++m_foliageDebugStats.visibilityCacheHits;
        }
        const auto cullEnd = std::chrono::high_resolution_clock::now();
        cullCpuMs += std::chrono::duration<double, std::milli>(cullEnd - cullStart).count();
        const std::vector<u32>& visibleLeafNodes = visibilityCache.visibleLeafNodes;

        terrain.foliage.stats.visibleLeafNodes += static_cast<u32>(visibleLeafNodes.size());
        terrain.foliage.stats.visibleCells += static_cast<u32>(visibleLeafNodes.size());
        terrain.foliage.stats.foliageVisibleClusters += static_cast<u32>(visibleLeafNodes.size());
        if (runtimeType.renderType == Scene::FoliageRenderType::Grass)
        {
            terrain.foliage.stats.visibleGrassCells += static_cast<u32>(visibleLeafNodes.size());
        }

        const auto submitStart = std::chrono::high_resolution_clock::now();

        // ── Per-type resolved render state (Parts 1+2): mesh/material/renderStateHash cache ─────
        // TryResolveRuntimeMeshHandle + TryGetCachedMeshView are still called every frame to
        // validate asset residency (O(1) cache hits after load). The expensive per-submesh
        // material resolution and renderStateHash computation are gated behind asset-key staleness.
        Asset::AssetHandleBase foliageMeshHandle = Asset::AssetHandleBase::Invalid();
        if (!TryResolveRuntimeMeshHandle(runtimeType.mesh, foliageMeshHandle))
        {
            const auto submitEnd = std::chrono::high_resolution_clock::now();
            submitCpuMs += std::chrono::duration<double, std::milli>(submitEnd - submitStart).count();
            continue;
        }

        MeshViewCacheEntry foliageMeshView{};
        if (!TryGetCachedMeshView(foliageMeshHandle, foliageMeshView) || foliageMeshView.indexCount == 0u)
        {
            const auto submitEnd = std::chrono::high_resolution_clock::now();
            submitCpuMs += std::chrono::duration<double, std::milli>(submitEnd - submitStart).count();
            continue;
        }

        const u64 foliageMeshKey = BuildMeshKey(foliageMeshHandle);
        const u64 typeResolvedStateKey = HashCombine(terrainRuntimeKey, static_cast<u64>(typeIndex + 1u));
        HISMTypeResolvedState& resolvedState = m_hismResolvedStateCache[typeResolvedStateKey];

        const u32 expectedSubMeshCount = foliageMeshView.subMeshCount > 0u ? foliageMeshView.subMeshCount : 1u;
        const bool resolvedStateStale =
            !resolvedState.valid
            || resolvedState.meshKey != foliageMeshKey
            || resolvedState.lastMeshAssetId != runtimeType.mesh
            || resolvedState.lastMaterialAssetId != runtimeType.material
            || resolvedState.lastShaderAssetId != runtimeType.shader
            || resolvedState.lastCastShadows != runtimeType.castShadows
            || static_cast<u32>(resolvedState.subMeshes.size()) != expectedSubMeshCount;

        if (resolvedStateStale)
        {
            ZoneScopedN("HISMResolvedStateBuild");
            ++m_foliageDebugStats.resolvedRenderStateRebuilds;

            Scene::MeshComponent foliageMesh{};
            foliageMesh.meshAssetId = runtimeType.mesh;
            foliageMesh.materialAssetId = authoredType.material;
            foliageMesh.materialSlots = authoredType.materialSlots;
            if (foliageMesh.materialSlots.empty() && authoredType.material.IsValid())
            {
                foliageMesh.materialSlots.push_back(authoredType.material);
            }

            resolvedState.subMeshes.clear();
            resolvedState.subMeshes.resize(expectedSubMeshCount);

            u64 renderStateHash = 0xcbf29ce484222325ull;
            renderStateHash = HashCombine(renderStateHash, foliageMeshKey);
            renderStateHash = HashCombine(renderStateHash, BuildStableAssetKey(runtimeType.mesh));
            renderStateHash = HashCombine(renderStateHash, BuildStableAssetKey(runtimeType.material));
            renderStateHash = HashCombine(renderStateHash, BuildStableAssetKey(runtimeType.shader));
            renderStateHash = HashCombine(renderStateHash, runtimeType.castShadows ? 1ull : 0ull);
            renderStateHash = HashCombine(renderStateHash, static_cast<u64>(runtimeType.renderType));

            for (u32 subMeshIndex = 0u; subMeshIndex < expectedSubMeshCount; ++subMeshIndex)
            {
                HISMTypeResolvedState::SubMeshPrep& prep = resolvedState.subMeshes[subMeshIndex];
                prep = {};

                if (foliageMeshView.subMeshCount > 0u)
                {
                    Asset::GenaMeshSubMesh subMesh{};
                    std::memcpy(
                        &subMesh,
                        foliageMeshView.subMeshData.Data() + (static_cast<usize>(subMeshIndex) * foliageMeshView.subMeshStride),
                        sizeof(Asset::GenaMeshSubMesh));
                    prep.indexOffset = subMesh.indexOffset;
                    prep.indexCount = subMesh.indexCount;
                    prep.importedSlotIndex = subMesh.materialIndex;
                }
                else
                {
                    prep.indexOffset = 0u;
                    prep.indexCount = foliageMeshView.indexCount;
                }

                prep.slotMaterialAssetId = ResolveFoliageSubMeshMaterialSlot(
                    foliageMesh.materialSlots,
                    prep.importedSlotIndex,
                    subMeshIndex,
                    expectedSubMeshCount);

                prep.materialResolved = TryResolveSubmissionMaterial(
                    foliageMesh,
                    prep.slotMaterialAssetId,
                    prep.importedSlotIndex,
                    nullptr,
                    foliageMesh.meshAssetId,
                    prep.resolvedMaterial);
                prep.transparent = IsTransparentSubmissionMaterial(prep.resolvedMaterial);
                prep.materialKey = BuildSubmissionMaterialKey(prep.resolvedMaterial);

                renderStateHash = HashCombine(renderStateHash, BuildHismRenderStateHash(
                    foliageMeshKey,
                    prep.materialKey,
                    subMeshIndex,
                    prep.indexOffset,
                    prep.indexCount,
                    runtimeType.shader,
                    0u,
                    runtimeType.castShadows));
            }

            resolvedState.valid = true;
            resolvedState.meshKey = foliageMeshKey;
            resolvedState.renderStateHash = renderStateHash;
            resolvedState.lastMeshAssetId = runtimeType.mesh;
            resolvedState.lastMaterialAssetId = runtimeType.material;
            resolvedState.lastShaderAssetId = runtimeType.shader;
            resolvedState.lastCastShadows = runtimeType.castShadows;
            // Resolved state changed: force group-cache rebuild to re-emit with fresh material keys.
            tree.renderGroupCache.dirty = true;
        }

        const u32 subMeshCount = static_cast<u32>(resolvedState.subMeshes.size());
        const u64 terrainTransformHash = BuildMatrixHash(terrainTransform.worldMatrix);

        // ── Render group cache (Parts 3+4): shared instance buffer, gated upload revision ───────
        Scene::HISMRenderGroupCache& groupCache = tree.renderGroupCache;
        const bool rebuildRenderGroups =
            groupCache.dirty
            || groupCache.visibilityRevision != visibilityCache.visibilityRevision
            || groupCache.foliageRevision != terrain.foliage.foliageRevision
            || groupCache.terrainTransformHash != terrainTransformHash
            || groupCache.renderStateHash != resolvedState.renderStateHash;

        if (rebuildRenderGroups)
        {
            ZoneScopedN("HISMRenderGroupBuild");
            ++m_foliageDebugStats.renderGroupCacheMisses;
            m_foliageSubmissionsNeedSort = true;

            // Build shared instance buffer only when the visible leaf set or foliageRevision
            // changes. A pure render-state change (material/shader) leaves instances identical.
            const bool instancesChanged =
                groupCache.sharedInstances.empty()
                || groupCache.visibilityRevision != visibilityCache.visibilityRevision
                || groupCache.foliageRevision != terrain.foliage.foliageRevision
                || groupCache.terrainTransformHash != terrainTransformHash;

            if (instancesChanged)
            {
                ZoneScopedN("HISMSharedInstanceBuild");
                ++m_foliageDebugStats.instanceContentRebuilds;
                groupCache.sharedInstances.clear();
                usize totalInstanceCount = 0u;
                for (const u32 leafNodeIndex : visibleLeafNodes)
                {
                    if (leafNodeIndex < tree.nodes.size())
                    {
                        const Scene::FoliageClusterNode& leafNode = tree.nodes[leafNodeIndex];
                        if (leafNode.leaf && !leafNode.instanceTransforms.empty())
                        {
                            totalInstanceCount += leafNode.instanceTransforms.size();
                        }
                    }
                }
                ReserveWithDoubling(groupCache.sharedInstances, totalInstanceCount, &terrain.foliage.stats.vectorReallocations);
                for (const u32 leafNodeIndex : visibleLeafNodes)
                {
                    if (leafNodeIndex < tree.nodes.size())
                    {
                        const Scene::FoliageClusterNode& leafNode = tree.nodes[leafNodeIndex];
                        if (leafNode.leaf && !leafNode.instanceTransforms.empty())
                        {
                            for (const Mat4x4& localTransform : leafNode.instanceTransforms)
                            {
                                groupCache.sharedInstances.push_back(terrainTransform.worldMatrix * localTransform);
                            }
                        }
                    }
                }
                groupCache.instanceContentRevision = terrain.foliage.nextHismUploadRevision++;
            }
            else if (subMeshCount > 1u && !groupCache.sharedInstances.empty())
            {
                // Render-state change only; instance buffer identical. Track avoided copies.
                m_foliageDebugStats.duplicatedTransformCopiesAvoided +=
                    static_cast<u32>(groupCache.sharedInstances.size()) * (subMeshCount - 1u);
            }

            groupCache.groups.clear();
            ReserveWithDoubling(groupCache.groups, subMeshCount, &terrain.foliage.stats.vectorReallocations);

            for (u32 subMeshIndex = 0u; subMeshIndex < subMeshCount; ++subMeshIndex)
            {
                const HISMTypeResolvedState::SubMeshPrep& prep = resolvedState.subMeshes[subMeshIndex];
                if (prep.indexCount == 0u || groupCache.sharedInstances.empty())
                {
                    continue;
                }

                Scene::HISMRenderGroup group{};
                group.groupKey = BuildHismRenderStateHash(
                    foliageMeshKey,
                    prep.materialKey,
                    subMeshIndex,
                    prep.indexOffset,
                    prep.indexCount,
                    runtimeType.shader,
                    0u,
                    runtimeType.castShadows);
                group.batchKey = HashCombine(HashCombine(terrainRuntimeKey, static_cast<u64>(typeIndex + 1u)), group.groupKey);
                group.subMeshIndex = subMeshIndex;
                group.indexOffset = prep.indexOffset;
                group.indexCount = prep.indexCount;
                group.lod = 0u;
                group.castShadows = runtimeType.castShadows;
                group.grassRenderEnabled = (runtimeType.renderType == Scene::FoliageRenderType::Grass);
                // Upload revision tied to instance content only; stable across render-state-only changes.
                group.uploadRevision = groupCache.instanceContentRevision;
                // group.instances intentionally left empty; groupCache.sharedInstances is the authority.
                groupCache.groups.push_back(std::move(group));
            }

            groupCache.visibilityRevision = visibilityCache.visibilityRevision;
            groupCache.foliageRevision = terrain.foliage.foliageRevision;
            groupCache.terrainTransformHash = terrainTransformHash;
            groupCache.renderStateHash = resolvedState.renderStateHash;
            groupCache.dirty = false;
        }
        else
        {
            ++m_foliageDebugStats.renderGroupCacheHits;
        }

        for (const u32 leafNodeIndex : visibleLeafNodes)
        {
            if (leafNodeIndex >= tree.nodes.size())
            {
                continue;
            }

            Scene::FoliageClusterNode& leafNode = tree.nodes[leafNodeIndex];
            if (!leafNode.leaf || leafNode.instanceTransforms.empty())
            {
                continue;
            }

            const u32 leafInstanceCount = static_cast<u32>(leafNode.instanceTransforms.size());
            terrain.foliage.stats.visibleInstances += leafInstanceCount;
            terrain.foliage.stats.submittedInstances += leafInstanceCount;
            terrain.foliage.stats.hismSubmittedInstances += leafInstanceCount;
            if (runtimeType.castShadows)
            {
                terrain.foliage.stats.shadowCastingInstances += leafInstanceCount;
            }

            if (runtimeType.renderType == Scene::FoliageRenderType::Grass)
            {
                terrain.foliage.stats.visibleGrassInstances += leafInstanceCount;
                terrain.foliage.stats.grassSubmittedInstances += leafInstanceCount;
            }
            else
            {
                terrain.foliage.stats.treeSubmittedInstances += leafInstanceCount;
            }

            if (leafNode.dirty)
            {
                ZoneScopedN("HISMInstanceBufferUpload");
                const u64 uploadBytes = sizeof(Mat4x4) * static_cast<u64>(leafNode.instanceTransforms.size());
                leafNode.dirty = false;
                ++terrain.foliage.stats.instanceBufferUploads;
                ++terrain.foliage.stats.uploadedClusterBuffers;
                ++terrain.foliage.stats.uploadedInstanceBuffersThisFrame;
                terrain.foliage.stats.uploadBytes += uploadBytes;
                if (runtimeType.renderType == Scene::FoliageRenderType::Grass)
                {
                    ++terrain.foliage.stats.grassInstanceBufferUploads;
                    terrain.foliage.stats.grassUploadBytes += uploadBytes;
                }
            }
        }

        std::array<Asset::AssetID, VisibleFoliageHismSubmission::MaxGrassTextureParameters> grassTextureAssetIds{};
        for (u32 textureIndex = 0u;
             textureIndex < authoredType.grassTextureParameters.size()
                && textureIndex < VisibleFoliageHismSubmission::MaxGrassTextureParameters;
             ++textureIndex)
        {
            grassTextureAssetIds[textureIndex] = authoredType.grassTextureParameters[textureIndex].texture;
        }

        const u32 grassShaderAssetHigh = static_cast<u32>(runtimeType.shader.high & 0xFFFFFFFFull);
        const u32 grassShaderAssetLow  = static_cast<u32>(runtimeType.shader.low  & 0xFFFFFFFFull);

        for (const Scene::HISMRenderGroup& group : groupCache.groups)
        {
            if (group.subMeshIndex >= subMeshCount || groupCache.sharedInstances.empty())
            {
                continue;
            }

            const HISMTypeResolvedState::SubMeshPrep& prep = resolvedState.subMeshes[group.subMeshIndex];
            VisibleFoliageHismSubmission submission{};
            submission.batchKey           = group.batchKey;
            submission.uploadRevision     = group.uploadRevision;
            submission.meshKey            = foliageMeshKey;
            submission.vertexData         = foliageMeshView.vertexData;
            submission.indexData          = foliageMeshView.indexData;
            submission.vertexStride       = foliageMeshView.vertexStride;
            submission.indexElementSize   = foliageMeshView.indexElementSize;
            submission.indexOffset        = group.indexOffset;
            submission.indexCount         = group.indexCount;
            submission.material           = prep.resolvedMaterial;
            submission.materialKey        = prep.materialKey;
            submission.hasResolvedMaterial = prep.materialResolved;
            submission.transparent        = prep.transparent;
            submission.castShadows        = group.castShadows;
            submission.grassRenderEnabled = group.grassRenderEnabled;
            submission.grassShaderAssetHigh = grassShaderAssetHigh;
            submission.grassShaderAssetLow  = grassShaderAssetLow;
            submission.grassFloatCount = std::min(
                static_cast<u32>(authoredType.grassFloatParameters.size()),
                VisibleFoliageHismSubmission::MaxGrassFloatParameters);
            for (u32 floatIndex = 0u; floatIndex < submission.grassFloatCount; ++floatIndex)
            {
                submission.grassFloatValues[floatIndex] = authoredType.grassFloatParameters[floatIndex].value;
            }
            submission.grassVectorCount = std::min(
                static_cast<u32>(authoredType.grassVectorParameters.size()),
                VisibleFoliageHismSubmission::MaxGrassVectorParameters);
            for (u32 vectorIndex = 0u; vectorIndex < submission.grassVectorCount; ++vectorIndex)
            {
                const glm::vec4 value = authoredType.grassVectorParameters[vectorIndex].value;
                submission.grassVectorValues[vectorIndex] = Vec4(value.x, value.y, value.z, value.w);
            }
            submission.grassTextureCount = std::min(
                static_cast<u32>(authoredType.grassTextureParameters.size()),
                VisibleFoliageHismSubmission::MaxGrassTextureParameters);
            submission.grassTextureAssetIds = grassTextureAssetIds;
            // All submesh groups share one instance buffer; no per-group transform duplication.
            submission.instances = Span<const Mat4x4>(
                groupCache.sharedInstances.data(),
                groupCache.sharedInstances.size());

            m_visibleFoliageSubmissions.push_back(submission);
            ++terrain.foliage.stats.foliageDrawCalls;
            ++terrain.foliage.stats.foliageBatches;
            ++terrain.foliage.stats.submittedBatches;
            ++terrain.foliage.stats.hismDrawCalls;
            if (runtimeType.castShadows)
            {
                ++terrain.foliage.stats.foliageShadowDrawCalls;
            }
            if (submission.grassRenderEnabled)
            {
                ++terrain.foliage.stats.grassDrawCalls;
                ++terrain.foliage.stats.grassIndirectDrawCalls;
                ++terrain.foliage.stats.grassBatchesSubmitted;
                if (runtimeType.castShadows)
                {
                    ++terrain.foliage.stats.grassShadowDrawCalls;
                }
            }
        }

        const auto submitEnd = std::chrono::high_resolution_clock::now();
        submitCpuMs += std::chrono::duration<double, std::milli>(submitEnd - submitStart).count();
    }

    terrain.foliage.stats.cellCullCpuMs = static_cast<f32>(cullCpuMs);
    terrain.foliage.stats.hismCullCpuMs = static_cast<f32>(cullCpuMs);
    terrain.foliage.stats.hismSubmitCpuMs = static_cast<f32>(submitCpuMs);
    terrain.foliage.stats.submissionCpuMs = terrain.foliage.stats.hismSubmitCpuMs;
    terrain.foliage.stats.grassSubmissionCpuMs = terrain.foliage.stats.hismSubmitCpuMs;
    terrain.foliage.stats.foliageCpuTimeMs =
        terrain.foliage.stats.foliageUpdateCpuMs
        + terrain.foliage.stats.hismCullCpuMs
        + terrain.foliage.stats.hismSubmitCpuMs;
    terrain.foliage.stats.culledInstances =
        (terrain.foliage.stats.totalInstances > terrain.foliage.stats.visibleInstances)
        ? (terrain.foliage.stats.totalInstances - terrain.foliage.stats.visibleInstances)
        : 0u;

    m_foliageDebugStats.visibleInstances += terrain.foliage.stats.visibleInstances;
    m_foliageDebugStats.culledInstances += terrain.foliage.stats.culledInstances;
    m_foliageDebugStats.drawCalls += terrain.foliage.stats.foliageDrawCalls;
    m_foliageDebugStats.batches += terrain.foliage.stats.foliageBatches;
    m_foliageDebugStats.shadowCastingInstances += terrain.foliage.stats.shadowCastingInstances;
    m_foliageDebugStats.foliageShadowDrawCalls += terrain.foliage.stats.foliageShadowDrawCalls;
    m_foliageDebugStats.grassShadowDrawCalls += terrain.foliage.stats.grassShadowDrawCalls;
    m_foliageDebugStats.instanceBufferUploads += terrain.foliage.stats.instanceBufferUploads;
    m_foliageDebugStats.grassInstanceBufferUploads += terrain.foliage.stats.grassInstanceBufferUploads;
    m_foliageDebugStats.uploadBytes += terrain.foliage.stats.uploadBytes;
    m_foliageDebugStats.grassUploadBytes += terrain.foliage.stats.grassUploadBytes;
    m_foliageDebugStats.visibleLeafNodes += terrain.foliage.stats.visibleLeafNodes;
    m_foliageDebugStats.uploadedClusterBuffers += terrain.foliage.stats.uploadedClusterBuffers;
    m_foliageDebugStats.hismDrawCalls += terrain.foliage.stats.hismDrawCalls;
    m_foliageDebugStats.hismSubmittedInstances += terrain.foliage.stats.hismSubmittedInstances;
    m_foliageDebugStats.visibleClusters += terrain.foliage.stats.foliageVisibleClusters;
    m_foliageDebugStats.uploadedInstanceBuffersThisFrame += terrain.foliage.stats.uploadedInstanceBuffersThisFrame;
    m_foliageDebugStats.submittedBatches += terrain.foliage.stats.submittedBatches;
    m_foliageDebugStats.submittedInstances += terrain.foliage.stats.submittedInstances;
    m_foliageDebugStats.grassDrawCalls += terrain.foliage.stats.grassDrawCalls;
    m_foliageDebugStats.grassIndirectDrawCalls += terrain.foliage.stats.grassIndirectDrawCalls;
    m_foliageDebugStats.grassBatchesSubmitted += terrain.foliage.stats.grassBatchesSubmitted;
    m_foliageDebugStats.grassSubmittedInstances += terrain.foliage.stats.grassSubmittedInstances;
    m_foliageDebugStats.treeSubmittedInstances += terrain.foliage.stats.treeSubmittedInstances;
    m_foliageDebugStats.cellCullCpuMs += terrain.foliage.stats.cellCullCpuMs;
    m_foliageDebugStats.submissionCpuMs += terrain.foliage.stats.submissionCpuMs;
    m_foliageDebugStats.grassSubmissionCpuMs += terrain.foliage.stats.grassSubmissionCpuMs;
    m_foliageDebugStats.hismCullCpuMs += terrain.foliage.stats.hismCullCpuMs;
    m_foliageDebugStats.hismSubmitCpuMs += terrain.foliage.stats.hismSubmitCpuMs;
    m_foliageDebugStats.foliageCpuTimeMs += terrain.foliage.stats.foliageCpuTimeMs;

    // Procedural grass tile update
    if (hasCameraPosition)
    {
        float frustumPlanes[6][4] = {};
        if (hasCameraFrustum)
        {
            for (int p = 0; p < 6; ++p)
            {
                const auto& plane = cameraFrustum.planes[p];
                frustumPlanes[p][0] = plane.normal.x;
                frustumPlanes[p][1] = plane.normal.y;
                frustumPlanes[p][2] = plane.normal.z;
                frustumPlanes[p][3] = plane.distance;
            }
        }
        Scene::UpdateProceduralGrassTiles(
            terrain,
            ECS::Entity::Invalid(),
            m_ctx->jobSystem,
            terrainTransform.worldMatrix,
            cameraPosition,
            frustumPlanes,
            hasCameraFrustum);
    }
}

void MainLoop::BuildVisibleSceneMeshSubmissions(const Frustum& cameraFrustum,
                                                bool hasCameraFrustum,
                                                bool enableFrustumCulling,
                                                const Vec3& cameraPosition,
                                                bool hasCameraPosition)
{
    m_visibleMeshSubmissions.clear();
    m_visibleFoliageSubmissions.clear();
    m_foliageSubmissionsNeedSort = false;
    m_terrainDebugStats = {};
    m_foliageDebugStats = {};

    if (m_ctx == nullptr || m_ctx->registry == nullptr)
    {
        return;
    }

    ECS::Query<ECS::Write<Scene::MeshComponent>, ECS::Read<Scene::TransformComponent>> meshQuery(*m_ctx->registry);
    meshQuery.ForEachWithEntity(
        [this, &cameraFrustum, hasCameraFrustum, enableFrustumCulling, &cameraPosition, hasCameraPosition]
        (ECS::Entity entity, Scene::MeshComponent& mesh, const Scene::TransformComponent& transform)
        {
            if (!Scene::IsEntityActiveInHierarchy(entity, *m_ctx->registry) || !mesh.visible)
            {
                return;
            }

            Scene::TerrainComponent* terrain = m_ctx->registry->TryGetComponent<Scene::TerrainComponent>(entity);
            const bool isRealTerrain = terrain != nullptr
                && mesh.geometryType == Scene::MeshGeometryType::TerrainPatch
                && terrain->IsValid();
            if (isRealTerrain)
            {
                ZoneScopedN("Runtime/TerrainBuildSubmissions");
                u32 validChunkCount = 0u;
                const bool useChunkCap = m_terrainDebugOptions.enabled && m_terrainDebugOptions.maxSubmittedChunks > 0u;
                std::unordered_set<u64> terrainBatchKeys{};
                m_terrainDebugStats.totalChunks += static_cast<u32>(terrain->chunks.size());
                for (const Scene::TerrainChunk& chunk : terrain->chunks)
                {
                    bool chunkVisible = true;
                    const AABB chunkLocalBounds = chunk.bounds.IsValid()
                        ? chunk.bounds
                        : AABB(Vec3(0.0f, -terrain->maxHeight, 0.0f), Vec3(terrain->width, terrain->maxHeight, terrain->length));

                    if (hasCameraPosition && terrain->maxRenderDistance > 0.0f && chunkLocalBounds.IsValid())
                    {
                        const Vec3 chunkCenterWorld = transform.worldMatrix.TransformPoint(chunkLocalBounds.Center());
                        const Vec3 toCamera = chunkCenterWorld - cameraPosition;
                        const f32 maxRenderDistanceSq = terrain->maxRenderDistance * terrain->maxRenderDistance;
                        if (toCamera.LengthSquared() > maxRenderDistanceSq)
                        {
                            chunkVisible = false;
                        }
                    }

                    if (chunkVisible && chunkLocalBounds.IsValid())
                    {
                        chunkVisible = IsSubMeshVisibleInFrustum(
                            cameraFrustum,
                            hasCameraFrustum,
                            enableFrustumCulling,
                            chunkLocalBounds,
                            transform.worldMatrix);
                    }

                    if (!chunkVisible)
                    {
                        m_terrainDebugStats.culledChunks += 1u;
                        continue;
                    }

                    m_terrainDebugStats.visibleChunks += 1u;

                    if (useChunkCap && validChunkCount >= m_terrainDebugOptions.maxSubmittedChunks)
                    {
                        m_terrainDebugStats.culledChunks += 1u;
                        continue;
                    }

                    u32 resolvedLod = 0u;
                    const Asset::AssetHandleBase chunkRenderMesh = ResolveTerrainChunkRenderMeshWithOverride(
                        chunk,
                        m_terrainDebugOptions.enabled ? m_terrainDebugOptions.forceLod : -1,
                        &resolvedLod);
                    if (!chunkRenderMesh.IsValid())
                    {
                        continue;
                    }

                    MeshViewCacheEntry chunkMeshView{};
                    if (!TryGetCachedMeshView(chunkRenderMesh, chunkMeshView) || chunkMeshView.indexCount == 0)
                    {
                        continue;
                    }

                    u64 sharedIndexBufferKey = 0u;
                    const Asset::AssetHandleBase sharedIndexHandle =
                        ResolveTerrainChunkSharedIndexWithLod(chunk, resolvedLod);
                    if (sharedIndexHandle.IsValid())
                    {
                        MeshViewCacheEntry sharedIndexView{};
                        if (TryGetCachedMeshView(sharedIndexHandle, sharedIndexView)
                            && sharedIndexView.indexCount > 0u
                            && sharedIndexView.indexElementSize == chunkMeshView.indexElementSize
                            && sharedIndexView.vertexCount == chunkMeshView.vertexCount)
                        {
                            sharedIndexBufferKey = BuildMeshKey(sharedIndexHandle);
                            chunkMeshView.indexData = sharedIndexView.indexData;
                            chunkMeshView.indexCount = sharedIndexView.indexCount;
                            chunkMeshView.subMeshData = Span<const u8>{};
                            chunkMeshView.subMeshCount = 0u;
                            chunkMeshView.subMeshStride = 0u;
                        }
                    }

                    ++validChunkCount;
                    m_terrainDebugStats.submittedChunks += 1u;
                    m_terrainDebugStats.submittedDraws += (chunkMeshView.subMeshCount > 0u) ? chunkMeshView.subMeshCount : 1u;
                    m_terrainDebugStats.submittedTriangles += static_cast<u64>(chunkMeshView.indexCount / 3u);
                    m_terrainDebugStats.submittedVertices += static_cast<u64>(chunkMeshView.vertexCount);
                    if (resolvedLod < m_terrainDebugStats.lodDistribution.size())
                    {
                        m_terrainDebugStats.lodDistribution[resolvedLod] += 1u;
                    }

                    const u64 terrainMaterialKey = BuildStableAssetKey(terrain->material);
                    const u64 indexKey = (sharedIndexBufferKey != 0u)
                        ? sharedIndexBufferKey
                        : BuildMeshKey(chunkRenderMesh);
                    u64 terrainDescriptorKey = 0u;
                    if (!terrain->effectiveWeightmaps.empty() && terrain->effectiveWeightmaps[0].gpuTexture.IsValid())
                    {
                        terrainDescriptorKey = static_cast<u64>(terrain->effectiveWeightmaps[0].gpuTexture.index) + 1ull;
                    }
                    u64 terrainBatchKey = HashCombine(0xcbf29ce484222325ull, terrainMaterialKey);
                    terrainBatchKey = HashCombine(terrainBatchKey, terrainDescriptorKey);
                    terrainBatchKey = HashCombine(terrainBatchKey, indexKey);
                    terrainBatchKey = HashCombine(terrainBatchKey, static_cast<u64>(resolvedLod));
                    if (terrainBatchKeys.insert(terrainBatchKey).second)
                    {
                        m_terrainDebugStats.terrainBatches += 1u;
                    }

                    QueueMeshViewSubmissions(
                        entity,
                        mesh,
                        transform,
                        chunkRenderMesh,
                        chunkMeshView,
                        cameraFrustum,
                        hasCameraFrustum,
                        enableFrustumCulling,
                        Asset::AssetID::Invalid(),
                        terrain,
                        sharedIndexBufferKey,
                        resolvedLod);
                }
                if (validChunkCount > 0u)
                {
                    m_terrainDebugStats.pipelineBinds += 1u;
                    m_terrainDebugStats.materialBinds += 1u;
                    m_terrainDebugStats.descriptorBinds += 1u;
                    m_terrainDebugStats.indexBufferBinds += static_cast<u32>(terrainBatchKeys.size());
                    m_terrainDebugStats.vertexBufferBinds += validChunkCount;
                }
                TracyPlot("Runtime/Terrain/SubmittedChunks", static_cast<int64_t>(validChunkCount));
                TracyPlot(
                    "Runtime/Terrain/PendingChunks",
                    static_cast<int64_t>(terrain->pendingChunkRebuildCount));
                QueueTerrainFoliageSubmissions(
                    entity,
                    transform,
                    *terrain,
                    cameraFrustum,
                    hasCameraFrustum,
                    enableFrustumCulling,
                    cameraPosition,
                    hasCameraPosition);

                return;
            }

            Asset::AssetHandleBase handle = Asset::AssetHandleBase::Invalid();
            Asset::AssetID selectedMeshAssetId = Asset::AssetID::Invalid();

            if (mesh.meshAssetId.IsValid())
            {
                if (m_ctx->assetDatabase == nullptr)
                {
                    return;
                }

                const Asset::AssetDescriptor* descriptor = m_ctx->assetDatabase->FindByID(mesh.meshAssetId);
                if (descriptor == nullptr)
                {
                    return;
                }

                const std::vector<Asset::MeshLOD> meshLods = BuildEffectiveMeshLods(*descriptor);
                if (meshLods.empty())
                {
                    return;
                }

                std::vector<float> lodDistances{};
                lodDistances.reserve(meshLods.size());
                for (const Asset::MeshLOD& lod : meshLods)
                {
                    lodDistances.push_back(std::max(lod.distance, 0.0f));
                }

                const u32 maxLod = static_cast<u32>(meshLods.size() - 1u);
                const u32 currentLod = std::min(mesh.currentLOD, maxLod);
                u32 selectedLod = currentLod;

                if (mesh.previewLOD >= 0)
                {
                    selectedLod = std::min(static_cast<u32>(mesh.previewLOD), maxLod);
                }
                else if (!mesh.enableLOD || !hasCameraPosition)
                {
                    selectedLod = 0u;
                }
                else
                {
                    const Vec3 meshCenter = transform.worldMatrix.TransformPoint(Vec3::Zero());
                    const f32 distance = glm::length(cameraPosition - meshCenter);
                    selectedLod = Scene::SelectLODByDistance(
                        lodDistances,
                        distance,
                        currentLod,
                        mesh.lodHysteresis);
                }

                bool resolved = false;
                for (i32 lodIndex = static_cast<i32>(selectedLod); lodIndex >= 0; --lodIndex)
                {
                    const Asset::AssetID candidateAsset = meshLods[static_cast<usize>(lodIndex)].mesh;
                    if (!candidateAsset.IsValid())
                    {
                        continue;
                    }

                    if (TryResolveRuntimeMeshHandle(candidateAsset, handle))
                    {
                        mesh.currentLOD = static_cast<u32>(lodIndex);
                        selectedMeshAssetId = candidateAsset;
                        resolved = true;
                        break;
                    }
                }

                if (!resolved)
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

                const u32 primitiveIndex = static_cast<u32>(mesh.geometryType);
                if (primitiveIndex >= 6)
                {
                    return;
                }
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
                enableFrustumCulling,
                selectedMeshAssetId);

            if (terrain != nullptr && !terrain->foliage.instances.empty())
            {
                QueueTerrainFoliageSubmissions(
                    entity,
                    transform,
                    *terrain,
                    cameraFrustum,
                    hasCameraFrustum,
                    enableFrustumCulling,
                    cameraPosition,
                    hasCameraPosition);
            }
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
        submission.albedoTextureIndex = ResolveMaterialAlbedoFallbackTextureIndex(submission.material);
        submission.emissiveTextureIndex = Genesis::kInvalidIndex;
        submission.grassTextureIndices.fill(Genesis::kInvalidIndex);

        if (!hasCurrentMesh || currentMeshKey != submission.meshKey)
        {
            Render::BindlessMeshResidentDesc meshDesc{};
            meshDesc.meshKey = submission.meshKey;
            meshDesc.vertexData = submission.vertexData;
            meshDesc.indexData = submission.indexData;
            meshDesc.vertexStride = submission.vertexStride;
            meshDesc.indexElementSize = submission.indexElementSize;
            meshDesc.sharedIndexBufferKey = submission.sharedIndexBufferKey;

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
            ResolveMaterialAlbedoFallbackTextureIndex(submission.material),
            submission.albedoTextureIndex);
        prepareTextureSlot(
            submission.material.emissiveTextureAssetId,
            Genesis::kInvalidIndex,
            submission.emissiveTextureIndex);

        for (u32 textureIndex = 0u;
             textureIndex < submission.grassTextureCount
                && textureIndex < Render::BindlessMeshDrawDesc::kMaxGrassTextureParameters;
             ++textureIndex)
        {
            prepareTextureSlot(
                submission.grassTextureAssetIds[textureIndex],
                Genesis::kInvalidIndex,
                submission.grassTextureIndices[textureIndex]);
        }
    }
}

#if 0
void MainLoop::PrepareVisibleFoliageSubmissions(Render::Renderer& renderer)
{
    {
        ZoneScopedN("Grass sorting");
        u32 grassSubmissionCount = 0u;
        bool requiresSort = false;
        for (const VisibleMeshSubmission& submission : m_visibleFoliageSubmissions)
        {
            if (submission.grassRenderEnabled)
            {
                ++grassSubmissionCount;
            }

            if (submission.transparent || submission.enableSkinning || !submission.grassRenderEnabled)
            {
                requiresSort = true;
            }
        }

        if (requiresSort)
        {
            std::stable_sort(
                m_visibleFoliageSubmissions.begin(),
                m_visibleFoliageSubmissions.end(),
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
            m_foliageDebugStats.grassSortingCount += grassSubmissionCount;
        }
    }

    std::unordered_map<u64, u32> preparedTextureSlots{};
    preparedTextureSlots.reserve(m_visibleFoliageSubmissions.size() * 2u);

    u64 currentMeshKey = 0;
    bool hasCurrentMesh = false;
    bool currentMeshResident = false;
    for (VisibleMeshSubmission& submission : m_visibleFoliageSubmissions)
    {
        submission.meshResident = false;
        submission.albedoTextureIndex = ResolveMaterialAlbedoFallbackTextureIndex(submission.material);
        submission.emissiveTextureIndex = Genesis::kInvalidIndex;
        submission.grassTextureIndices.fill(Genesis::kInvalidIndex);

        if (!hasCurrentMesh || currentMeshKey != submission.meshKey)
        {
            Render::BindlessMeshResidentDesc meshDesc{};
            meshDesc.meshKey = submission.meshKey;
            meshDesc.vertexData = submission.vertexData;
            meshDesc.indexData = submission.indexData;
            meshDesc.vertexStride = submission.vertexStride;
            meshDesc.indexElementSize = submission.indexElementSize;
            meshDesc.sharedIndexBufferKey = submission.sharedIndexBufferKey;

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
            ResolveMaterialAlbedoFallbackTextureIndex(submission.material),
            submission.albedoTextureIndex);
        prepareTextureSlot(
            submission.material.emissiveTextureAssetId,
            Genesis::kInvalidIndex,
            submission.emissiveTextureIndex);

        for (u32 textureIndex = 0u;
             textureIndex < submission.grassTextureCount
                && textureIndex < Render::BindlessMeshDrawDesc::kMaxGrassTextureParameters;
             ++textureIndex)
        {
            prepareTextureSlot(
                submission.grassTextureAssetIds[textureIndex],
                Genesis::kInvalidIndex,
                submission.grassTextureIndices[textureIndex]);
        }
    }
}
#endif

void MainLoop::PrepareVisibleFoliageSubmissions(Render::Renderer& renderer)
{
    ZoneScopedN("HISMVisibleLeafCollect");

    if (m_foliageSubmissionsNeedSort && m_visibleFoliageSubmissions.size() > 1u)
    {
        ++m_foliageDebugStats.prepareFoliageSubmissionCacheMisses;
        std::stable_sort(
            m_visibleFoliageSubmissions.begin(),
            m_visibleFoliageSubmissions.end(),
            [](const VisibleFoliageHismSubmission& lhs, const VisibleFoliageHismSubmission& rhs)
            {
                if (lhs.transparent != rhs.transparent)
                {
                    return !lhs.transparent;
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
    }
    else
    {
        ++m_foliageDebugStats.prepareFoliageSubmissionCacheHits;
    }

    std::unordered_map<u64, u32> preparedTextureSlots{};
    preparedTextureSlots.reserve(m_visibleFoliageSubmissions.size() * 2u);

    u64 currentMeshKey = 0u;
    bool hasCurrentMesh = false;
    bool currentMeshResident = false;
    for (VisibleFoliageHismSubmission& submission : m_visibleFoliageSubmissions)
    {
        submission.meshResident = false;
        submission.albedoTextureIndex = ResolveMaterialAlbedoFallbackTextureIndex(submission.material);
        submission.emissiveTextureIndex = Genesis::kInvalidIndex;
        submission.grassTextureIndices.fill(Genesis::kInvalidIndex);

        if (!hasCurrentMesh || currentMeshKey != submission.meshKey)
        {
            Render::BindlessMeshResidentDesc meshDesc{};
            meshDesc.meshKey = submission.meshKey;
            meshDesc.vertexData = submission.vertexData;
            meshDesc.indexData = submission.indexData;
            meshDesc.vertexStride = submission.vertexStride;
            meshDesc.indexElementSize = submission.indexElementSize;
            meshDesc.sharedIndexBufferKey = submission.sharedIndexBufferKey;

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

            u32 resolvedTextureIndex = 0u;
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
            ResolveMaterialAlbedoFallbackTextureIndex(submission.material),
            submission.albedoTextureIndex);
        prepareTextureSlot(
            submission.material.emissiveTextureAssetId,
            Genesis::kInvalidIndex,
            submission.emissiveTextureIndex);

        for (u32 textureIndex = 0u;
             textureIndex < submission.grassTextureCount
                && textureIndex < Render::BindlessMeshDrawDesc::kMaxGrassTextureParameters;
             ++textureIndex)
        {
            prepareTextureSlot(
                submission.grassTextureAssetIds[textureIndex],
                Genesis::kInvalidIndex,
                submission.grassTextureIndices[textureIndex]);
        }
    }
}

void MainLoop::FlushVisibleSceneMeshSubmissions(Render::Renderer& renderer)
{
    std::unordered_map<Scene::TerrainComponent*, Render::BindlessMeshDrawDesc> terrainPreparedDrawCache{};
    terrainPreparedDrawCache.reserve(8u);

    auto applyTerrainPreparedFields = [](Render::BindlessMeshDrawDesc& ioDraw,
                                         const Render::BindlessMeshDrawDesc& prepared)
    {
        ioDraw.textureIndex = prepared.textureIndex;
        ioDraw.baseColor = prepared.baseColor;
        ioDraw.materialType = prepared.materialType;
        ioDraw.roughness = prepared.roughness;
        ioDraw.specular = prepared.specular;
        ioDraw.metallic = prepared.metallic;
        ioDraw.twoSided = prepared.twoSided;
        ioDraw.terrainPaintLayerCount = prepared.terrainPaintLayerCount;
        ioDraw.terrainSplatMapCount = prepared.terrainSplatMapCount;
        std::memcpy(ioDraw.terrainSplatTextureIndices, prepared.terrainSplatTextureIndices, sizeof(ioDraw.terrainSplatTextureIndices));
        std::memcpy(ioDraw.terrainLayerAlbedoTextureIndices, prepared.terrainLayerAlbedoTextureIndices, sizeof(ioDraw.terrainLayerAlbedoTextureIndices));
        std::memcpy(ioDraw.terrainLayerNormalTextureIndices, prepared.terrainLayerNormalTextureIndices, sizeof(ioDraw.terrainLayerNormalTextureIndices));
        std::memcpy(ioDraw.terrainLayerOrmTextureIndices, prepared.terrainLayerOrmTextureIndices, sizeof(ioDraw.terrainLayerOrmTextureIndices));
        std::memcpy(ioDraw.terrainLayerBaseColors, prepared.terrainLayerBaseColors, sizeof(ioDraw.terrainLayerBaseColors));
        std::memcpy(ioDraw.terrainLayerTiling, prepared.terrainLayerTiling, sizeof(ioDraw.terrainLayerTiling));
    };

    for (const VisibleMeshSubmission& submission : m_visibleMeshSubmissions)
    {
        if (!submission.meshResident)
        {
            continue;
        }
        if (submission.isFoliage)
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
        draw.sharedIndexBufferKey = submission.sharedIndexBufferKey;
        draw.model = submission.model;
        draw.castShadows = submission.castShadows;
        draw.isFoliage = submission.isFoliage;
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

        draw.grassRenderEnabled = submission.grassRenderEnabled;
        draw.grassShaderAssetHigh = submission.grassShaderAssetHigh;
        draw.grassShaderAssetLow = submission.grassShaderAssetLow;
        draw.grassFloatCount = submission.grassFloatCount;
        std::memcpy(
            draw.grassFloatValues,
            submission.grassFloatValues.data(),
            sizeof(draw.grassFloatValues));
        draw.grassVectorCount = submission.grassVectorCount;
        for (u32 i = 0u; i < Render::BindlessMeshDrawDesc::kMaxGrassVectorParameters; ++i)
        {
            draw.grassVectorValues[i] = submission.grassVectorValues[i];
        }
        draw.grassTextureCount = submission.grassTextureCount;
        std::memcpy(
            draw.grassTextureIndices,
            submission.grassTextureIndices.data(),
            sizeof(draw.grassTextureIndices));

        if (submission.useTerrainDrawPath && submission.terrain != nullptr)
        {
            auto preparedIt = terrainPreparedDrawCache.find(submission.terrain);
            if (preparedIt == terrainPreparedDrawCache.end())
            {
                Render::BindlessMeshDrawDesc prepared = draw;
                UploadTerrainWeightmapsIfDirty(*submission.terrain);
                PrepareTerrainPaintDrawData(
                    *submission.terrain,
                    m_materialResolver,
                    renderer,
                    prepared,
                    m_terrainDebugOptions.enabled && m_terrainDebugOptions.disableLayerBlending);
                if (m_terrainDebugOptions.enabled && m_terrainDebugOptions.forceFlatShader)
                {
                    prepared.materialType = Render::BindlessMeshDrawDesc::MaterialType::Unlit;
                    prepared.textureIndex = 0u;
                    prepared.baseColor = Vec4(0.58f, 0.58f, 0.58f, 1.0f);
                }
                preparedIt = terrainPreparedDrawCache.emplace(submission.terrain, prepared).first;
            }

            applyTerrainPreparedFields(draw, preparedIt->second);
            renderer.SubmitBindlessTerrainDraw(draw);
            continue;
        }

        renderer.SubmitBindlessMeshDraw(draw);
    }

    m_visibleMeshSubmissions.clear();
}

#if 0
void MainLoop::RenderVisibleFoliage(Render::Renderer& renderer)
{
    ZoneScopedN("Renderer foliage submission");

    auto canBatchGrassDraws = [](const Render::BindlessMeshDrawDesc& lhs,
                                 const Render::BindlessMeshDrawDesc& rhs) -> bool
    {
        return lhs.meshKey == rhs.meshKey
            && lhs.sharedIndexBufferKey == rhs.sharedIndexBufferKey
            && lhs.vertexStride == rhs.vertexStride
            && lhs.indexElementSize == rhs.indexElementSize
            && lhs.indexOffset == rhs.indexOffset
            && lhs.indexCount == rhs.indexCount
            && lhs.textureIndex == rhs.textureIndex
            && lhs.materialType == rhs.materialType
            && lhs.roughness == rhs.roughness
            && lhs.specular == rhs.specular
            && lhs.metallic == rhs.metallic
            && lhs.twoSided == rhs.twoSided
            && lhs.alphaType == rhs.alphaType
            && lhs.alphaCutoff == rhs.alphaCutoff
            && lhs.uvType == rhs.uvType
            && lhs.uvTiling == rhs.uvTiling
            && lhs.uvOffset == rhs.uvOffset
            && lhs.uvScrollSpeed == rhs.uvScrollSpeed
            && lhs.uvRotationSpeed == rhs.uvRotationSpeed
            && lhs.emissiveColor == rhs.emissiveColor
            && lhs.emissiveIntensity == rhs.emissiveIntensity
            && lhs.emissiveTextureIndex == rhs.emissiveTextureIndex
            && lhs.windEnabled == rhs.windEnabled
            && lhs.windDistributionType == rhs.windDistributionType
            && lhs.windAmplitude == rhs.windAmplitude
            && lhs.windFrequency == rhs.windFrequency
            && lhs.windStiffness == rhs.windStiffness
            && lhs.windGustStrength == rhs.windGustStrength
            && lhs.grassRenderEnabled == rhs.grassRenderEnabled
            && lhs.grassShaderAssetHigh == rhs.grassShaderAssetHigh
            && lhs.grassShaderAssetLow == rhs.grassShaderAssetLow
            && lhs.grassFloatCount == rhs.grassFloatCount
            && lhs.grassVectorCount == rhs.grassVectorCount
            && lhs.grassTextureCount == rhs.grassTextureCount
            && lhs.castShadows == rhs.castShadows
            && std::memcmp(lhs.grassFloatValues, rhs.grassFloatValues, sizeof(lhs.grassFloatValues)) == 0
            && std::memcmp(lhs.grassVectorValues, rhs.grassVectorValues, sizeof(lhs.grassVectorValues)) == 0
            && std::memcmp(lhs.grassTextureIndices, rhs.grassTextureIndices, sizeof(lhs.grassTextureIndices)) == 0;
    };

    auto submitGrassBatch = [&renderer](const std::vector<Render::BindlessMeshDrawDesc>& draws)
    {
        if (draws.empty())
        {
            return;
        }

        const Render::BindlessMeshDrawDesc& first = draws.front();
        Render::GrassRenderBatchDesc batch{};
        batch.meshKey = first.meshKey;
        batch.vertexData = first.vertexData;
        batch.indexData = first.indexData;
        batch.vertexStride = first.vertexStride;
        batch.indexElementSize = first.indexElementSize;
        batch.sharedIndexBufferKey = first.sharedIndexBufferKey;
        batch.textureIndex = first.textureIndex;
        batch.baseColor = first.baseColor;
        batch.materialType = first.materialType;
        batch.roughness = first.roughness;
        batch.specular = first.specular;
        batch.metallic = first.metallic;
        batch.twoSided = first.twoSided;
        batch.alphaType = first.alphaType;
        batch.alphaCutoff = first.alphaCutoff;
        batch.uvType = first.uvType;
        batch.uvTiling = first.uvTiling;
        batch.uvOffset = first.uvOffset;
        batch.uvScrollSpeed = first.uvScrollSpeed;
        batch.uvRotationSpeed = first.uvRotationSpeed;
        batch.emissiveColor = first.emissiveColor;
        batch.emissiveIntensity = first.emissiveIntensity;
        batch.emissiveTextureIndex = first.emissiveTextureIndex;
        batch.windEnabled = first.windEnabled;
        batch.windDistributionType = first.windDistributionType;
        batch.windAmplitude = first.windAmplitude;
        batch.windFrequency = first.windFrequency;
        batch.windStiffness = first.windStiffness;
        batch.windGustStrength = first.windGustStrength;
        batch.grassShaderAssetHigh = first.grassShaderAssetHigh;
        batch.grassShaderAssetLow = first.grassShaderAssetLow;
        batch.grassFloatCount = first.grassFloatCount;
        std::memcpy(batch.grassFloatValues, first.grassFloatValues, sizeof(batch.grassFloatValues));
        batch.grassVectorCount = first.grassVectorCount;
        std::memcpy(batch.grassVectorValues, first.grassVectorValues, sizeof(batch.grassVectorValues));
        batch.grassTextureCount = first.grassTextureCount;
        std::memcpy(batch.grassTextureIndices, first.grassTextureIndices, sizeof(batch.grassTextureIndices));
        batch.indexCount = first.indexCount;
        batch.firstIndex = first.indexOffset;
        batch.vertexOffset = 0;
        batch.castShadows = first.castShadows;
        std::vector<Mat4x4> batchInstances{};
        batchInstances.reserve(draws.size());
        for (const Render::BindlessMeshDrawDesc& draw : draws)
        {
            batchInstances.push_back(draw.model);
        }
        batch.instances = Span<const Mat4x4>(batchInstances.data(), batchInstances.size());
        renderer.SubmitGrassBatch(batch);
    };

    std::vector<Render::BindlessMeshDrawDesc> pendingGrassDraws{};
    pendingGrassDraws.reserve(256);

    for (const VisibleMeshSubmission& submission : m_visibleFoliageSubmissions)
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
        draw.sharedIndexBufferKey = submission.sharedIndexBufferKey;
        draw.model = submission.model;
        draw.castShadows = submission.castShadows;
        draw.isFoliage = true;
        draw.textureIndex = 0;
        draw.baseColor = Vec4::One();

        ApplyPreparedMaterialToDraw(submission, draw);

        draw.grassRenderEnabled = submission.grassRenderEnabled;
        draw.grassShaderAssetHigh = submission.grassShaderAssetHigh;
        draw.grassShaderAssetLow = submission.grassShaderAssetLow;
        draw.grassFloatCount = submission.grassFloatCount;
        std::memcpy(
            draw.grassFloatValues,
            submission.grassFloatValues.data(),
            sizeof(draw.grassFloatValues));
        draw.grassVectorCount = submission.grassVectorCount;
        for (u32 i = 0u; i < Render::BindlessMeshDrawDesc::kMaxGrassVectorParameters; ++i)
        {
            draw.grassVectorValues[i] = submission.grassVectorValues[i];
        }
        draw.grassTextureCount = submission.grassTextureCount;
        std::memcpy(
            draw.grassTextureIndices,
            submission.grassTextureIndices.data(),
            sizeof(draw.grassTextureIndices));

        if (submission.grassRenderEnabled)
        {
            if (!pendingGrassDraws.empty() && !canBatchGrassDraws(pendingGrassDraws.back(), draw))
            {
                submitGrassBatch(pendingGrassDraws);
                pendingGrassDraws.clear();
            }
            pendingGrassDraws.push_back(draw);
        }
        else
        {
            if (!pendingGrassDraws.empty())
            {
                submitGrassBatch(pendingGrassDraws);
                pendingGrassDraws.clear();
            }
            renderer.SubmitBindlessFoliageDraw(draw);
        }
    }

    if (!pendingGrassDraws.empty())
    {
        submitGrassBatch(pendingGrassDraws);
    }

    m_visibleFoliageSubmissions.clear();
}
#endif

void MainLoop::RenderVisibleFoliage(Render::Renderer& renderer)
{
    ZoneScopedN("HISMRenderSubmit");

    for (const VisibleFoliageHismSubmission& submission : m_visibleFoliageSubmissions)
    {
        if (!submission.meshResident)
        {
            continue;
        }

        Render::FoliageHismDrawDesc draw{};
        draw.batchKey = submission.batchKey;
        draw.uploadRevision = submission.uploadRevision;
        draw.meshKey = submission.meshKey;
        draw.vertexData = submission.vertexData;
        draw.indexData = submission.indexData;
        draw.vertexStride = submission.vertexStride;
        draw.indexElementSize = submission.indexElementSize;
        draw.sharedIndexBufferKey = submission.sharedIndexBufferKey;
        draw.indexCount = submission.indexCount;
        draw.firstIndex = submission.indexOffset;
        draw.castShadows = submission.castShadows;
        draw.instances = submission.instances;

        draw.textureIndex = 0u;
        draw.baseColor = Vec4::One();
        draw.materialType = Render::BindlessMeshDrawDesc::MaterialType::Lit;
        draw.alphaType = Render::BindlessMeshDrawDesc::AlphaType::Opaque;

        if (submission.hasResolvedMaterial)
        {
            draw.textureIndex = submission.albedoTextureIndex;
            draw.baseColor = submission.material.baseColor;
            draw.materialType = static_cast<Render::BindlessMeshDrawDesc::MaterialType>(submission.material.materialType);
            draw.roughness = submission.material.roughness;
            draw.specular = submission.material.specular;
            draw.metallic = submission.material.metallic;
            draw.twoSided = submission.material.twoSided;
            draw.alphaType = static_cast<Render::BindlessMeshDrawDesc::AlphaType>(submission.material.alphaType);
            draw.alphaCutoff = submission.material.alphaCutoff;
            draw.uvType = static_cast<Render::BindlessMeshDrawDesc::UVType>(submission.material.uvType);
            draw.uvTiling = submission.material.uvTiling;
            draw.uvOffset = submission.material.uvOffset;
            draw.uvScrollSpeed = submission.material.uvScrollSpeed;
            draw.uvRotationSpeed = submission.material.uvRotationSpeed;
            draw.emissiveColor = submission.material.emissiveColor;
            draw.emissiveIntensity = submission.material.emissiveIntensity;
            draw.emissiveTextureIndex = submission.emissiveTextureIndex;
            draw.windEnabled = submission.material.windEnabled;
            draw.windDistributionType = static_cast<Render::BindlessMeshDrawDesc::WindDistributionType>(submission.material.windDistributionType);
            draw.windAmplitude = submission.material.windAmplitude;
            draw.windFrequency = submission.material.windFrequency;
            draw.windStiffness = submission.material.windStiffness;
            draw.windGustStrength = submission.material.windGustStrength;
            draw.foliageGradientEnabled = submission.material.foliageGradientEnabled;
            draw.foliageRootColor = submission.material.foliageRootColor;
            draw.foliageTipColor = submission.material.foliageTipColor;
            draw.foliageGradientStrength = submission.material.foliageGradientStrength;
            draw.foliageAlbedoInfluence = submission.material.foliageAlbedoInfluence;
        }

        draw.grassRenderEnabled = submission.grassRenderEnabled;
        draw.grassShaderAssetHigh = submission.grassShaderAssetHigh;
        draw.grassShaderAssetLow = submission.grassShaderAssetLow;
        draw.grassFloatCount = submission.grassFloatCount;
        std::memcpy(draw.grassFloatValues, submission.grassFloatValues.data(), sizeof(draw.grassFloatValues));
        draw.grassVectorCount = submission.grassVectorCount;
        for (u32 i = 0u; i < Render::BindlessMeshDrawDesc::kMaxGrassVectorParameters; ++i)
        {
            draw.grassVectorValues[i] = submission.grassVectorValues[i];
        }
        draw.grassTextureCount = submission.grassTextureCount;
        std::memcpy(draw.grassTextureIndices, submission.grassTextureIndices.data(), sizeof(draw.grassTextureIndices));

        renderer.SubmitFoliageHismDraw(draw);
    }

    m_visibleFoliageSubmissions.clear();
}

void MainLoop::RenderProceduralGrass(Render::Renderer& renderer,
                                       Scene::TerrainComponent& terrain,
                                       const Mat4x4& terrainWorldMatrix)
{
    ZoneScopedN("ProceduralGrassRender");

    auto& foliage = terrain.foliage;
    const auto startTime = std::chrono::high_resolution_clock::now();

    u32 submittedInstances = 0;
    u32 instanceBufferUploads = 0;
    u32 drawCalls = 0;
    u32 instancedDrawCalls = 0;
    u32 renderGroups = 0;
    u64 uploadedBytes = 0ull;
    const u64 terrainTransformHash = BuildMatrixHash(terrainWorldMatrix);
    const bool useGpuGeneration = foliage.grassGenerationMode == Scene::GrassGenerationMode::GPUCompute;

    auto uploadHeightTextureIfNeeded = [&]()
    {
        if (terrain.heightResolution == 0u || terrain.heightData.empty())
        {
            return;
        }

        if (terrain.heightmapGpuTextureRevision == foliage.terrainHeightRevision
            && terrain.heightmapGpuTexture.IsValid())
        {
            return;
        }

        const u32 res = terrain.heightResolution;
        const usize texelCount = static_cast<usize>(res) * static_cast<usize>(res);
        if (terrain.heightData.size() < texelCount)
        {
            return;
        }

        std::vector<i16> pixels(texelCount, 0);
        for (usize texelIndex = 0u; texelIndex < texelCount; ++texelIndex)
        {
            const f32 signedHeight = std::clamp(terrain.heightData[texelIndex], -1.0f, 1.0f);
            i32 encoded = static_cast<i32>(std::round(signedHeight * 32767.0f));
            if (signedHeight <= -1.0f)
            {
                encoded = -32768;
            }
            pixels[texelIndex] = static_cast<i16>(std::clamp(encoded, -32768, 32767));
        }

        bool uploaded = false;
        if (!terrain.heightmapGpuTexture.IsValid())
        {
            u32 textureIndex = 0u;
            uploaded = renderer.RegisterRuntimeTextureR16Snorm(
                Span<const i16>(pixels.data(), pixels.size()),
                res,
                res,
                textureIndex);
            if (uploaded)
            {
                terrain.heightmapGpuTexture = Asset::AssetHandleBase{ textureIndex, 1u };
            }
        }
        else
        {
            uploaded = renderer.UpdateRuntimeTextureR16Snorm(
                terrain.heightmapGpuTexture.index,
                Span<const i16>(pixels.data(), pixels.size()),
                res,
                res);
        }

        if (uploaded)
        {
            terrain.heightmapGpuTextureRevision = foliage.terrainHeightRevision;
        }
    };

    auto uploadMaskTextureIfNeeded = [&](Scene::FoliageType& foliageType,
                                         bool uploadInclusionMask,
                                         Scene::ProceduralGrassGpuTypeState& gpuTypeState)
    {
        std::vector<float>& densityMap = uploadInclusionMask
            ? foliageType.proceduralInclusionMask
            : foliageType.proceduralExclusionMask;
        if (densityMap.empty())
        {
            return;
        }

        Asset::AssetHandleBase& maskTexture = uploadInclusionMask
            ? gpuTypeState.inclusionMaskTexture
            : gpuTypeState.exclusionMaskTexture;
        u64& maskTextureRevision = uploadInclusionMask
            ? gpuTypeState.inclusionMaskTextureRevision
            : gpuTypeState.exclusionMaskTextureRevision;
        const u64 targetRevision = uploadInclusionMask
            ? foliage.grassInclusionMaskRevision
            : foliage.grassExclusionMaskRevision;
        bool& maskDirty = uploadInclusionMask
            ? foliageType.proceduralInclusionMaskDirty
            : foliageType.proceduralExclusionMaskDirty;
        if (maskTexture.IsValid()
            && maskTextureRevision == targetRevision
            && !maskDirty)
        {
            return;
        }

        const u32 res = std::max(foliageType.proceduralDensityMapResolution, 1u);
        const usize texelCount = static_cast<usize>(res) * static_cast<usize>(res);
        if (densityMap.size() < texelCount)
        {
            return;
        }

        std::vector<u8> pixels(texelCount * 4u, 0u);
        for (usize texelIndex = 0u; texelIndex < texelCount; ++texelIndex)
        {
            const u8 encoded = static_cast<u8>(std::clamp(densityMap[texelIndex] * 255.0f, 0.0f, 255.0f));
            pixels[texelIndex * 4u + 0u] = encoded;
            pixels[texelIndex * 4u + 1u] = encoded;
            pixels[texelIndex * 4u + 2u] = encoded;
            pixels[texelIndex * 4u + 3u] = 255u;
        }

        bool uploaded = false;
        if (!maskTexture.IsValid())
        {
            u32 textureIndex = 0u;
            uploaded = renderer.RegisterRuntimeTextureRgba8(
                Span<const u8>(pixels.data(), pixels.size()),
                res,
                res,
                textureIndex,
                false);
            if (uploaded)
            {
                maskTexture = Asset::AssetHandleBase{ textureIndex, 1u };
            }
        }
        else
        {
            uploaded = renderer.UpdateRuntimeTextureRgba8(
                maskTexture.index,
                Span<const u8>(pixels.data(), pixels.size()),
                res,
                res);
        }

        if (uploaded)
        {
            maskTextureRevision = targetRevision;
            maskDirty = false;
        }
    };

    if (useGpuGeneration)
    {
        uploadHeightTextureIfNeeded();

        for (u32 typeIdx = 0; typeIdx < foliage.foliageTypes.size(); ++typeIdx)
        {
            auto& foliageType = foliage.foliageTypes[typeIdx];
            Scene::FoliageType normalizedType = foliageType;
            Scene::ApplyFoliageTypeDefaults(normalizedType);
            if (normalizedType.proceduralBaseDensity <= 0.0f)
            {
                normalizedType.proceduralBaseDensity = 0.5f;
            }
            normalizedType.proceduralCandidatesPerAxis = std::clamp(normalizedType.proceduralCandidatesPerAxis, 1u, 64u);
            normalizedType.proceduralJitterStrength = std::clamp(normalizedType.proceduralJitterStrength, 0.0f, 1.0f);
            normalizedType.proceduralCellSize = std::max(normalizedType.proceduralCellSize, 0.1f);
            normalizedType.proceduralCullDistance = std::max(normalizedType.proceduralCullDistance, 0.0f);
            normalizedType.proceduralPatchScale = std::max(normalizedType.proceduralPatchScale, 0.0001f);
            normalizedType.proceduralPatchThreshold = std::clamp(normalizedType.proceduralPatchThreshold, 0.0f, 1.0f);
            if (!Scene::IsProceduralGrassRenderType(normalizedType.renderType) || !normalizedType.enabled)
            {
                continue;
            }

            auto gpuTypeIt = foliage.proceduralGpuTypes.find(typeIdx);
            if (gpuTypeIt == foliage.proceduralGpuTypes.end())
            {
                continue;
            }

            Scene::ProceduralGrassGpuTypeState& gpuTypeState = gpuTypeIt->second;
            if (gpuTypeState.dispatchChunks.empty())
            {
                continue;
            }

            uploadMaskTextureIfNeeded(foliageType, true, gpuTypeState);
            uploadMaskTextureIfNeeded(foliageType, false, gpuTypeState);

            std::array<u32, Render::BindlessMeshDrawDesc::kMaxGrassTextureParameters> grassTextureIndices = {};
            for (u32 textureIndex = 0u;
                 textureIndex < foliageType.grassTextureParameters.size()
                    && textureIndex < Render::BindlessMeshDrawDesc::kMaxGrassTextureParameters;
                 ++textureIndex)
            {
                const Asset::AssetID textureAssetId = normalizedType.grassTextureParameters[textureIndex].texture;
                u32 resolvedTextureIndex = Genesis::kInvalidIndex;
                if (textureAssetId.IsValid())
                {
                    static_cast<void>(m_materialResolver.TryResolveTextureIndex(
                        textureAssetId,
                        renderer,
                        resolvedTextureIndex));
                }
                grassTextureIndices[textureIndex] = resolvedTextureIndex;
            }

            auto resolveLodMeshAsset = [&](u32 lodIndex) -> Asset::AssetID
            {
                if (lodIndex < static_cast<u32>(normalizedType.lodLevels.size()))
                {
                    const Scene::ProceduralGrassLODLevel& lod = normalizedType.lodLevels[lodIndex];
                    if (lod.mesh.IsValid())
                    {
                        return lod.mesh;
                    }
                }
                return normalizedType.mesh;
            };

            auto resolveLodMaterialSlots = [&](u32 lodIndex) -> std::vector<Asset::AssetID>
            {
                if (lodIndex < static_cast<u32>(normalizedType.lodLevels.size()))
                {
                    const Scene::ProceduralGrassLODLevel& lod = normalizedType.lodLevels[lodIndex];
                    if (!lod.materialSlots.empty())
                    {
                        return lod.materialSlots;
                    }
                    if (lod.material.IsValid())
                    {
                        return { lod.material };
                    }
                }
                if (!normalizedType.materialSlots.empty())
                {
                    return normalizedType.materialSlots;
                }
                if (normalizedType.material.IsValid())
                {
                    return { normalizedType.material };
                }
                return {};
            };

            Render::ProceduralGrassTypeGPU typeGpu{};
            typeGpu.seed = normalizedType.proceduralSeed;
            typeGpu.candidatesPerAxis = normalizedType.proceduralCandidatesPerAxis;
            typeGpu.densityMapTextureIndex = gpuTypeState.inclusionMaskTexture.IsValid() ? gpuTypeState.inclusionMaskTexture.index : Genesis::kInvalidIndex;
            typeGpu.terrainLayerMaskCount = 0u;
            typeGpu.cellSize = normalizedType.proceduralCellSize;
            typeGpu.density = normalizedType.proceduralBaseDensity;
            typeGpu.cullDistance = normalizedType.proceduralCullDistance;
            typeGpu.jitterStrength = std::clamp(normalizedType.proceduralJitterStrength, 0.0f, 1.0f);
            typeGpu.patchScale = normalizedType.proceduralPatchScale;
            typeGpu.patchThreshold = normalizedType.proceduralPatchThreshold;
            typeGpu.minScale = normalizedType.minScale;
            typeGpu.maxScale = normalizedType.maxScale;
            typeGpu.minHeight = normalizedType.minHeight;
            typeGpu.maxHeight = normalizedType.maxHeight;
            typeGpu.minSlope = normalizedType.minSlope;
            typeGpu.maxSlope = normalizedType.maxSlope;
            typeGpu.surfaceOffset = std::clamp(normalizedType.proceduralSurfaceOffset, 0.0f, 0.05f);
            typeGpu.layerBlendMode = static_cast<u32>(normalizedType.proceduralLayerBlendMode);
            typeGpu.spawnMode = static_cast<u32>(normalizedType.proceduralSpawnMode);
            typeGpu.inclusionMaskTextureIndex = gpuTypeState.inclusionMaskTexture.IsValid()
                ? gpuTypeState.inclusionMaskTexture.index
                : Genesis::kInvalidIndex;
            typeGpu.exclusionMaskTextureIndex = gpuTypeState.exclusionMaskTexture.IsValid()
                ? gpuTypeState.exclusionMaskTexture.index
                : Genesis::kInvalidIndex;
            typeGpu.alignToSurface = normalizedType.alignToSurface ? 1u : 0u;
            typeGpu.randomYaw = normalizedType.randomYaw ? 1u : 0u;
            typeGpu.cellRandomOffsetStrength = normalizedType.cellRandomOffsetStrength;
            typeGpu.cellRotationRangeDegrees = 0.0f;
            typeGpu.densityVariationScale = normalizedType.densityVariationScale;
            typeGpu.densityVariationStrength = normalizedType.densityVariationStrength;
            const bool hasTerrainWeightTexture = (!terrain.effectiveWeightmaps.empty() && terrain.effectiveWeightmaps[0].gpuTexture.IsValid());
            for (const Scene::GrassLayerMask& mask : normalizedType.proceduralAllowedTerrainLayers)
            {
                if (typeGpu.terrainLayerMaskCount >= 4u)
                {
                    break;
                }
                if (!hasTerrainWeightTexture)
                {
                    break;
                }
                if (mask.layerIndex < 0 || mask.layerIndex >= Scene::TerrainComponent::MaxPaintLayers)
                {
                    continue;
                }

                const u32 writeIndex = typeGpu.terrainLayerMaskCount;
                typeGpu.terrainLayerIndices[writeIndex] = mask.layerIndex;
                typeGpu.terrainLayerMinWeights[writeIndex] = mask.minWeight;
                typeGpu.terrainLayerInfluences[writeIndex] = mask.influence;
                typeGpu.terrainLayerModes[writeIndex] = static_cast<u32>(mask.mode);
                ++typeGpu.terrainLayerMaskCount;
            }

            const u32 lodCount = static_cast<u32>(normalizedType.lodLevels.size());
            std::vector<std::vector<Render::ProceduralGrassChunkDispatchGPU>> dispatchChunksByLod(
                std::max(lodCount, 1u));
            std::vector<u32> candidateCountByLod(std::max(lodCount, 1u), 0u);
            for (const Scene::ProceduralGrassChunkDispatchGPU& chunk : gpuTypeState.dispatchChunks)
            {
                const u32 lodIndex = (chunk.lodIndex < dispatchChunksByLod.size()) ? chunk.lodIndex : 0u;
                Render::ProceduralGrassChunkDispatchGPU out{};
                out.chunkX = chunk.chunkX;
                out.chunkZ = chunk.chunkZ;
                out.grassTypeIndex = chunk.grassTypeIndex;
                out.lodIndex = lodIndex;
                out.cellsPerChunk = chunk.cellsPerChunk;
                out.candidatesPerAxis = chunk.candidatesPerAxis;
                out.densityMultiplier = chunk.densityMultiplier;
                out.jitterMultiplier = chunk.jitterMultiplier;
                out.maxInstancesForChunk = std::max(chunk.maxInstancesForChunk, 1u);
                out.chunkInstanceBaseOffset = 0u;
                dispatchChunksByLod[lodIndex].push_back(out);

                const u32 cellsPerChunk = std::max(chunk.cellsPerChunk, 1u);
                const u32 candidatesPerAxis = std::max(chunk.candidatesPerAxis, 1u);
                candidateCountByLod[lodIndex] += cellsPerChunk * cellsPerChunk * candidatesPerAxis * candidatesPerAxis;
            }

            const u32 grassShaderAssetHigh = static_cast<u32>(normalizedType.grassShader.high & 0xFFFFFFFFull);
            const u32 grassShaderAssetLow = static_cast<u32>(normalizedType.grassShader.low & 0xFFFFFFFFull);
            u32 uploadedWindEnabled = 0u;
            f32 uploadedWindAmplitude = 0.0f;
            f32 uploadedWindFrequency = 0.0f;
            f32 uploadedWindStiffness = 0.0f;
            f32 uploadedWindGustStrength = 0.0f;

            struct ProceduralSubMeshPrep
            {
                u32 indexOffset = 0u;
                u32 indexCount = 0u;
                u32 importedSlotIndex = MaterialResolver::kInvalidSlotIndex;
                Asset::AssetID slotMaterialAssetId = Asset::AssetID::Invalid();
                bool materialResolved = false;
                Scene::MaterialComponent resolvedMaterial{};
            };

            for (u32 lodIndex = 0u; lodIndex < static_cast<u32>(dispatchChunksByLod.size()); ++lodIndex)
            {
                std::vector<Render::ProceduralGrassChunkDispatchGPU>& lodDispatchChunks = dispatchChunksByLod[lodIndex];
                if (lodDispatchChunks.empty())
                {
                    continue;
                }

                u32 lodInstanceCapacity = 0u;
                for (Render::ProceduralGrassChunkDispatchGPU& dispatchChunk : lodDispatchChunks)
                {
                    dispatchChunk.chunkInstanceBaseOffset = lodInstanceCapacity;
                    lodInstanceCapacity += std::max(dispatchChunk.maxInstancesForChunk, 1u);
                }
                lodInstanceCapacity = std::max(lodInstanceCapacity, 1u);

                const Asset::AssetID lodMeshAsset = resolveLodMeshAsset(lodIndex);
                Asset::AssetHandleBase meshHandle = Asset::AssetHandleBase::Invalid();
                if (!TryResolveRuntimeMeshHandle(lodMeshAsset, meshHandle))
                {
                    continue;
                }

                MeshViewCacheEntry meshView{};
                if (!TryGetCachedMeshView(meshHandle, meshView) || meshView.indexCount == 0u)
                {
                    continue;
                }

                const u64 meshKey = BuildMeshKey(meshHandle);

                Scene::MeshComponent foliageMesh{};
                foliageMesh.meshAssetId = lodMeshAsset;
                foliageMesh.materialSlots = resolveLodMaterialSlots(lodIndex);
                foliageMesh.materialAssetId = !foliageMesh.materialSlots.empty()
                    ? foliageMesh.materialSlots[0]
                    : normalizedType.material;

                const u32 subMeshCount = meshView.subMeshCount > 0u ? meshView.subMeshCount : 1u;
                std::vector<ProceduralSubMeshPrep> subMeshPreps(subMeshCount);
                for (u32 subMeshIndex = 0u; subMeshIndex < subMeshCount; ++subMeshIndex)
                {
                    ProceduralSubMeshPrep& prep = subMeshPreps[subMeshIndex];
                    if (meshView.subMeshCount > 0u)
                    {
                        Asset::GenaMeshSubMesh subMesh{};
                        std::memcpy(
                            &subMesh,
                            meshView.subMeshData.Data() + (static_cast<usize>(subMeshIndex) * meshView.subMeshStride),
                            sizeof(Asset::GenaMeshSubMesh));
                        prep.indexOffset = subMesh.indexOffset;
                        prep.indexCount = subMesh.indexCount;
                        prep.importedSlotIndex = subMesh.materialIndex;
                    }
                    else
                    {
                        prep.indexOffset = 0u;
                        prep.indexCount = meshView.indexCount;
                    }

                    prep.slotMaterialAssetId = ResolveFoliageSubMeshMaterialSlot(
                        foliageMesh.materialSlots,
                        prep.importedSlotIndex,
                        subMeshIndex,
                        subMeshCount);

                    prep.materialResolved = TryResolveSubmissionMaterial(
                        foliageMesh,
                        prep.slotMaterialAssetId,
                        prep.importedSlotIndex,
                        nullptr,
                        foliageMesh.meshAssetId,
                        prep.resolvedMaterial);
                }

                for (u32 subMeshIndex = 0u; subMeshIndex < subMeshCount; ++subMeshIndex)
                {
                    const ProceduralSubMeshPrep& prep = subMeshPreps[subMeshIndex];
                    Render::GrassRenderBatchDesc drawBatch{};
                    drawBatch.batchKey = HashCombine(
                        terrainTransformHash,
                        HashCombine(
                            HashCombine(static_cast<u64>(typeIdx + 1u), static_cast<u64>(lodIndex + 1u)),
                            static_cast<u64>(subMeshIndex + 1u)));
                    drawBatch.uploadRevision = 0ull;
                    drawBatch.meshKey = meshKey;
                    drawBatch.vertexData = meshView.vertexData;
                    drawBatch.indexData = meshView.indexData;
                    drawBatch.vertexStride = meshView.vertexStride;
                    drawBatch.indexElementSize = meshView.indexElementSize;
                    drawBatch.indexCount = prep.indexCount;
                    drawBatch.firstIndex = prep.indexOffset;
                    drawBatch.vertexOffset = 0;
                    drawBatch.castShadows = normalizedType.castShadows;
                    drawBatch.baseColor = Vec4::One();
                    drawBatch.materialType = Render::BindlessMeshDrawDesc::MaterialType::Lit;
                    drawBatch.roughness = 0.5f;
                    drawBatch.specular = 0.5f;
                    drawBatch.metallic = 0.0f;
                    drawBatch.twoSided = prep.resolvedMaterial.twoSided;
                    drawBatch.alphaType = Render::BindlessMeshDrawDesc::AlphaType::Opaque;
                    drawBatch.alphaCutoff = 0.5f;
                    drawBatch.uvType = Render::BindlessMeshDrawDesc::UVType::Repeat;
                    drawBatch.uvTiling = Vec2::One();
                    drawBatch.uvOffset = Vec2::Zero();
                    drawBatch.uvScrollSpeed = Vec2::Zero();
                    drawBatch.uvRotationSpeed = 0.0f;
                    drawBatch.emissiveColor = Vec3::Zero();
                    drawBatch.emissiveIntensity = 1.0f;
                    drawBatch.emissiveTextureIndex = Genesis::kInvalidIndex;

                    if (prep.materialResolved)
                    {
                        u32 albedoTextureIndex = ResolveMaterialAlbedoFallbackTextureIndex(prep.resolvedMaterial);
                        if (prep.resolvedMaterial.albedoTextureAssetId.IsValid())
                        {
                            static_cast<void>(m_materialResolver.TryResolveTextureIndex(
                                prep.resolvedMaterial.albedoTextureAssetId,
                                renderer,
                                albedoTextureIndex));
                        }

                        u32 emissiveTextureIndex = Genesis::kInvalidIndex;
                        if (prep.resolvedMaterial.emissiveTextureAssetId.IsValid())
                        {
                            static_cast<void>(m_materialResolver.TryResolveTextureIndex(
                                prep.resolvedMaterial.emissiveTextureAssetId,
                                renderer,
                                emissiveTextureIndex));
                        }

                        Runtime::MaterialResolver::ApplyMaterialToDraw(
                            prep.resolvedMaterial,
                            albedoTextureIndex,
                            emissiveTextureIndex,
                            drawBatch);
                    }

                    drawBatch.grassShaderAssetHigh = grassShaderAssetHigh;
                    drawBatch.grassShaderAssetLow = grassShaderAssetLow;
                    drawBatch.grassFloatCount = std::min(
                        static_cast<u32>(normalizedType.grassFloatParameters.size()),
                        Render::BindlessMeshDrawDesc::kMaxGrassFloatParameters);
                    for (u32 floatIndex = 0u; floatIndex < drawBatch.grassFloatCount; ++floatIndex)
                    {
                        drawBatch.grassFloatValues[floatIndex] = normalizedType.grassFloatParameters[floatIndex].value;
                    }
                    drawBatch.grassVectorCount = std::min(
                        static_cast<u32>(normalizedType.grassVectorParameters.size()),
                        Render::BindlessMeshDrawDesc::kMaxGrassVectorParameters);
                    for (u32 vectorIndex = 0u; vectorIndex < drawBatch.grassVectorCount; ++vectorIndex)
                    {
                        const glm::vec4 value = normalizedType.grassVectorParameters[vectorIndex].value;
                        drawBatch.grassVectorValues[vectorIndex] = Vec4(value.x, value.y, value.z, value.w);
                    }
                    drawBatch.grassTextureCount = std::min(
                        static_cast<u32>(normalizedType.grassTextureParameters.size()),
                        Render::BindlessMeshDrawDesc::kMaxGrassTextureParameters);
                    std::memcpy(
                        drawBatch.grassTextureIndices,
                        grassTextureIndices.data(),
                        sizeof(u32) * static_cast<usize>(drawBatch.grassTextureCount));
                    drawBatch.debugDisableWind = true;
                    drawBatch.debugForceSimpleWind = false;

                    Render::ProceduralGrassGpuBatchDesc gpuBatch{};
                    gpuBatch.draw = drawBatch;
                    gpuBatch.dispatchChunks = Span<const Render::ProceduralGrassChunkDispatchGPU>(
                        lodDispatchChunks.data(),
                        lodDispatchChunks.size());
                    gpuBatch.type = typeGpu;
                    gpuBatch.terrainWorld = terrainWorldMatrix;
                    gpuBatch.terrainWidth = terrain.width;
                    gpuBatch.terrainLength = terrain.length;
                    gpuBatch.terrainMaxHeight = terrain.maxHeight;
                    gpuBatch.terrainHeightTextureIndex = terrain.heightmapGpuTexture.IsValid()
                        ? terrain.heightmapGpuTexture.index
                        : Genesis::kInvalidIndex;
                    gpuBatch.terrainWeightTextureIndex = (!terrain.effectiveWeightmaps.empty() && terrain.effectiveWeightmaps[0].gpuTexture.IsValid())
                        ? terrain.effectiveWeightmaps[0].gpuTexture.index
                        : Genesis::kInvalidIndex;
                    gpuBatch.maxGeneratedInstances = lodInstanceCapacity;
                    gpuBatch.generationRevision = HashCombine(
                        HashCombine(foliage.terrainHeightRevision, foliage.terrainPaintRevision),
                        HashCombine(
                            gpuTypeState.dispatchRevision,
                            HashCombine(
                                HashCombine(foliage.grassInclusionMaskRevision, foliage.grassExclusionMaskRevision),
                                static_cast<u64>(lodIndex + 1u))));

                    renderer.SubmitProceduralGrassGpuBatch(gpuBatch);
                    uploadedWindEnabled = drawBatch.windEnabled ? 1u : 0u;
                    uploadedWindAmplitude = drawBatch.windAmplitude;
                    uploadedWindFrequency = drawBatch.windFrequency;
                    uploadedWindStiffness = drawBatch.windStiffness;
                    uploadedWindGustStrength = drawBatch.windGustStrength;
                    ++drawCalls;
                    ++instancedDrawCalls;
                }

                ++renderGroups;
                submittedInstances += candidateCountByLod[lodIndex];
                foliage.proceduralGrassStats.candidateCount += candidateCountByLod[lodIndex];
            }

            foliage.stats.proceduralGrassJitterStrengthUploaded = normalizedType.proceduralJitterStrength;
            foliage.stats.proceduralGrassCellRandomOffsetStrengthUploaded = normalizedType.cellRandomOffsetStrength;
            foliage.stats.proceduralGrassCellRotationRangeUploaded = normalizedType.cellRotationRangeDegrees;
            foliage.stats.proceduralGrassWindEnabledUploaded = uploadedWindEnabled;
            foliage.stats.proceduralGrassWindAmplitudeUploaded = uploadedWindAmplitude;
            foliage.stats.proceduralGrassWindFrequencyUploaded = uploadedWindFrequency;
            foliage.stats.proceduralGrassWindStiffnessUploaded = uploadedWindStiffness;
            foliage.stats.proceduralGrassWindGustStrengthUploaded = uploadedWindGustStrength;
        }

        const auto endTimeGpu = std::chrono::high_resolution_clock::now();
        foliage.proceduralGrassStats.renderGroups = renderGroups;
        foliage.proceduralGrassStats.drawCalls = drawCalls;
        foliage.proceduralGrassStats.instancedDrawCalls = instancedDrawCalls;
        foliage.proceduralGrassStats.submittedInstances = submittedInstances;
        foliage.proceduralGrassStats.instanceBufferUploads = 0u;
        foliage.proceduralGrassStats.uploadedBytes = uploadedBytes;
        foliage.proceduralGrassStats.averageInstancesPerDraw = drawCalls > 0u
            ? (static_cast<f32>(submittedInstances) / static_cast<f32>(drawCalls))
            : 0.0f;
        foliage.proceduralGrassStats.renderSubmissionCpuMs = std::chrono::duration<f32, std::milli>(endTimeGpu - startTime).count();

        foliage.stats.proceduralRenderGroups = renderGroups;
        foliage.stats.proceduralDrawCalls = drawCalls;
        foliage.stats.proceduralInstancedDrawCalls = instancedDrawCalls;
        foliage.stats.proceduralSubmittedInstances = submittedInstances;
        foliage.stats.proceduralInstanceBufferUploads = 0u;
        foliage.stats.proceduralUploadBytes = uploadedBytes;
        foliage.stats.proceduralAverageInstancesPerDraw = foliage.proceduralGrassStats.averageInstancesPerDraw;
        foliage.stats.proceduralRenderSubmissionCpuMs = foliage.proceduralGrassStats.renderSubmissionCpuMs;
        foliage.stats.proceduralGrassGpuInstanceCapacity = foliage.stats.proceduralGrassTotalGpuReservedInstanceBudget;
        foliage.stats.proceduralGrassMaxCandidateCapacity = std::max(foliage.maxGrassCandidatesPerFrame, 1u);
        {
            const Render::ProceduralGrassGpuDebugStats gpuDebugStats =
                renderer.GetLastFrameProceduralGrassGpuDebugStats();
            foliage.stats.proceduralGeneratedInstances = gpuDebugStats.generatedInstanceCount;
            foliage.stats.proceduralGrassCandidateCount = gpuDebugStats.candidateCount;
            foliage.stats.proceduralGrassAcceptedCount = gpuDebugStats.acceptedInstanceCount;
            foliage.stats.proceduralGrassDroppedInstances = gpuDebugStats.droppedInstanceCount;
            foliage.stats.proceduralGrassDroppedInstancesPerChunk = gpuDebugStats.droppedInstancesPerChunk;
            foliage.stats.proceduralGrassIndirectInstanceCount = gpuDebugStats.indirectInstanceCount;
            foliage.stats.proceduralGrassActiveIndirectDrawCount = gpuDebugStats.activeIndirectDrawCount;
            foliage.stats.proceduralGrassBufferOverflowFlag = gpuDebugStats.bufferOverflowFlag;
            foliage.stats.proceduralGrassCounterOverflowFlag = std::max(
                foliage.stats.proceduralGrassCounterOverflowFlag,
                gpuDebugStats.counterOverflowFlag);
            foliage.stats.proceduralGrassComputeDispatchCount = gpuDebugStats.computeDispatchCount;
            foliage.stats.proceduralGrassJitterStrengthGpu = gpuDebugStats.jitterStrengthGpu;
            foliage.stats.proceduralGrassCellRandomOffsetStrengthUploaded = gpuDebugStats.cellRandomOffsetStrengthGpu;
            foliage.stats.proceduralGrassCellRotationRangeUploaded = gpuDebugStats.cellRotationRangeGpu;
            foliage.stats.proceduralGrassRejectOutOfBounds = gpuDebugStats.rejectOutOfBoundsCount;
            foliage.stats.proceduralGrassRejectInclusion = gpuDebugStats.rejectInclusionCount;
            foliage.stats.proceduralGrassRejectExclusion = gpuDebugStats.rejectExclusionCount;
            foliage.stats.proceduralGrassRejectLayer = gpuDebugStats.rejectLayerCount;
            foliage.stats.proceduralGrassRejectPatch = gpuDebugStats.rejectPatchCount;
            foliage.stats.proceduralGrassRejectHeight = gpuDebugStats.rejectHeightCount;
            foliage.stats.proceduralGrassRejectSlope = gpuDebugStats.rejectSlopeCount;
            foliage.stats.proceduralGrassRejectDensity = gpuDebugStats.rejectDensityCount;
        }
        return;
    }

    for (u32 typeIdx = 0; typeIdx < foliage.foliageTypes.size(); ++typeIdx)
    {
        const auto& foliageType = foliage.foliageTypes[typeIdx];
        if (!Scene::IsProceduralGrassRenderType(foliageType.renderType))
        {
            continue;
        }
        if (!foliageType.enabled)
        {
            continue;
        }

        auto groupCacheIt = foliage.proceduralRenderGroupCaches.find(typeIdx);
        if (groupCacheIt == foliage.proceduralRenderGroupCaches.end())
        {
            continue;
        }
        const Scene::ProceduralGrassRenderGroupCache& renderGroupCache = groupCacheIt->second;
        if (renderGroupCache.orderedKeys.empty())
        {
            continue;
        }
        renderGroups += static_cast<u32>(renderGroupCache.orderedKeys.size());

        std::array<u32, Render::BindlessMeshDrawDesc::kMaxGrassTextureParameters> grassTextureIndices = {};
        for (u32 textureIndex = 0u;
             textureIndex < foliageType.grassTextureParameters.size()
                && textureIndex < Render::BindlessMeshDrawDesc::kMaxGrassTextureParameters;
             ++textureIndex)
        {
            const Asset::AssetID textureAssetId = foliageType.grassTextureParameters[textureIndex].texture;
            u32 resolvedTextureIndex = Genesis::kInvalidIndex;
            if (textureAssetId.IsValid())
            {
                static_cast<void>(m_materialResolver.TryResolveTextureIndex(
                    textureAssetId,
                    renderer,
                    resolvedTextureIndex));
            }
            grassTextureIndices[textureIndex] = resolvedTextureIndex;
        }

        const u32 grassShaderAssetHigh = static_cast<u32>(foliageType.grassShader.high & 0xFFFFFFFFull);
        const u32 grassShaderAssetLow = static_cast<u32>(foliageType.grassShader.low & 0xFFFFFFFFull);

        for (const Scene::ProceduralGrassRenderGroupKey& groupStateKey : renderGroupCache.orderedKeys)
        {
            const auto groupIt = renderGroupCache.groups.find(groupStateKey);
            if (groupIt == renderGroupCache.groups.end())
            {
                continue;
            }
            auto& group = const_cast<Scene::ProceduralGrassRenderGroup&>(groupIt->second);
            if (group.instanceCount == 0u || group.instanceTransforms.empty())
            {
                continue;
            }

            Asset::AssetHandleBase meshHandle = Asset::AssetHandleBase::Invalid();
            if (!TryResolveRuntimeMeshHandle(group.mesh, meshHandle))
            {
                continue;
            }

            MeshViewCacheEntry meshView{};
            if (!TryGetCachedMeshView(meshHandle, meshView) || meshView.indexCount == 0u)
            {
                continue;
            }

            const u64 meshKey = BuildMeshKey(meshHandle);

            Scene::MeshComponent foliageMesh{};
            foliageMesh.meshAssetId = group.mesh;
            foliageMesh.materialAssetId = group.material;
            foliageMesh.materialSlots = group.materialSlots;
            if (foliageMesh.materialSlots.empty() && group.material.IsValid())
            {
                foliageMesh.materialSlots.push_back(group.material);
            }

            struct ProceduralSubMeshPrep
            {
                u32 indexOffset = 0u;
                u32 indexCount = 0u;
                u32 importedSlotIndex = MaterialResolver::kInvalidSlotIndex;
                Asset::AssetID slotMaterialAssetId = Asset::AssetID::Invalid();
                bool materialResolved = false;
                Scene::MaterialComponent resolvedMaterial{};
            };

            const u32 subMeshCount = meshView.subMeshCount > 0u ? meshView.subMeshCount : 1u;
            std::vector<ProceduralSubMeshPrep> subMeshPreps(subMeshCount);
            for (u32 subMeshIndex = 0u; subMeshIndex < subMeshCount; ++subMeshIndex)
            {
                ProceduralSubMeshPrep& prep = subMeshPreps[subMeshIndex];
                if (meshView.subMeshCount > 0u)
                {
                    Asset::GenaMeshSubMesh subMesh{};
                    std::memcpy(
                        &subMesh,
                        meshView.subMeshData.Data() + (static_cast<usize>(subMeshIndex) * meshView.subMeshStride),
                        sizeof(Asset::GenaMeshSubMesh));
                    prep.indexOffset = subMesh.indexOffset;
                    prep.indexCount = subMesh.indexCount;
                    prep.importedSlotIndex = subMesh.materialIndex;
                }
                else
                {
                    prep.indexOffset = 0u;
                    prep.indexCount = meshView.indexCount;
                }

                prep.slotMaterialAssetId = ResolveFoliageSubMeshMaterialSlot(
                    foliageMesh.materialSlots,
                    prep.importedSlotIndex,
                    subMeshIndex,
                    subMeshCount);

                prep.materialResolved = TryResolveSubmissionMaterial(
                    foliageMesh,
                    prep.slotMaterialAssetId,
                    prep.importedSlotIndex,
                    nullptr,
                    foliageMesh.meshAssetId,
                    prep.resolvedMaterial);
            }

            std::vector<Mat4x4> worldInstances{};
            worldInstances.reserve(group.instanceTransforms.size());
            for (const Mat4x4& localTransform : group.instanceTransforms)
            {
                worldInstances.push_back(terrainWorldMatrix * localTransform);
            }
            const u64 worldUploadRevision = HashCombine(group.uploadRevision, terrainTransformHash);

            for (u32 subMeshIndex = 0u; subMeshIndex < subMeshCount; ++subMeshIndex)
            {
                const ProceduralSubMeshPrep& prep = subMeshPreps[subMeshIndex];

                Render::GrassRenderBatchDesc batch{};
                batch.batchKey = HashCombine(
                    terrainTransformHash,
                    HashCombine(group.groupKey, static_cast<u64>(subMeshIndex + 1u)));
                batch.uploadRevision = worldUploadRevision;
                batch.meshKey = meshKey;
                batch.vertexData = meshView.vertexData;
                batch.indexData = meshView.indexData;
                batch.vertexStride = meshView.vertexStride;
                batch.indexElementSize = meshView.indexElementSize;
                batch.indexCount = prep.indexCount;
                batch.firstIndex = prep.indexOffset;
                batch.vertexOffset = 0;
                batch.castShadows = group.castShadows;
                batch.baseColor = Vec4::One();
                batch.materialType = Render::BindlessMeshDrawDesc::MaterialType::Lit;
                batch.roughness = 0.5f;
                batch.specular = 0.5f;
                batch.metallic = 0.0f;
                batch.twoSided = prep.resolvedMaterial.twoSided;
                batch.alphaType = Render::BindlessMeshDrawDesc::AlphaType::Opaque;
                batch.alphaCutoff = 0.5f;
                batch.uvType = Render::BindlessMeshDrawDesc::UVType::Repeat;
                batch.uvTiling = Vec2::One();
                batch.uvOffset = Vec2::Zero();
                batch.uvScrollSpeed = Vec2::Zero();
                batch.uvRotationSpeed = 0.0f;
                batch.emissiveColor = Vec3::Zero();
                batch.emissiveIntensity = 1.0f;
                batch.emissiveTextureIndex = Genesis::kInvalidIndex;

                if (prep.materialResolved)
                {
                    u32 albedoTextureIndex = ResolveMaterialAlbedoFallbackTextureIndex(prep.resolvedMaterial);
                    if (prep.resolvedMaterial.albedoTextureAssetId.IsValid())
                    {
                        static_cast<void>(m_materialResolver.TryResolveTextureIndex(
                            prep.resolvedMaterial.albedoTextureAssetId,
                            renderer,
                            albedoTextureIndex));
                    }

                    u32 emissiveTextureIndex = Genesis::kInvalidIndex;
                    if (prep.resolvedMaterial.emissiveTextureAssetId.IsValid())
                    {
                        static_cast<void>(m_materialResolver.TryResolveTextureIndex(
                            prep.resolvedMaterial.emissiveTextureAssetId,
                            renderer,
                            emissiveTextureIndex));
                    }

                    Runtime::MaterialResolver::ApplyMaterialToDraw(
                        prep.resolvedMaterial,
                        albedoTextureIndex,
                        emissiveTextureIndex,
                        batch);
                }

                batch.grassShaderAssetHigh = grassShaderAssetHigh;
                batch.grassShaderAssetLow = grassShaderAssetLow;
                batch.grassFloatCount = std::min(
                    static_cast<u32>(foliageType.grassFloatParameters.size()),
                    Render::BindlessMeshDrawDesc::kMaxGrassFloatParameters);
                for (u32 floatIndex = 0u; floatIndex < batch.grassFloatCount; ++floatIndex)
                {
                    batch.grassFloatValues[floatIndex] = foliageType.grassFloatParameters[floatIndex].value;
                }
                batch.grassVectorCount = std::min(
                    static_cast<u32>(foliageType.grassVectorParameters.size()),
                    Render::BindlessMeshDrawDesc::kMaxGrassVectorParameters);
                for (u32 vectorIndex = 0u; vectorIndex < batch.grassVectorCount; ++vectorIndex)
                {
                    const glm::vec4 value = foliageType.grassVectorParameters[vectorIndex].value;
                    batch.grassVectorValues[vectorIndex] = Vec4(value.x, value.y, value.z, value.w);
                }
                batch.grassTextureCount = std::min(
                    static_cast<u32>(foliageType.grassTextureParameters.size()),
                    Render::BindlessMeshDrawDesc::kMaxGrassTextureParameters);
                std::memcpy(
                    batch.grassTextureIndices,
                    grassTextureIndices.data(),
                    sizeof(u32) * static_cast<usize>(batch.grassTextureCount));
                batch.instances = Span<const Mat4x4>(worldInstances.data(), worldInstances.size());

                renderer.SubmitGrassBatch(batch);
                ++drawCalls;
                if (group.instanceCount > 1u)
                {
                    ++instancedDrawCalls;
                }
            }

            submittedInstances += group.instanceCount;
            if (group.lastSubmittedUploadRevision != worldUploadRevision
                || group.instanceCapacity < group.instanceCount)
            {
                ++instanceBufferUploads;
                uploadedBytes += sizeof(Mat4x4) * static_cast<u64>(group.instanceCount);
                group.lastSubmittedUploadRevision = worldUploadRevision;
                group.instanceCapacity = group.instanceCount;
            }
        }
    }

    const auto endTime = std::chrono::high_resolution_clock::now();
    const f32 averageInstancesPerDraw = drawCalls > 0u
        ? (static_cast<f32>(submittedInstances) / static_cast<f32>(drawCalls))
        : 0.0f;
    foliage.proceduralGrassStats.renderGroups = renderGroups;
    foliage.proceduralGrassStats.drawCalls = drawCalls;
    foliage.proceduralGrassStats.instancedDrawCalls = instancedDrawCalls;
    foliage.proceduralGrassStats.submittedInstances = submittedInstances;
    foliage.proceduralGrassStats.instanceBufferUploads = instanceBufferUploads;
    foliage.proceduralGrassStats.uploadedBytes = uploadedBytes;
    foliage.proceduralGrassStats.averageInstancesPerDraw = averageInstancesPerDraw;
    foliage.proceduralGrassStats.renderSubmissionCpuMs = std::chrono::duration<f32, std::milli>(endTime - startTime).count();

    foliage.stats.proceduralRenderGroups = renderGroups;
    foliage.stats.proceduralDrawCalls = drawCalls;
    foliage.stats.proceduralInstancedDrawCalls = instancedDrawCalls;
    foliage.stats.proceduralSubmittedInstances = submittedInstances;
    foliage.stats.proceduralInstanceBufferUploads = instanceBufferUploads;
    foliage.stats.proceduralUploadBytes = uploadedBytes;
    foliage.stats.proceduralAverageInstancesPerDraw = averageInstancesPerDraw;
    foliage.stats.proceduralRenderSubmissionCpuMs = foliage.proceduralGrassStats.renderSubmissionCpuMs;
    foliage.stats.proceduralGrassRejectOutOfBounds = 0u;
    foliage.stats.proceduralGrassRejectInclusion = 0u;
    foliage.stats.proceduralGrassRejectExclusion = 0u;
    foliage.stats.proceduralGrassRejectLayer = 0u;
    foliage.stats.proceduralGrassRejectPatch = 0u;
    foliage.stats.proceduralGrassRejectHeight = 0u;
    foliage.stats.proceduralGrassRejectSlope = 0u;
    foliage.stats.proceduralGrassRejectDensity = 0u;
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
            Scene::RenderSettingsComponent* activeRenderSettings = nullptr;
            if (m_ctx->registry != nullptr)
            {
                ECS::Query<ECS::Write<Scene::RenderSettingsComponent>> renderSettingsQuery(*m_ctx->registry);
                renderSettingsQuery.ForEach([&](Scene::RenderSettingsComponent& settings)
                {
                    activeRenderSettings = &settings;
                    enableFrustumCulling = settings.enableFrustumCulling;
                    enableOcclusionCulling = settings.enableOcclusionCulling;
                    windSettings.enabled = settings.enableWind;
                    windSettings.freezeTime = settings.freezeWindTime;
                    windSettings.speed = settings.windSpeed;
                    windSettings.strength = settings.windStrength;
                    windSettings.direction = settings.windDirection;

                    m_terrainDebugOptions.enabled = settings.terrainGpuDebugMode;
                    m_terrainDebugOptions.forceFlatShader = settings.terrainForceFlatShader;
                    m_terrainDebugOptions.disableShadows = settings.terrainDisableShadows;
                    m_terrainDebugOptions.disableOverlays = settings.terrainDisableOverlays;
                    m_terrainDebugOptions.disableLayerBlending = settings.terrainDisableLayerBlending;
                    m_terrainDebugOptions.forceLod = settings.terrainForceLod;
                    m_terrainDebugOptions.maxSubmittedChunks = settings.terrainMaxSubmittedChunks;
                });

                if (activeRenderSettings == nullptr)
                {
                    m_terrainDebugOptions = {};
                }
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
                        const Vec3* terrainLodCamera = hasActiveRenderCameraPosition
                            ? &activeRenderCameraPosition
                            : nullptr;
                        if (terrainSystem.Update(*m_ctx->registry, &terrainRebuildResult, terrainLodCamera))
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
                    enableFrustumCulling,
                    activeRenderCameraPosition,
                    hasActiveRenderCameraPosition);

                if (activeRenderSettings != nullptr)
                {
                    activeRenderSettings->terrainTotalChunks = m_terrainDebugStats.totalChunks;
                    activeRenderSettings->terrainVisibleChunks = m_terrainDebugStats.visibleChunks;
                    activeRenderSettings->terrainSubmittedChunks = m_terrainDebugStats.submittedChunks;
                    activeRenderSettings->terrainCulledChunks = m_terrainDebugStats.culledChunks;
                    activeRenderSettings->terrainSubmittedDraws = m_terrainDebugStats.submittedDraws;
                    activeRenderSettings->terrainBatchCount = m_terrainDebugStats.terrainBatches;
                    activeRenderSettings->terrainPipelineBinds = m_terrainDebugStats.pipelineBinds;
                    activeRenderSettings->terrainMaterialBinds = m_terrainDebugStats.materialBinds;
                    activeRenderSettings->terrainDescriptorBinds = m_terrainDebugStats.descriptorBinds;
                    activeRenderSettings->terrainIndexBufferBinds = m_terrainDebugStats.indexBufferBinds;
                    activeRenderSettings->terrainVertexBufferBinds = m_terrainDebugStats.vertexBufferBinds;
                    activeRenderSettings->terrainSubmittedTriangles = m_terrainDebugStats.submittedTriangles;
                    activeRenderSettings->terrainSubmittedVertices = m_terrainDebugStats.submittedVertices;
                    activeRenderSettings->terrainLodDistribution = m_terrainDebugStats.lodDistribution;
                    activeRenderSettings->foliageTotalInstances = m_foliageDebugStats.totalInstances;
                    activeRenderSettings->foliageVisibleInstances = m_foliageDebugStats.visibleInstances;
                    activeRenderSettings->foliageCulledInstances = m_foliageDebugStats.culledInstances;
                    activeRenderSettings->foliageDrawCalls = m_foliageDebugStats.drawCalls;
                    activeRenderSettings->foliageBatches = m_foliageDebugStats.batches;
                    activeRenderSettings->foliageCellsTotal = m_foliageDebugStats.totalCells;
                    activeRenderSettings->grassCellsTotal = m_foliageDebugStats.grassCellsTotal;
                    activeRenderSettings->foliageCellsVisible = m_foliageDebugStats.visibleCells;
                    activeRenderSettings->grassCellsVisible = m_foliageDebugStats.visibleGrassCells;
                    activeRenderSettings->grassCellsChecked = m_foliageDebugStats.grassCellsChecked;
                    activeRenderSettings->dirtyFoliageCells = m_foliageDebugStats.dirtyCells;
                    activeRenderSettings->foliageCellBatchesRebuilt = m_foliageDebugStats.rebuiltCellBatches;
                    activeRenderSettings->grassCellBatchesRebuilt = m_foliageDebugStats.rebuiltGrassBatches;
                    activeRenderSettings->grassInstanceCount = m_foliageDebugStats.grassInstanceCount;
                    activeRenderSettings->visibleGrassInstances = m_foliageDebugStats.visibleGrassInstances;
                    activeRenderSettings->treeInstanceCount = m_foliageDebugStats.treeInstanceCount;
                    activeRenderSettings->grassDrawCalls = m_foliageDebugStats.grassDrawCalls;
                    activeRenderSettings->grassIndirectDrawCalls = m_foliageDebugStats.grassIndirectDrawCalls;
                    activeRenderSettings->grassBatchesSubmitted = m_foliageDebugStats.grassBatchesSubmitted;
                    activeRenderSettings->grassPipelineBinds = m_foliageDebugStats.grassPipelineBinds;
                    activeRenderSettings->grassDescriptorBinds = m_foliageDebugStats.grassDescriptorBinds;
                    activeRenderSettings->grassVertexBufferBinds = m_foliageDebugStats.grassVertexBufferBinds;
                    activeRenderSettings->grassIndexBufferBinds = m_foliageDebugStats.grassIndexBufferBinds;
                    activeRenderSettings->grassInstanceBufferBinds = m_foliageDebugStats.grassInstanceBufferBinds;
                    activeRenderSettings->grassSubmissionInstances = m_foliageDebugStats.grassSubmissionInstances;
                    activeRenderSettings->grassInstancesSubmitted = m_foliageDebugStats.grassInstancesSubmitted;
                    activeRenderSettings->grassInstancesSkippedByCellCulling = m_foliageDebugStats.grassInstancesSkippedByCellCulling;
                    activeRenderSettings->foliageInstanceBufferUploads = m_foliageDebugStats.instanceBufferUploads;
                    activeRenderSettings->grassInstanceBufferUploads = m_foliageDebugStats.grassInstanceBufferUploads;
                    activeRenderSettings->foliageUploadBytes = m_foliageDebugStats.uploadBytes;
                    activeRenderSettings->grassUploadBytes = m_foliageDebugStats.grassUploadBytes;
                    activeRenderSettings->foliageVectorReallocations = m_foliageDebugStats.vectorReallocations;
                    activeRenderSettings->foliageDescriptorUpdates = m_foliageDebugStats.descriptorUpdates;
                    activeRenderSettings->foliageMaterialBinds = m_foliageDebugStats.materialBinds;
                    activeRenderSettings->foliageShaderBinds = m_foliageDebugStats.shaderBinds;
                    activeRenderSettings->grassSortingCount = m_foliageDebugStats.grassSortingCount;
                    activeRenderSettings->grassCollisionRegistrations = m_foliageDebugStats.grassCollisionRegistrations;
                    activeRenderSettings->grassRaycastRegistrations = m_foliageDebugStats.grassRaycastRegistrations;
                    activeRenderSettings->grassDebugRowsDrawn = m_foliageDebugStats.grassDebugRowsDrawn;
                    activeRenderSettings->shadowCastingFoliageInstances = m_foliageDebugStats.shadowCastingInstances;
                    activeRenderSettings->foliageShadowDrawCalls = m_foliageDebugStats.foliageShadowDrawCalls;
                    activeRenderSettings->grassShadowDrawCalls = m_foliageDebugStats.grassShadowDrawCalls;
                    activeRenderSettings->foliageTypeCount = m_foliageDebugStats.foliageTypeCount;
                    activeRenderSettings->foliageHismTreeCount = m_foliageDebugStats.hismTreeCount;
                    activeRenderSettings->foliageClusterNodeCount = m_foliageDebugStats.clusterNodeCount;
                    activeRenderSettings->foliageVisibleLeafNodes = m_foliageDebugStats.visibleLeafNodes;
                    activeRenderSettings->foliageUploadedClusterBuffers = m_foliageDebugStats.uploadedClusterBuffers;
                    activeRenderSettings->foliageHismDrawCalls = m_foliageDebugStats.hismDrawCalls;
                    activeRenderSettings->foliageHismSubmittedInstances = m_foliageDebugStats.hismSubmittedInstances;
                    activeRenderSettings->foliageVisibleClusters = m_foliageDebugStats.visibleClusters;
                    activeRenderSettings->foliageDirtyClusters = m_foliageDebugStats.dirtyClusters;
                    activeRenderSettings->foliageRebuiltClustersThisFrame = m_foliageDebugStats.rebuiltClustersThisFrame;
                    activeRenderSettings->foliageUploadedInstanceBuffersThisFrame = m_foliageDebugStats.uploadedInstanceBuffersThisFrame;
                    activeRenderSettings->foliageSubmittedBatches = m_foliageDebugStats.submittedBatches;
                    activeRenderSettings->foliageSubmittedInstances = m_foliageDebugStats.submittedInstances;
                    activeRenderSettings->foliageGrassSubmittedInstances = m_foliageDebugStats.grassSubmittedInstances;
                    activeRenderSettings->foliageTreeSubmittedInstances = m_foliageDebugStats.treeSubmittedInstances;
                    activeRenderSettings->foliageCpuTimeMs = m_foliageDebugStats.foliageCpuTimeMs;
                    activeRenderSettings->foliageCellCullCpuMs = m_foliageDebugStats.cellCullCpuMs;
                    activeRenderSettings->foliageBatchRebuildCpuMs = m_foliageDebugStats.batchRebuildCpuMs;
                    activeRenderSettings->foliageInstanceUploadCpuMs = m_foliageDebugStats.instanceUploadCpuMs;
                    activeRenderSettings->foliageSubmissionCpuMs = m_foliageDebugStats.submissionCpuMs;
                    activeRenderSettings->grassSubmissionCpuMs = m_foliageDebugStats.grassSubmissionCpuMs;
                    activeRenderSettings->foliageHismCullCpuMs = m_foliageDebugStats.hismCullCpuMs;
                    activeRenderSettings->foliageHismSubmitCpuMs = m_foliageDebugStats.hismSubmitCpuMs;
                    activeRenderSettings->foliagePaintingCpuMs = m_foliageDebugStats.paintingCpuMs;
                    activeRenderSettings->foliageEraseQueryCpuMs = m_foliageDebugStats.eraseQueryCpuMs;
                    if (m_ctx->renderer != nullptr)
                    {
                        const Render::BindlessMeshStats bindlessStats =
                            m_ctx->renderer->GetLastFrameBindlessMeshStats();
                        const Render::RendererFrameDiagnostics rendererDiag =
                            m_ctx->renderer->GetLastFrameDiagnostics();
                        activeRenderSettings->bindlessTotalSubmittedItems = bindlessStats.totalSubmittedMeshItems;
                        activeRenderSettings->bindlessStaticMeshItems = bindlessStats.staticMeshItems;
                        activeRenderSettings->bindlessTerrainItems = bindlessStats.terrainItems;
                        activeRenderSettings->bindlessFoliageItems = bindlessStats.foliageItems;
                        activeRenderSettings->bindlessGrassItems = bindlessStats.grassItems;
                        activeRenderSettings->bindlessDrawCalls = bindlessStats.drawCalls;
                        activeRenderSettings->bindlessPipelineBinds = bindlessStats.pipelineBindCount;
                        activeRenderSettings->bindlessVertexIndexBufferBinds = bindlessStats.vertexIndexBufferBindCount;
                        activeRenderSettings->bindlessSortTimeMs = bindlessStats.sortTimeMs;
                        activeRenderSettings->bindlessMaterialLookupTimeMs = bindlessStats.materialLookupTimeMs;
                        activeRenderSettings->bindlessDescriptorLookupTimeMs = bindlessStats.descriptorLookupTimeMs;

                        activeRenderSettings->diagCommandBuffersSubmitted = rendererDiag.commandBuffersSubmitted;
                        activeRenderSettings->diagRenderQueuesSubmitted = rendererDiag.renderQueuesSubmitted;
                        activeRenderSettings->diagDrawCallsSubmitted = rendererDiag.drawCallsSubmitted;
                        activeRenderSettings->diagDescriptorSetsAllocated = rendererDiag.descriptorSetsAllocated;
                        activeRenderSettings->diagDescriptorSetsUpdated = rendererDiag.descriptorSetsUpdated;
                        activeRenderSettings->diagBuffersCreated = rendererDiag.buffersCreated;
                        activeRenderSettings->diagBuffersDestroyed = rendererDiag.buffersDestroyed;
                        activeRenderSettings->diagTexturesCreated = rendererDiag.texturesCreated;
                        activeRenderSettings->diagTexturesDestroyed = rendererDiag.texturesDestroyed;
                        activeRenderSettings->diagStagingUploads = rendererDiag.stagingUploads;
                        activeRenderSettings->diagDeletionQueueSize = rendererDiag.deletionQueueSize;
                        activeRenderSettings->diagFramesInFlight = rendererDiag.framesInFlight;
                        activeRenderSettings->diagFrameFenceWaitMs = rendererDiag.frameFenceWaitTimeMs;
                        activeRenderSettings->diagAcquireImageMs = rendererDiag.acquireImageTimeMs;
                        activeRenderSettings->diagPresentMs = rendererDiag.presentTimeMs;
                        activeRenderSettings->diagGpuFrameMs = rendererDiag.gpuFrameTimeMs;
                        activeRenderSettings->diagCpuFrameMs = rendererDiag.cpuFrameTimeMs;
                    }
                }

                PrepareVisibleSceneMeshSubmissions(renderer);
                PrepareVisibleFoliageSubmissions(renderer);

                FlushVisibleSceneMeshSubmissions(renderer);
                RenderVisibleFoliage(renderer);

                // Render procedural grass for all terrains
                if (m_ctx->registry != nullptr && hasActiveRenderCameraPosition)
                {
                    ECS::Query<ECS::Read<Scene::TerrainComponent>, ECS::Read<Scene::TransformComponent>> terrainQuery(*m_ctx->registry);
                    terrainQuery.ForEach([&](const Scene::TerrainComponent& terrain,
                                              const Scene::TransformComponent& transform)
                    {
                        if (!terrain.IsValid())
                        {
                            return;
                        }
                        auto& mutableTerrain = const_cast<Scene::TerrainComponent&>(terrain);
                        RenderProceduralGrass(renderer, mutableTerrain, transform.worldMatrix);
                    });
                }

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
                            u32 albedoTextureIndex = ResolveMaterialAlbedoFallbackTextureIndex(resolvedMaterial);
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
                renderer.DrawSubmittedFoliageBatches();
                renderer.DrawSubmittedGrassBatches();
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
    m_visibleFoliageSubmissions.clear();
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
