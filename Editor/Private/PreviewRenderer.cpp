/// @file PreviewRenderer.cpp
/// @brief Cached editor preview generation for material thumbnails.

#include <Genesis/Editor/PreviewRenderer.h>

#include <Genesis/Asset/AssetDatabase.h>
#include <Genesis/Renderer/Renderer.h>
#include <Genesis/Core/Containers/Span.h>
#include <Genesis/Scene/MaterialSource.h>
#include <Genesis/Scene/MaterialComponent.h>

#include <stb_image.h>

#include <algorithm>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <vector>

namespace Genesis::Editor
{

namespace
{
[[nodiscard]] Vec3 NormalizeSafe(const Vec3& v)
{
    const f32 lenSq = v.x * v.x + v.y * v.y + v.z * v.z;
    if (lenSq <= 1e-8f)
    {
        return Vec3(0.0f, 0.0f, 1.0f);
    }

    const f32 invLen = 1.0f / std::sqrt(lenSq);
    return Vec3(v.x * invLen, v.y * invLen, v.z * invLen);
}

[[nodiscard]] f32 Dot3(const Vec3& a, const Vec3& b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

[[nodiscard]] Vec3 Cross3(const Vec3& a, const Vec3& b)
{
    return Vec3(
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x);
}

[[nodiscard]] u8 FloatToByte(f32 value)
{
    const f32 clamped = std::clamp(value, 0.0f, 1.0f);
    return static_cast<u8>(clamped * 255.0f + 0.5f);
}

[[nodiscard]] u8 LinearToSrgbByte(f32 linear)
{
    const f32 clamped = std::clamp(linear, 0.0f, 1.0f);
    const f32 srgb = (clamped <= 0.0031308f)
        ? (12.92f * clamped)
        : (1.055f * std::pow(clamped, 1.0f / 2.4f) - 0.055f);
    return FloatToByte(srgb);
}

struct CpuTexture2D
{
    std::vector<u8> pixels{};
    u32 width = 0;
    u32 height = 0;
    bool valid = false;
};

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

[[nodiscard]] bool IsRasterTextureExtension(const char* path)
{
    if (path == nullptr || path[0] == '\0')
    {
        return false;
    }

    const char* dot = std::strrchr(path, '.');
    if (dot == nullptr)
    {
        return false;
    }

    return std::strcmp(dot, ".png") == 0
        || std::strcmp(dot, ".jpg") == 0
        || std::strcmp(dot, ".jpeg") == 0
        || std::strcmp(dot, ".tga") == 0
        || std::strcmp(dot, ".bmp") == 0;
}

[[nodiscard]] bool ResolveSourcePathAbsolute(const Asset::AssetDescriptor& descriptor,
                                             const char* projectRoot,
                                             char* outPath,
                                             usize outPathSize)
{
    if (outPath == nullptr || outPathSize == 0 || descriptor.sourcePath[0] == '\0')
    {
        return false;
    }

    if (IsAbsolutePath(descriptor.sourcePath) || projectRoot == nullptr || projectRoot[0] == '\0')
    {
        std::snprintf(outPath, outPathSize, "%s", descriptor.sourcePath);
    }
    else
    {
        std::snprintf(outPath, outPathSize, "%s/%s", projectRoot, descriptor.sourcePath);
    }

    for (char* p = outPath; *p != '\0'; ++p)
    {
        if (*p == '\\')
        {
            *p = '/';
        }
    }

    return true;
}

[[nodiscard]] bool LoadTextureFromAsset(const Asset::AssetDatabase* assetDatabase,
                                        const char* projectRoot,
                                        Asset::AssetID textureAssetId,
                                        CpuTexture2D& outTexture)
{
    outTexture = {};

    if (assetDatabase == nullptr || !textureAssetId.IsValid())
    {
        return false;
    }

    const Asset::AssetDescriptor* descriptor = assetDatabase->FindByID(textureAssetId);
    if (descriptor == nullptr || descriptor->sourcePath[0] == '\0')
    {
        return false;
    }

    char sourcePath[1024] = {};
    if (!ResolveSourcePathAbsolute(*descriptor, projectRoot, sourcePath, sizeof(sourcePath)))
    {
        return false;
    }

    if (!IsRasterTextureExtension(sourcePath) || !std::filesystem::exists(std::filesystem::path(sourcePath)))
    {
        return false;
    }

    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_uc* pixels = stbi_load(sourcePath, &width, &height, &channels, 4);
    if (pixels == nullptr || width <= 0 || height <= 0)
    {
        if (pixels != nullptr)
        {
            stbi_image_free(pixels);
        }
        return false;
    }

    const usize bytes = static_cast<usize>(width) * static_cast<usize>(height) * 4u;
    outTexture.pixels.resize(bytes);
    std::memcpy(outTexture.pixels.data(), pixels, bytes);
    outTexture.width = static_cast<u32>(width);
    outTexture.height = static_cast<u32>(height);
    outTexture.valid = true;

    stbi_image_free(pixels);
    return true;
}

[[nodiscard]] f32 RepeatWrap(f32 value)
{
    value = value - std::floor(value);
    if (value < 0.0f)
    {
        value += 1.0f;
    }
    return value;
}

[[nodiscard]] Vec2 ComputeMaterialUv(const Scene::MaterialComponent& material,
                                     f32 baseU,
                                     f32 baseV)
{
    Vec2 uv(
        baseU * material.uvTiling.x + material.uvOffset.x,
        baseV * material.uvTiling.y + material.uvOffset.y);

    const f32 rotation = material.uvRotationSpeed;
    if (std::abs(rotation) > 1e-6f)
    {
        const f32 c = std::cos(rotation);
        const f32 s = std::sin(rotation);
        const f32 centeredX = uv.x - 0.5f;
        const f32 centeredY = uv.y - 0.5f;

        uv.x = centeredX * c - centeredY * s + 0.5f;
        uv.y = centeredX * s + centeredY * c + 0.5f;
    }

    if (material.uvType == Scene::UVType::Repeat)
    {
        uv.x = RepeatWrap(uv.x);
        uv.y = RepeatWrap(uv.y);
    }
    else
    {
        uv.x = std::clamp(uv.x, 0.0f, 1.0f);
        uv.y = std::clamp(uv.y, 0.0f, 1.0f);
    }

    return uv;
}

[[nodiscard]] Vec3 SampleTextureRgb(const CpuTexture2D& texture, const Vec2& uv)
{
    if (!texture.valid || texture.width == 0 || texture.height == 0 || texture.pixels.empty())
    {
        return Vec3::One();
    }

    const f32 x = uv.x * static_cast<f32>(texture.width - 1u);
    const f32 y = uv.y * static_cast<f32>(texture.height - 1u);
    const u32 px = static_cast<u32>(std::clamp(x + 0.5f, 0.0f, static_cast<f32>(texture.width - 1u)));
    const u32 py = static_cast<u32>(std::clamp(y + 0.5f, 0.0f, static_cast<f32>(texture.height - 1u)));

    const usize offset = (static_cast<usize>(py) * static_cast<usize>(texture.width) + static_cast<usize>(px)) * 4u;
    return Vec3(
        static_cast<f32>(texture.pixels[offset + 0u]) / 255.0f,
        static_cast<f32>(texture.pixels[offset + 1u]) / 255.0f,
        static_cast<f32>(texture.pixels[offset + 2u]) / 255.0f);
}

[[nodiscard]] bool BuildPreviewPixelsFromMaterial(const Scene::MaterialComponent& material,
                                                  u32 previewSize,
                                                  const CpuTexture2D* albedoTexture,
                                                  const CpuTexture2D* normalTexture,
                                                  std::vector<u8>& outPixels)
{
    if (previewSize < 16u)
    {
        previewSize = 16u;
    }

    const bool hasAlbedoTexture = (albedoTexture != nullptr && albedoTexture->valid);
    const bool hasNormalTexture = (normalTexture != nullptr && normalTexture->valid);

    outPixels.clear();
    outPixels.resize(static_cast<usize>(previewSize) * static_cast<usize>(previewSize) * 4u, 0u);

    const Vec3 lightDir = NormalizeSafe(Vec3(0.5f, 0.65f, 0.55f));
    const Vec3 viewDir = Vec3(0.0f, 0.0f, 1.0f);
    const Vec3 halfDir = NormalizeSafe(Vec3(lightDir.x + viewDir.x, lightDir.y + viewDir.y, lightDir.z + viewDir.z));

    const Vec3 baseColor = Vec3(material.baseColor.x, material.baseColor.y, material.baseColor.z);
    const Vec3 emissiveColor = material.emissiveColor * material.emissiveIntensity;
    const f32 roughness = std::clamp(material.roughness, 0.02f, 1.0f);
    const f32 specularStrength = std::clamp(material.specular * (1.0f - (0.35f * material.metallic)), 0.0f, 1.0f);
    const f32 shininess = std::clamp(2.0f + ((1.0f - roughness) * (1.0f - roughness) * 120.0f), 2.0f, 128.0f);

    const f32 radius = 0.88f;
    const f32 invSize = 1.0f / static_cast<f32>(previewSize);

    for (u32 y = 0; y < previewSize; ++y)
    {
        for (u32 x = 0; x < previewSize; ++x)
        {
            const f32 px = ((static_cast<f32>(x) + 0.5f) * invSize) * 2.0f - 1.0f;
            const f32 py = (1.0f - (static_cast<f32>(y) + 0.5f) * invSize) * 2.0f - 1.0f;

            const f32 r2 = px * px + py * py;
            Vec3 litColor = Vec3(0.11f, 0.12f, 0.13f);
            f32 alpha = 1.0f;

            if (r2 <= radius * radius)
            {
                const f32 nz = std::sqrt(std::max(0.0f, radius * radius - r2)) / radius;
                const Vec3 geometricNormal = NormalizeSafe(Vec3(px / radius, py / radius, nz));

                const f32 baseU = 0.5f + std::atan2(geometricNormal.x, geometricNormal.z) * (0.5f / Genesis::kPi);
                const f32 baseV = 0.5f - std::asin(std::clamp(geometricNormal.y, -1.0f, 1.0f)) / Genesis::kPi;
                const Vec2 uv = ComputeMaterialUv(material, baseU, baseV);

                Vec3 albedo = baseColor;
                if (hasAlbedoTexture)
                {
                    const Vec3 sampledAlbedo = SampleTextureRgb(*albedoTexture, uv);
                    albedo = Vec3(
                        sampledAlbedo.x * baseColor.x,
                        sampledAlbedo.y * baseColor.y,
                        sampledAlbedo.z * baseColor.z);
                }

                Vec3 normal = geometricNormal;
                if (hasNormalTexture)
                {
                    const Vec3 sampledNormal = SampleTextureRgb(*normalTexture, uv);
                    Vec3 tangentNormal(
                        sampledNormal.x * 2.0f - 1.0f,
                        sampledNormal.y * 2.0f - 1.0f,
                        sampledNormal.z * 2.0f - 1.0f);
                    tangentNormal = NormalizeSafe(tangentNormal);

                    Vec3 tangent = NormalizeSafe(Vec3(geometricNormal.z, 0.0f, -geometricNormal.x));
                    if (std::abs(geometricNormal.y) > 0.98f)
                    {
                        tangent = Vec3(1.0f, 0.0f, 0.0f);
                    }
                    const Vec3 bitangent = NormalizeSafe(Cross3(geometricNormal, tangent));
                    const f32 normalIntensity = std::clamp(material.normalMapIntensity, 0.0f, 2.0f);

                    const Vec3 mappedNormal = NormalizeSafe(Vec3(
                        tangent.x * tangentNormal.x * normalIntensity
                            + bitangent.x * tangentNormal.y * normalIntensity
                            + geometricNormal.x * tangentNormal.z,
                        tangent.y * tangentNormal.x * normalIntensity
                            + bitangent.y * tangentNormal.y * normalIntensity
                            + geometricNormal.y * tangentNormal.z,
                        tangent.z * tangentNormal.x * normalIntensity
                            + bitangent.z * tangentNormal.y * normalIntensity
                            + geometricNormal.z * tangentNormal.z));

                    normal = NormalizeSafe(Vec3(
                        geometricNormal.x * (1.0f - std::clamp(normalIntensity, 0.0f, 1.0f))
                            + mappedNormal.x * std::clamp(normalIntensity, 0.0f, 1.0f),
                        geometricNormal.y * (1.0f - std::clamp(normalIntensity, 0.0f, 1.0f))
                            + mappedNormal.y * std::clamp(normalIntensity, 0.0f, 1.0f),
                        geometricNormal.z * (1.0f - std::clamp(normalIntensity, 0.0f, 1.0f))
                            + mappedNormal.z * std::clamp(normalIntensity, 0.0f, 1.0f)));
                }

                const f32 ndotl = std::max(0.0f, Dot3(normal, lightDir));
                const f32 ndoth = std::max(0.0f, Dot3(normal, halfDir));

                const f32 ambient = 0.18f;
                const f32 diffuse = ambient + 0.82f * ndotl;
                const f32 specularScale = (0.15f + specularStrength * 0.85f) * (1.0f - 0.45f * roughness);
                const f32 specular = std::pow(ndoth, shininess) * specularScale;

                litColor = (albedo * diffuse) + Vec3(specular, specular, specular) + emissiveColor * 0.35f;

                const f32 rim = std::pow(1.0f - std::max(0.0f, Dot3(normal, viewDir)), 2.2f);
                litColor += Vec3(0.05f, 0.05f, 0.05f) * rim;
            }
            else
            {
                const f32 dist = std::sqrt(r2);
                const f32 feather = std::clamp((dist - radius) * 42.0f, 0.0f, 1.0f);
                alpha = 1.0f - feather;
            }

            const usize pixelOffset = (static_cast<usize>(y) * static_cast<usize>(previewSize) + static_cast<usize>(x)) * 4u;
            outPixels[pixelOffset + 0u] = LinearToSrgbByte(litColor.x);
            outPixels[pixelOffset + 1u] = LinearToSrgbByte(litColor.y);
            outPixels[pixelOffset + 2u] = LinearToSrgbByte(litColor.z);
            outPixels[pixelOffset + 3u] = FloatToByte(alpha);
        }
    }

    return true;
}

} // namespace

void PreviewRenderer::Configure(Render::Renderer* renderer,
                                const Asset::AssetDatabase* assetDatabase,
                                const char* projectRoot)
{
    const char* nextProjectRoot = (projectRoot != nullptr) ? projectRoot : "";
    const bool contextChanged = (m_renderer != renderer)
        || (m_assetDatabase != assetDatabase)
        || (std::strcmp(m_projectRoot, nextProjectRoot) != 0);

    if (contextChanged)
    {
        InvalidateAll();
    }

    m_renderer = renderer;
    m_assetDatabase = assetDatabase;
    std::snprintf(m_projectRoot, sizeof(m_projectRoot), "%s", nextProjectRoot);
}

bool PreviewRenderer::IsConfigured() const
{
    return m_renderer != nullptr && m_assetDatabase != nullptr && m_projectRoot[0] != '\0';
}

void PreviewRenderer::InvalidateAll()
{
    m_materialPreviewCache.clear();
    m_defaultMaterialPreview = {};
    m_defaultMaterialPreviewSize = 0;
}

void PreviewRenderer::Invalidate(Asset::AssetID assetId)
{
    if (!assetId.IsValid())
    {
        return;
    }

    m_materialPreviewCache.erase(BuildAssetKey(assetId));
}

void* PreviewRenderer::GetMaterialPreviewTexture(Asset::AssetID materialAssetId,
                                                 u32 previewSize)
{
    if (!materialAssetId.IsValid() || !IsConfigured())
    {
        return nullptr;
    }

    const u64 key = BuildAssetKey(materialAssetId);
    const auto cached = m_materialPreviewCache.find(key);
    if (cached != m_materialPreviewCache.end())
    {
        return cached->second.valid ? cached->second.textureId : nullptr;
    }

    if (m_materialPreviewCache.size() >= kMaxMaterialPreviewCacheEntries)
    {
        return nullptr;
    }

    std::vector<u8> pixels;
    if (!BuildMaterialPreviewPixels(materialAssetId, previewSize, pixels))
    {
        m_materialPreviewCache.emplace(key, PreviewCacheEntry{});
        return nullptr;
    }

    u32 textureSlot = 0;
    void* textureId = nullptr;
    if (!m_renderer->RegisterRuntimeTextureRgba8ImGui(
            Span<const u8>(pixels.data(), pixels.size()),
            previewSize,
            previewSize,
            textureSlot,
            textureId,
            false)
        || textureId == nullptr)
    {
        m_materialPreviewCache.emplace(key, PreviewCacheEntry{});
        return nullptr;
    }

    PreviewCacheEntry entry{};
    entry.textureId = textureId;
    entry.valid = true;
    m_materialPreviewCache.emplace(key, entry);
    return textureId;
}

void* PreviewRenderer::GetDefaultMaterialPreviewTexture(u32 previewSize)
{
    if (!IsConfigured())
    {
        return nullptr;
    }

    if (previewSize < 16u)
    {
        previewSize = 16u;
    }

    if (m_defaultMaterialPreview.valid
        && m_defaultMaterialPreview.textureId != nullptr
        && m_defaultMaterialPreviewSize == previewSize)
    {
        return m_defaultMaterialPreview.textureId;
    }

    Scene::MaterialComponent material{};
    material.baseColor = Vec4(0.78f, 0.78f, 0.78f, 1.0f);
    material.roughness = 0.55f;
    material.specular = 0.5f;
    material.metallic = 0.0f;
    material.emissiveColor = Vec3(0.0f, 0.0f, 0.0f);
    material.emissiveIntensity = 0.0f;

    std::vector<u8> pixels;
    if (!BuildPreviewPixelsFromMaterial(material, previewSize, nullptr, nullptr, pixels))
    {
        m_defaultMaterialPreview = {};
        m_defaultMaterialPreviewSize = 0;
        return nullptr;
    }

    u32 textureSlot = 0;
    void* textureId = nullptr;
    if (!m_renderer->RegisterRuntimeTextureRgba8ImGui(
            Span<const u8>(pixels.data(), pixels.size()),
            previewSize,
            previewSize,
            textureSlot,
            textureId,
            false)
        || textureId == nullptr)
    {
        m_defaultMaterialPreview = {};
        m_defaultMaterialPreviewSize = 0;
        return nullptr;
    }

    m_defaultMaterialPreview.textureId = textureId;
    m_defaultMaterialPreview.valid = true;
    m_defaultMaterialPreviewSize = previewSize;
    return textureId;
}

u64 PreviewRenderer::BuildAssetKey(Asset::AssetID assetId)
{
    return assetId.high ^ (assetId.low + 0x9e3779b97f4a7c15ull + (assetId.high << 6ull) + (assetId.high >> 2ull));
}

bool PreviewRenderer::BuildMaterialPreviewPixels(Asset::AssetID materialAssetId,
                                                 u32 previewSize,
                                                 std::vector<u8>& outPixels) const
{
    if (previewSize < 16u)
    {
        previewSize = 16u;
    }

    Scene::MaterialComponent material{};
    if (!Scene::LoadMaterialFromAsset(m_assetDatabase, m_projectRoot, materialAssetId, material))
    {
        return false;
    }

    CpuTexture2D albedoTexture{};
    const bool hasAlbedoTexture = LoadTextureFromAsset(
        m_assetDatabase,
        m_projectRoot,
        material.albedoTextureAssetId,
        albedoTexture);

    CpuTexture2D normalTexture{};
    const bool hasNormalTexture = LoadTextureFromAsset(
        m_assetDatabase,
        m_projectRoot,
        material.normalTextureAssetId,
        normalTexture);

    return BuildPreviewPixelsFromMaterial(
        material,
        previewSize,
        hasAlbedoTexture ? &albedoTexture : nullptr,
        hasNormalTexture ? &normalTexture : nullptr,
        outPixels);
}

} // namespace Genesis::Editor
