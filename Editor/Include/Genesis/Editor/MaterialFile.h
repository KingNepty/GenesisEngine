#pragma once

/// @file MaterialFile.h
/// @brief Compatibility wrappers around engine-owned `.gmat` material source helpers.

#include <Genesis/Core/Types.h>
#include <Genesis/Asset/AssetID.h>
#include <Genesis/Scene/MaterialComponent.h>

namespace Genesis::Asset { class AssetDatabase; }

namespace Genesis::Editor
{

[[nodiscard]] bool ResolveMaterialSourcePath(const Asset::AssetDatabase* assetDatabase,
                                             const char* projectRoot,
                                             Asset::AssetID materialAssetId,
                                             char* outPath,
                                             usize outPathSize);

[[nodiscard]] bool LoadMaterialFromGmat(const char* absolutePath,
                                        Scene::MaterialComponent& outMaterial);

[[nodiscard]] bool ResolveMaterialTextureAssetsFromGmat(const char* absolutePath,
                                                        const Asset::AssetDatabase* assetDatabase,
                                                        const char* projectRoot,
                                                        Scene::MaterialComponent& ioMaterial);

[[nodiscard]] bool SaveMaterialToGmat(const char* absolutePath,
                                      const Scene::MaterialComponent& material);

} // namespace Genesis::Editor
