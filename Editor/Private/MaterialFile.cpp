/// @file MaterialFile.cpp
/// @brief Compatibility wrappers around engine-owned material source helpers.

#include <Genesis/Editor/MaterialFile.h>

#include <Genesis/Scene/MaterialSource.h>

namespace Genesis::Editor
{

bool ResolveMaterialSourcePath(const Asset::AssetDatabase* assetDatabase,
                               const char* projectRoot,
                               Asset::AssetID materialAssetId,
                               char* outPath,
                               usize outPathSize)
{
    return Scene::ResolveMaterialSourcePath(
        assetDatabase,
        projectRoot,
        materialAssetId,
        outPath,
        outPathSize);
}

bool LoadMaterialFromGmat(const char* absolutePath,
                          Scene::MaterialComponent& outMaterial)
{
    return Scene::LoadMaterialFromGmat(absolutePath, outMaterial);
}

bool ResolveMaterialTextureAssetsFromGmat(const char* absolutePath,
                                          const Asset::AssetDatabase* assetDatabase,
                                          const char* projectRoot,
                                          Scene::MaterialComponent& ioMaterial)
{
    return Scene::ResolveMaterialTextureAssetsFromGmat(
        absolutePath,
        assetDatabase,
        projectRoot,
        ioMaterial);
}

bool SaveMaterialToGmat(const char* absolutePath,
                        const Scene::MaterialComponent& material)
{
    return Scene::SaveMaterialToGmat(absolutePath, material);
}

} // namespace Genesis::Editor
