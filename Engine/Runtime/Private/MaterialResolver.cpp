/// @file MaterialResolver.cpp
/// @brief Shared material resolution and draw-packet application helpers.

#include <Genesis/Runtime/MaterialResolver.h>

#include <Genesis/Asset/AssetDatabase.h>
#include <Genesis/Asset/AssetDescriptor.h>
#include <Genesis/Asset/AssetLoader.h>
#include <Genesis/Asset/AssetRegistry.h>
#include <Genesis/Asset/GenaReader.h>
#include <Genesis/Core/String/StringView.h>
#include <Genesis/Renderer/Renderer.h>
#include <Genesis/Scene/MaterialSource.h>

#include <cstdio>
#include <cstring>

namespace Genesis::Runtime
{

namespace
{
struct MaterialRuntimeTextureAssetTag
{
};

[[nodiscard]] u64 BuildAssetKey(Asset::AssetID assetId)
{
    return assetId.high ^ (assetId.low + 0x9e3779b97f4a7c15ull + (assetId.high << 6ull) + (assetId.high >> 2ull));
}

[[nodiscard]] u64 BuildMeshSlotKey(Asset::AssetID meshAssetId, u32 slotIndex)
{
    const u64 hi = BuildAssetKey(meshAssetId);
    return hi ^ (static_cast<u64>(slotIndex) + 0x517cc1b727220a95ull + (hi << 7ull) + (hi >> 3ull));
}

[[nodiscard]] bool IsAbsolutePath(const char* path)
{
    if (path == nullptr || path[0] == '\0')
    {
        return false;
    }

    const bool hasDriveLetter =
        (((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) && path[1] == ':');
    return hasDriveLetter || path[0] == '/' || path[0] == '\\';
}

[[nodiscard]] bool ResolveRuntimePath(const Asset::AssetDescriptor& descriptor,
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

} // anonymous namespace

void MaterialResolver::Configure(const Asset::AssetDatabase* assetDatabase,
                                 Asset::AssetRegistry* assetRegistry,
                                 Asset::AssetLoader* assetLoader,
                                 const char* projectRoot)
{
    const char* nextProjectRoot = (projectRoot != nullptr) ? projectRoot : "";
    const bool projectRootChanged = std::strcmp(m_projectRoot, nextProjectRoot) != 0;
    const bool contextChanged = projectRootChanged
        || assetDatabase != m_assetDatabase
        || assetRegistry != m_assetRegistry
        || assetLoader != m_assetLoader;

    if (contextChanged)
    {
        m_materialAssetCache.clear();
        m_importedSlotMaterialCache.clear();
        m_textureSlotCache.clear();
    }

    m_assetDatabase = assetDatabase;
    m_assetRegistry = assetRegistry;
    m_assetLoader = assetLoader;
    std::snprintf(m_projectRoot, sizeof(m_projectRoot), "%s", nextProjectRoot);
}

void MaterialResolver::Reset()
{
    m_materialAssetCache.clear();
    m_importedSlotMaterialCache.clear();
    m_textureSlotCache.clear();
    m_assetDatabase = nullptr;
    m_assetRegistry = nullptr;
    m_assetLoader = nullptr;
    m_projectRoot[0] = '\0';
}

void MaterialResolver::InvalidateMaterialCaches()
{
    m_materialAssetCache.clear();
    m_importedSlotMaterialCache.clear();
}

void MaterialResolver::PrimeMaterialAsset(Asset::AssetID materialAssetId,
                                          const Scene::MaterialComponent& material)
{
    if (!materialAssetId.IsValid())
    {
        return;
    }

    m_materialAssetCache[BuildAssetKey(materialAssetId)] = material;
}

void MaterialResolver::PrimeTextureSlot(Asset::AssetID textureAssetId,
                                        u32 textureIndex)
{
    if (!textureAssetId.IsValid())
    {
        return;
    }

    m_textureSlotCache[BuildAssetKey(textureAssetId)] = textureIndex;
}

bool MaterialResolver::TryResolveMaterialAsset(Asset::AssetID materialAssetId,
                                               Scene::MaterialComponent& outMaterial)
{
    if (!materialAssetId.IsValid() || m_assetDatabase == nullptr)
    {
        return false;
    }

    const u64 cacheKey = BuildAssetKey(materialAssetId);
    const auto cached = m_materialAssetCache.find(cacheKey);
    if (cached != m_materialAssetCache.end())
    {
        outMaterial = cached->second;
        return true;
    }

    if (!Scene::LoadMaterialFromAsset(m_assetDatabase, m_projectRoot, materialAssetId, outMaterial))
    {
        return false;
    }

    m_materialAssetCache.emplace(cacheKey, outMaterial);
    return true;
}

bool MaterialResolver::TryResolveImportedSlotMaterial(Asset::AssetID meshAssetId,
                                                      u32 slotIndex,
                                                      Scene::MaterialComponent& outMaterial)
{
    if (!meshAssetId.IsValid() || slotIndex == kInvalidSlotIndex || m_assetDatabase == nullptr)
    {
        return false;
    }

    const u64 cacheKey = BuildMeshSlotKey(meshAssetId, slotIndex);
    const auto cached = m_importedSlotMaterialCache.find(cacheKey);
    if (cached != m_importedSlotMaterialCache.end())
    {
        outMaterial = cached->second;
        return true;
    }

    if (!Scene::LoadImportedSlotMaterialFromMeshAsset(
            m_assetDatabase,
            m_projectRoot,
            meshAssetId,
            slotIndex,
            outMaterial))
    {
        return false;
    }

    m_importedSlotMaterialCache.emplace(cacheKey, outMaterial);
    return true;
}

bool MaterialResolver::TryResolveEffectiveMaterial(const MaterialResolveRequest& request,
                                                   Scene::MaterialComponent& outMaterial)
{
    if (request.explicitOverride != nullptr)
    {
        outMaterial = *request.explicitOverride;
        return true;
    }

    if (request.slotMaterialAssetId.IsValid()
        && TryResolveMaterialAsset(request.slotMaterialAssetId, outMaterial))
    {
        return true;
    }

    if (request.meshAssetId.IsValid()
        && request.importedSlotIndex != kInvalidSlotIndex
        && TryResolveImportedSlotMaterial(request.meshAssetId, request.importedSlotIndex, outMaterial))
    {
        return true;
    }

    if (request.entityMaterial != nullptr)
    {
        outMaterial = *request.entityMaterial;

        const Asset::AssetID linkedMaterialAssetId = request.slotMaterialAssetId.IsValid()
            ? request.slotMaterialAssetId
            : request.meshMaterialAssetId;
        if ((!outMaterial.albedoTextureAssetId.IsValid() || !outMaterial.normalTextureAssetId.IsValid())
            && linkedMaterialAssetId.IsValid())
        {
            static_cast<void>(Scene::ResolveMaterialTextureAssetsFromAsset(
                m_assetDatabase,
                m_projectRoot,
                linkedMaterialAssetId,
                outMaterial));
        }
        return true;
    }

    if (request.meshMaterialAssetId.IsValid())
    {
        return TryResolveMaterialAsset(request.meshMaterialAssetId, outMaterial);
    }

    return false;
}

bool MaterialResolver::TryResolveTextureIndex(Asset::AssetID textureAssetId,
                                              Render::Renderer& renderer,
                                              u32& outTextureIndex)
{
    outTextureIndex = 0;

    if (!textureAssetId.IsValid())
    {
        return false;
    }

    const u64 cacheKey = BuildAssetKey(textureAssetId);
    const auto cached = m_textureSlotCache.find(cacheKey);
    if (cached != m_textureSlotCache.end())
    {
        outTextureIndex = cached->second;
        return true;
    }

    if (m_assetDatabase == nullptr || m_assetRegistry == nullptr)
    {
        return false;
    }

    const Asset::AssetDescriptor* descriptor = m_assetDatabase->FindByID(textureAssetId);
    if (descriptor == nullptr || descriptor->runtimePath[0] == '\0')
    {
        return false;
    }

    char resolvedRuntimePath[1024] = {};
    if (!ResolveRuntimePath(*descriptor, m_projectRoot, resolvedRuntimePath, sizeof(resolvedRuntimePath)))
    {
        return false;
    }

    const auto registerResult = m_assetRegistry->RegisterAsset<MaterialRuntimeTextureAssetTag>(StringView(resolvedRuntimePath));
    if (registerResult.IsError())
    {
        return false;
    }

    const Asset::AssetHandleBase handle = registerResult.Value().ToBase();
    const auto stateResult = m_assetRegistry->GetState(handle);
    if (stateResult.IsError())
    {
        return false;
    }

    const Asset::AssetLoadState state = stateResult.Value();
    if ((state == Asset::AssetLoadState::Unloaded || state == Asset::AssetLoadState::Failed)
        && m_assetLoader != nullptr)
    {
        static_cast<void>(m_assetLoader->RequestLoad(handle, StringView(resolvedRuntimePath)));
        return false;
    }

    if (state != Asset::AssetLoadState::Loaded)
    {
        return false;
    }

    const auto docResult = Asset::ParseGenaFromRegistry(*m_assetRegistry, handle);
    if (docResult.IsError())
    {
        return false;
    }

    const auto texResult = Asset::ParseGenaTexture(docResult.Value());
    if (texResult.IsError())
    {
        return false;
    }

    const Asset::GenaTextureView tex = texResult.Value();
    if (!renderer.RegisterRuntimeTextureRgba8(tex.pixelData, tex.width, tex.height, outTextureIndex))
    {
        return false;
    }

    m_textureSlotCache.emplace(cacheKey, outTextureIndex);
    return true;
}

void MaterialResolver::ApplyMaterialToDraw(const Scene::MaterialComponent& material,
                                           u32 albedoTextureIndex,
                                           u32 emissiveTextureIndex,
                                           Render::BindlessMeshDrawDesc& ioDraw)
{
    ioDraw.textureIndex = albedoTextureIndex;
    ioDraw.baseColor = material.baseColor;
    ioDraw.materialType = static_cast<Render::BindlessMeshDrawDesc::MaterialType>(
        static_cast<u32>(material.materialType));
    ioDraw.roughness = material.roughness;
    ioDraw.specular = material.specular;
    ioDraw.metallic = material.metallic;
    ioDraw.twoSided = material.twoSided;
    ioDraw.alphaType = static_cast<Render::BindlessMeshDrawDesc::AlphaType>(
        static_cast<u32>(material.alphaType));
    ioDraw.alphaCutoff = material.alphaCutoff;
    ioDraw.uvType = static_cast<Render::BindlessMeshDrawDesc::UVType>(
        static_cast<u32>(material.uvType));
    ioDraw.uvTiling = material.uvTiling;
    ioDraw.uvOffset = material.uvOffset;
    ioDraw.uvScrollSpeed = material.uvScrollSpeed;
    ioDraw.uvRotationSpeed = material.uvRotationSpeed;
    ioDraw.emissiveColor = material.emissiveColor;
    ioDraw.emissiveIntensity = material.emissiveIntensity;
    ioDraw.emissiveTextureIndex = emissiveTextureIndex;
    ioDraw.windEnabled = material.windEnabled;
    ioDraw.windDistributionType = static_cast<Render::BindlessMeshDrawDesc::WindDistributionType>(
        static_cast<u32>(material.windDistributionType));
    ioDraw.windAmplitude = material.windAmplitude;
    ioDraw.windFrequency = material.windFrequency;
    ioDraw.windStiffness = material.windStiffness;
    ioDraw.windGustStrength = material.windGustStrength;
    ioDraw.foliageGradientEnabled = material.foliageGradientEnabled;
    ioDraw.foliageRootColor = material.foliageRootColor;
    ioDraw.foliageTipColor = material.foliageTipColor;
    ioDraw.foliageGradientStrength = material.foliageGradientStrength;
    ioDraw.foliageAlbedoInfluence = material.foliageAlbedoInfluence;
}

void MaterialResolver::ApplyMaterialToDraw(const Scene::MaterialComponent& material,
                                           u32 albedoTextureIndex,
                                           u32 emissiveTextureIndex,
                                           Render::GrassRenderBatchDesc& ioDraw)
{
    ioDraw.textureIndex = albedoTextureIndex;
    ioDraw.baseColor = material.baseColor;
    ioDraw.materialType = static_cast<Render::GrassRenderBatchDesc::MaterialType>(
        static_cast<u32>(material.materialType));
    ioDraw.roughness = material.roughness;
    ioDraw.specular = material.specular;
    ioDraw.metallic = material.metallic;
    ioDraw.twoSided = material.twoSided;
    ioDraw.alphaType = static_cast<Render::GrassRenderBatchDesc::AlphaType>(
        static_cast<u32>(material.alphaType));
    ioDraw.alphaCutoff = material.alphaCutoff;
    ioDraw.uvType = static_cast<Render::GrassRenderBatchDesc::UVType>(
        static_cast<u32>(material.uvType));
    ioDraw.uvTiling = material.uvTiling;
    ioDraw.uvOffset = material.uvOffset;
    ioDraw.uvScrollSpeed = material.uvScrollSpeed;
    ioDraw.uvRotationSpeed = material.uvRotationSpeed;
    ioDraw.emissiveColor = material.emissiveColor;
    ioDraw.emissiveIntensity = material.emissiveIntensity;
    ioDraw.emissiveTextureIndex = emissiveTextureIndex;
    ioDraw.windEnabled = material.windEnabled;
    ioDraw.windDistributionType = static_cast<Render::GrassRenderBatchDesc::WindDistributionType>(
        static_cast<u32>(material.windDistributionType));
    ioDraw.windAmplitude = material.windAmplitude;
    ioDraw.windFrequency = material.windFrequency;
    ioDraw.windStiffness = material.windStiffness;
    ioDraw.windGustStrength = material.windGustStrength;
    ioDraw.foliageGradientEnabled = material.foliageGradientEnabled;
    ioDraw.foliageRootColor = material.foliageRootColor;
    ioDraw.foliageTipColor = material.foliageTipColor;
    ioDraw.foliageGradientStrength = material.foliageGradientStrength;
    ioDraw.foliageAlbedoInfluence = material.foliageAlbedoInfluence;
}

} // namespace Genesis::Runtime
