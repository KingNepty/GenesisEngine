#pragma once

/// @file AnimatorSource.h
/// @brief Engine-owned helpers for resolving and writing `.ganimator` source files.

#include <Genesis/Core/Types.h>
#include <Genesis/Asset/AssetID.h>
#include <Genesis/Scene/SkeletalAnimationComponent.h>

namespace Genesis::Asset { class AssetDatabase; }

namespace Genesis::Scene
{

[[nodiscard]] bool ResolveAnimatorSourcePath(const Asset::AssetDatabase* assetDatabase,
                                             const char* projectRoot,
                                             Asset::AssetID animatorAssetId,
                                             char* outPath,
                                             usize outPathSize);

[[nodiscard]] bool SaveAnimatorToGanimator(const char* absolutePath,
                                           const AnimatorComponent& animator);

[[nodiscard]] bool LoadAnimatorFromGanimator(const char* absolutePath,
                                             AnimatorComponent& outAnimator);

[[nodiscard]] bool IsAnimatorAuthoringEmpty(const AnimatorComponent& animator);

[[nodiscard]] bool LoadAnimatorFromControllerAsset(const Asset::AssetDatabase* assetDatabase,
                                                   const char* projectRoot,
                                                   Asset::AssetID animatorAssetId,
                                                   AnimatorComponent& outAnimator);

[[nodiscard]] bool HydrateAnimatorFromControllerAsset(const Asset::AssetDatabase* assetDatabase,
                                                      const char* projectRoot,
                                                      AnimatorComponent& inOutAnimator,
                                                      bool onlyWhenEmpty = true);

} // namespace Genesis::Scene
