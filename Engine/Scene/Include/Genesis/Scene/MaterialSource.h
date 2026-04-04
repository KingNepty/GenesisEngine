#pragma once

/// @file MaterialSource.h
/// @brief Engine-owned helpers for resolving and reading/writing `.gmat` material source files.

#include <Genesis/Core/Types.h>
#include <Genesis/Asset/AssetID.h>
#include <Genesis/Scene/MaterialComponent.h>

namespace Genesis::Asset { class AssetDatabase; }

namespace Genesis::Scene
{

[[nodiscard]] bool ResolveMaterialSourcePath(const Asset::AssetDatabase* assetDatabase,
                                             const char* projectRoot,
                                             Asset::AssetID materialAssetId,
                                             char* outPath,
                                             usize outPathSize);

[[nodiscard]] bool LoadMaterialFromGmat(const char* absolutePath,
                                        MaterialComponent& outMaterial);

[[nodiscard]] bool ResolveMaterialTextureAssetsFromGmat(const char* absolutePath,
                                                        const Asset::AssetDatabase* assetDatabase,
                                                        const char* projectRoot,
                                                        MaterialComponent& ioMaterial);

[[nodiscard]] bool ResolveMaterialTextureAssetsFromAsset(const Asset::AssetDatabase* assetDatabase,
                                                         const char* projectRoot,
                                                         Asset::AssetID materialAssetId,
                                                         MaterialComponent& ioMaterial);

[[nodiscard]] bool SaveMaterialToGmat(const char* absolutePath,
                                      const MaterialComponent& material);

[[nodiscard]] bool LoadMaterialFromAsset(const Asset::AssetDatabase* assetDatabase,
                                         const char* projectRoot,
                                         Asset::AssetID materialAssetId,
                                         MaterialComponent& outMaterial);

[[nodiscard]] bool LoadImportedSlotMaterialFromMeshAsset(const Asset::AssetDatabase* assetDatabase,
                                                         const char* projectRoot,
                                                         Asset::AssetID meshAssetId,
                                                         u32 slotIndex,
                                                         MaterialComponent& outMaterial);

} // namespace Genesis::Scene