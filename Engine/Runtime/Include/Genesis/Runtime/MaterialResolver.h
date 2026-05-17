#pragma once

/// @file MaterialResolver.h
/// @brief Shared material asset resolution and draw-packet application helpers.

#include <Genesis/Core/Types.h>
#include <Genesis/Asset/AssetID.h>
#include <Genesis/Scene/MaterialComponent.h>

#include <unordered_map>

namespace Genesis::Asset
{
class AssetDatabase;
class AssetRegistry;
class AssetLoader;
}

namespace Genesis::Render
{
class Renderer;
struct BindlessMeshDrawDesc;
struct GrassRenderBatchDesc;
}

namespace Genesis::Runtime
{

struct MaterialResolveRequest
{
    Asset::AssetID meshAssetId{};
    Asset::AssetID meshMaterialAssetId{};
    Asset::AssetID slotMaterialAssetId{};
    u32 importedSlotIndex = 0xFFFFFFFFu;
    const Scene::MaterialComponent* entityMaterial = nullptr;
    const Scene::MaterialComponent* explicitOverride = nullptr;
};

class MaterialResolver
{
public:
    static constexpr u32 kInvalidSlotIndex = 0xFFFFFFFFu;

    void Configure(const Asset::AssetDatabase* assetDatabase,
                   Asset::AssetRegistry* assetRegistry,
                   Asset::AssetLoader* assetLoader,
                   const char* projectRoot);

    void Reset();
    void InvalidateMaterialCaches();

    void PrimeMaterialAsset(Asset::AssetID materialAssetId,
                            const Scene::MaterialComponent& material);
    void PrimeTextureSlot(Asset::AssetID textureAssetId,
                          u32 textureIndex);

    [[nodiscard]] bool TryResolveMaterialAsset(Asset::AssetID materialAssetId,
                                               Scene::MaterialComponent& outMaterial);
    [[nodiscard]] bool TryResolveImportedSlotMaterial(Asset::AssetID meshAssetId,
                                                      u32 slotIndex,
                                                      Scene::MaterialComponent& outMaterial);
    [[nodiscard]] bool TryResolveEffectiveMaterial(const MaterialResolveRequest& request,
                                                   Scene::MaterialComponent& outMaterial);

    [[nodiscard]] bool TryResolveTextureIndex(Asset::AssetID textureAssetId,
                                              Render::Renderer& renderer,
                                              u32& outTextureIndex);

    static void ApplyMaterialToDraw(const Scene::MaterialComponent& material,
                                    u32 albedoTextureIndex,
                                    u32 emissiveTextureIndex,
                                    Render::BindlessMeshDrawDesc& ioDraw);
    static void ApplyMaterialToDraw(const Scene::MaterialComponent& material,
                                    u32 albedoTextureIndex,
                                    u32 emissiveTextureIndex,
                                    Render::GrassRenderBatchDesc& ioDraw);

private:
    const Asset::AssetDatabase* m_assetDatabase = nullptr;
    Asset::AssetRegistry* m_assetRegistry = nullptr;
    Asset::AssetLoader* m_assetLoader = nullptr;
    char m_projectRoot[512] = {};

    std::unordered_map<u64, Scene::MaterialComponent> m_materialAssetCache{};
    std::unordered_map<u64, Scene::MaterialComponent> m_importedSlotMaterialCache{};
    std::unordered_map<u64, u32> m_textureSlotCache{};
};

} // namespace Genesis::Runtime
