#pragma once

/// @file PreviewRenderer.h
/// @brief Cached editor preview generation for material thumbnails.

#include <Genesis/Core/Types.h>
#include <Genesis/Asset/AssetID.h>

#include <unordered_map>
#include <vector>

namespace Genesis::Asset
{
class AssetDatabase;
}

namespace Genesis::Render
{
class Renderer;
}

namespace Genesis::Editor
{

class PreviewRenderer
{
public:
    PreviewRenderer() = default;
    ~PreviewRenderer() = default;

    PreviewRenderer(const PreviewRenderer&) = delete;
    PreviewRenderer& operator=(const PreviewRenderer&) = delete;

    void Configure(Render::Renderer* renderer,
                   const Asset::AssetDatabase* assetDatabase,
                   const char* projectRoot);

    [[nodiscard]] bool IsConfigured() const;

    void InvalidateAll();
    void Invalidate(Asset::AssetID assetId);

    [[nodiscard]] void* GetMaterialPreviewTexture(Asset::AssetID materialAssetId,
                                                  u32 previewSize = 128u);

    [[nodiscard]] void* GetMeshPreviewTexture(Asset::AssetID meshAssetId,
                                              u32 previewSize = 128u);

    [[nodiscard]] void* GetDefaultMaterialPreviewTexture(u32 previewSize = 128u);

private:
    struct PreviewCacheEntry
    {
        void* textureId = nullptr;
        bool valid = false;
    };

    [[nodiscard]] static u64 BuildAssetKey(Asset::AssetID assetId);
    [[nodiscard]] bool BuildMaterialPreviewPixels(Asset::AssetID materialAssetId,
                                                  u32 previewSize,
                                                  std::vector<u8>& outPixels) const;
    [[nodiscard]] bool BuildMeshPreviewPixels(Asset::AssetID meshAssetId,
                                              u32 previewSize,
                                              std::vector<u8>& outPixels) const;

    static constexpr u32 kMaxMaterialPreviewCacheEntries = 256;
    static constexpr u32 kMaxMeshPreviewCacheEntries = 256;

    Render::Renderer* m_renderer = nullptr;
    const Asset::AssetDatabase* m_assetDatabase = nullptr;
    char m_projectRoot[512] = {};
    std::unordered_map<u64, PreviewCacheEntry> m_materialPreviewCache{};
    std::unordered_map<u64, PreviewCacheEntry> m_meshPreviewCache{};
    PreviewCacheEntry m_defaultMaterialPreview{};
    u32 m_defaultMaterialPreviewSize = 0;
};

} // namespace Genesis::Editor
