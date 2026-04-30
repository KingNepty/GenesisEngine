#pragma once

/// @file AssetDragDropPayload.h
/// @brief Shared drag-drop payload for logical editor assets.

#include <Genesis/Asset/AssetID.h>
#include <Genesis/Asset/GenaFormat.h>

namespace Genesis::Editor
{

static constexpr const char* kAssetDragDropPayloadType = "GEN_ASSET_PAYLOAD";

struct AssetDragDropPayload
{
    Asset::AssetID       assetId = {};
    Asset::GenaAssetType assetType = Asset::GenaAssetType::Unknown;
    char                 runtimePath[512] = {};
    char                 sourcePath[512] = {};
};

[[nodiscard]] inline bool IsSpawnableAssetType(Asset::GenaAssetType type)
{
    switch (type)
    {
        case Asset::GenaAssetType::Mesh:
        case Asset::GenaAssetType::Material:
        case Asset::GenaAssetType::Scene:
        case Asset::GenaAssetType::Animation:
        case Asset::GenaAssetType::Animator:
            return true;
        default:
            return false;
    }
}

} // namespace Genesis::Editor
