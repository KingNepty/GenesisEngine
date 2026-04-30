#pragma once

/// @file SkeletalAnimationBinding.h
/// @brief Shared asset-backed skeletal binding refresh for editor and runtime.

namespace Genesis::Asset
{
class AssetDatabase;
class AssetRegistry;
class AssetLoader;
}

namespace Genesis::ECS
{
class Registry;
}

namespace Genesis::Scene
{

void RefreshSkeletalAnimationBindings(ECS::Registry& registry,
                                     const Asset::AssetDatabase& assetDatabase,
                                     Asset::AssetRegistry& assetRegistry,
                                     Asset::AssetLoader* assetLoader,
                                     const char* projectRoot = nullptr);

void ClearSkeletalAnimationBindingCaches();

} // namespace Genesis::Scene