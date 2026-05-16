/// @file TerrainHeightmap.cpp
/// @brief Heightmap import, export, and procedural base generation helpers.

#include <Genesis/Scene/TerrainHeightmap.h>

#include <Genesis/Core/Log/Log.h>

#include <glm/common.hpp>
#include <glm/gtc/noise.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <string>

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable: 4505)
#endif
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

namespace Genesis::Scene
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Scene;

[[nodiscard]] static bool HasSupportedImportExtension(const std::filesystem::path& path)
{
    std::string extension = path.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return extension == ".png"
        || extension == ".jpg"
        || extension == ".jpeg"
        || extension == ".bmp"
        || extension == ".tga";
}

[[nodiscard]] static bool HasPngExtension(const std::filesystem::path& path)
{
    std::string extension = path.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return extension == ".png";
}

[[nodiscard]] static bool ValidateTerrainForHeightmap(TerrainComponent& terrain)
{
    if (terrain.heightResolution <= 1u)
    {
        return false;
    }

    const usize sampleCount = static_cast<usize>(terrain.GetSampleCount());
    if (terrain.heightData.size() != sampleCount)
    {
        terrain.heightData.assign(sampleCount, 0.0f);
    }

    return terrain.IsValid();
}

[[nodiscard]] static bool ValidateTerrainForExport(const TerrainComponent& terrain)
{
    return terrain.heightResolution > 1u
        && terrain.heightData.size() == static_cast<usize>(terrain.GetSampleCount());
}

[[nodiscard]] static f32 HashToUnitFloat(u32 value)
{
    value ^= value >> 16u;
    value *= 0x7FEB352Du;
    value ^= value >> 15u;
    value *= 0x846CA68Bu;
    value ^= value >> 16u;
    return static_cast<f32>(value & 0x00FFFFFFu) / static_cast<f32>(0x01000000u);
}

[[nodiscard]] static f32 ValueAtLattice(i32 x, i32 z, u32 seed)
{
    const u32 ux = static_cast<u32>(x);
    const u32 uz = static_cast<u32>(z);
    const u32 hash = seed
        ^ (ux * 0x9E3779B9u)
        ^ (uz * 0x85EBCA6Bu)
        ^ ((ux + uz) * 0xC2B2AE35u);
    return HashToUnitFloat(hash) * 2.0f - 1.0f;
}

[[nodiscard]] static f32 SmoothStep(f32 value)
{
    const f32 t = glm::clamp(value, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

[[nodiscard]] static f32 ValueNoise2D(f32 x, f32 z, u32 seed)
{
    const i32 x0 = static_cast<i32>(std::floor(x));
    const i32 z0 = static_cast<i32>(std::floor(z));
    const i32 x1 = x0 + 1;
    const i32 z1 = z0 + 1;

    const f32 tx = SmoothStep(x - static_cast<f32>(x0));
    const f32 tz = SmoothStep(z - static_cast<f32>(z0));

    const f32 h00 = ValueAtLattice(x0, z0, seed);
    const f32 h10 = ValueAtLattice(x1, z0, seed);
    const f32 h01 = ValueAtLattice(x0, z1, seed);
    const f32 h11 = ValueAtLattice(x1, z1, seed);

    const f32 hx0 = h00 + (h10 - h00) * tx;
    const f32 hx1 = h01 + (h11 - h01) * tx;
    return hx0 + (hx1 - hx0) * tz;
}

[[nodiscard]] static f32 BuildNoiseSample(NoiseType type, f32 x, f32 z, u32 seed)
{
    const f32 seedX = static_cast<f32>((seed & 0xFFFFu) ^ 0x45D9u) * 0.0009765625f;
    const f32 seedZ = static_cast<f32>(((seed >> 16u) & 0xFFFFu) ^ 0x9E37u) * 0.0009765625f;
    const glm::vec2 coord(x + seedX, z + seedZ);

    switch (type)
    {
        case NoiseType::Simplex:
            return glm::simplex(coord);
        case NoiseType::Value:
            return ValueNoise2D(x + seedX, z + seedZ, seed);
        case NoiseType::Perlin:
        default:
            return glm::perlin(coord);
    }
}

static void NormalizeOrClamp(std::vector<f32>& values, bool normalize)
{
    if (values.empty())
    {
        return;
    }

    if (normalize)
    {
        f32 minValue = std::numeric_limits<f32>::max();
        f32 maxValue = std::numeric_limits<f32>::lowest();
        for (f32 value : values)
        {
            if (std::isfinite(value))
            {
                minValue = std::min(minValue, value);
                maxValue = std::max(maxValue, value);
            }
        }

        const f32 range = maxValue - minValue;
        if (minValue != std::numeric_limits<f32>::max() && range > 1e-6f)
        {
            for (f32& value : values)
            {
                value = glm::clamp((value - minValue) / range, 0.0f, 1.0f);
            }
            return;
        }
    }

    for (f32& value : values)
    {
        value = glm::clamp(std::isfinite(value) ? value : 0.0f, 0.0f, 1.0f);
    }
}

[[nodiscard]] static f32 ReadGrayscalePixel(const stbi_uc* pixels,
                                            int channels,
                                            usize pixelIndex)
{
    const stbi_uc* pixel = pixels + pixelIndex * static_cast<usize>(channels);
    if (channels <= 1)
    {
        return static_cast<f32>(pixel[0]) / 255.0f;
    }

    const f32 r = static_cast<f32>(pixel[0]) / 255.0f;
    const f32 g = static_cast<f32>(pixel[1]) / 255.0f;
    const f32 b = static_cast<f32>(pixel[2]) / 255.0f;
    return r * 0.2126f + g * 0.7152f + b * 0.0722f;
}

} // namespace

f32 SampleHeightmapBilinear(const std::vector<f32>& source,
                            u32 sourceWidth,
                            u32 sourceHeight,
                            f32 u,
                            f32 v)
{
    if (sourceWidth == 0u || sourceHeight == 0u || source.empty())
    {
        return 0.0f;
    }

    const usize requiredCount = static_cast<usize>(sourceWidth) * static_cast<usize>(sourceHeight);
    if (source.size() < requiredCount)
    {
        return 0.0f;
    }

    const f32 clampedU = glm::clamp(u, 0.0f, 1.0f);
    const f32 clampedV = glm::clamp(v, 0.0f, 1.0f);
    const f32 x = clampedU * static_cast<f32>(sourceWidth - 1u);
    const f32 z = clampedV * static_cast<f32>(sourceHeight - 1u);

    const u32 x0 = static_cast<u32>(std::floor(x));
    const u32 z0 = static_cast<u32>(std::floor(z));
    const u32 x1 = std::min(x0 + 1u, sourceWidth - 1u);
    const u32 z1 = std::min(z0 + 1u, sourceHeight - 1u);

    const f32 tx = x - static_cast<f32>(x0);
    const f32 tz = z - static_cast<f32>(z0);

    const f32 h00 = source[static_cast<usize>(z0) * sourceWidth + x0];
    const f32 h10 = source[static_cast<usize>(z0) * sourceWidth + x1];
    const f32 h01 = source[static_cast<usize>(z1) * sourceWidth + x0];
    const f32 h11 = source[static_cast<usize>(z1) * sourceWidth + x1];

    const f32 hx0 = h00 + (h10 - h00) * tx;
    const f32 hx1 = h01 + (h11 - h01) * tx;
    return hx0 + (hx1 - hx0) * tz;
}

void GenerateNoiseHeightmap(TerrainComponent& terrain,
                            const TerrainNoiseSettings& settings)
{
    if (!ValidateTerrainForHeightmap(terrain))
    {
        GEN_LOG_WARN(kLogCategory, "Noise heightmap generation failed: terrain is not initialized.");
        return;
    }

    const u32 resolution = terrain.heightResolution;
    std::vector<f32> rawHeights(static_cast<usize>(terrain.GetSampleCount()), 0.0f);

    const u32 octaves = std::max(settings.octaves, 1u);
    const f32 baseFrequency = std::max(settings.frequency, 0.000001f);
    const f32 lacunarity = std::max(settings.lacunarity, 0.000001f);
    const f32 persistence = std::max(settings.persistence, 0.0f);

    for (u32 z = 0; z < resolution; ++z)
    {
        for (u32 x = 0; x < resolution; ++x)
        {
            const f32 denom = static_cast<f32>(resolution - 1u);
            const f32 sampleX = (static_cast<f32>(x) / denom) * std::max(terrain.width, 0.001f);
            const f32 sampleZ = (static_cast<f32>(z) / denom) * std::max(terrain.length, 0.001f);
            f32 amplitude = 1.0f;
            f32 frequency = baseFrequency;
            f32 accumulated = 0.0f;
            f32 amplitudeSum = 0.0f;

            for (u32 octave = 0; octave < octaves; ++octave)
            {
                accumulated += BuildNoiseSample(
                    settings.type,
                    sampleX * frequency,
                    sampleZ * frequency,
                    settings.seed + octave * 1013u) * amplitude;
                amplitudeSum += amplitude;
                amplitude *= persistence;
                frequency *= lacunarity;
            }

            const f32 raw = (amplitudeSum > 1e-6f) ? (accumulated / amplitudeSum) : 0.0f;
            rawHeights[static_cast<usize>(z) * resolution + x] = settings.normalize
                ? raw
                : raw * 0.5f + 0.5f;
        }
    }

    if (settings.normalize)
    {
        NormalizeOrClamp(rawHeights, true);
    }

    for (f32& height : rawHeights)
    {
        height = height * settings.heightScale + settings.heightOffset;
    }
    NormalizeOrClamp(rawHeights, false);

    terrain.heightData.swap(rawHeights);
    MarkAllChunksDirty(terrain);
    GEN_LOG_INFO(kLogCategory, "Noise heightmap generated.");
}

bool ImportTerrainHeightmap(TerrainComponent& terrain,
                            const TerrainHeightmapImportSettings& settings)
{
    if (settings.filePath.empty())
    {
        GEN_LOG_WARN(kLogCategory, "Heightmap import failed: missing file path.");
        return false;
    }

    if (!HasSupportedImportExtension(settings.filePath))
    {
        GEN_LOG_WARN(kLogCategory, "Heightmap import failed: unsupported image format.");
        return false;
    }

    if (!ValidateTerrainForHeightmap(terrain))
    {
        GEN_LOG_WARN(kLogCategory, "Heightmap import failed: terrain is not initialized.");
        return false;
    }

    int imageWidth = 0;
    int imageHeight = 0;
    int imageChannels = 0;
    stbi_uc* pixels = stbi_load(settings.filePath.string().c_str(), &imageWidth, &imageHeight, &imageChannels, 0);
    if (pixels == nullptr || imageWidth <= 0 || imageHeight <= 0 || imageChannels <= 0)
    {
        if (pixels != nullptr)
        {
            stbi_image_free(pixels);
        }
        GEN_LOG_WARN(kLogCategory, "Heightmap import failed: image failed to load.");
        return false;
    }

    const u32 sourceWidth = static_cast<u32>(imageWidth);
    const u32 sourceHeight = static_cast<u32>(imageHeight);
    std::vector<f32> sourceHeights(static_cast<usize>(sourceWidth) * static_cast<usize>(sourceHeight), 0.0f);
    for (u32 z = 0; z < sourceHeight; ++z)
    {
        for (u32 x = 0; x < sourceWidth; ++x)
        {
            const usize index = static_cast<usize>(z) * sourceWidth + x;
            sourceHeights[index] = ReadGrayscalePixel(pixels, imageChannels, index);
        }
    }
    stbi_image_free(pixels);

    const u32 targetResolution = terrain.heightResolution;
    if (!settings.resizeToTerrainResolution
        && (sourceWidth != targetResolution || sourceHeight != targetResolution))
    {
        GEN_LOG_WARN(kLogCategory, "Heightmap import failed: image resolution does not match terrain resolution.");
        return false;
    }

    std::vector<f32> importedHeights(static_cast<usize>(terrain.GetSampleCount()), 0.0f);
    const f32 denom = static_cast<f32>(targetResolution - 1u);
    for (u32 z = 0; z < targetResolution; ++z)
    {
        for (u32 x = 0; x < targetResolution; ++x)
        {
            f32 u = static_cast<f32>(x) / denom;
            f32 v = static_cast<f32>(z) / denom;
            if (settings.flipX)
            {
                u = 1.0f - u;
            }
            if (settings.flipZ)
            {
                v = 1.0f - v;
            }

            f32 height = SampleHeightmapBilinear(sourceHeights, sourceWidth, sourceHeight, u, v);
            if (settings.invert)
            {
                height = 1.0f - height;
            }
            height = height * settings.heightScale + settings.heightOffset;
            importedHeights[static_cast<usize>(z) * targetResolution + x] = height;
        }
    }

    NormalizeOrClamp(importedHeights, settings.normalize);
    terrain.heightData.swap(importedHeights);
    MarkAllChunksDirty(terrain);
    GEN_LOG_INFO(kLogCategory, "Heightmap import completed.");
    return true;
}

bool ExportTerrainHeightmap(const TerrainComponent& terrain,
                            const TerrainHeightmapExportSettings& settings)
{
    if (settings.filePath.empty())
    {
        GEN_LOG_WARN(kLogCategory, "Heightmap export failed: missing file path.");
        return false;
    }

    if (!HasPngExtension(settings.filePath))
    {
        GEN_LOG_WARN(kLogCategory, "Heightmap export failed: unsupported image format.");
        return false;
    }

    if (!ValidateTerrainForExport(terrain))
    {
        GEN_LOG_WARN(kLogCategory, "Heightmap export failed: terrain height data is invalid.");
        return false;
    }

    const u32 resolution = terrain.heightResolution;
    std::vector<f32> heights = terrain.heightData;
    NormalizeOrClamp(heights, settings.normalize);

    std::vector<u8> pixels(static_cast<usize>(resolution) * static_cast<usize>(resolution), 0u);
    for (u32 z = 0; z < resolution; ++z)
    {
        for (u32 x = 0; x < resolution; ++x)
        {
            const u32 sourceX = settings.flipX ? (resolution - 1u - x) : x;
            const u32 sourceZ = settings.flipZ ? (resolution - 1u - z) : z;
            const usize sourceIndex = static_cast<usize>(sourceZ) * resolution + sourceX;
            f32 height = glm::clamp(heights[sourceIndex], 0.0f, 1.0f);
            if (settings.invert)
            {
                height = 1.0f - height;
            }

            pixels[static_cast<usize>(z) * resolution + x] =
                static_cast<u8>(glm::clamp(height * 255.0f + 0.5f, 0.0f, 255.0f));
        }
    }

    const int writeResult = stbi_write_png(
        settings.filePath.string().c_str(),
        static_cast<int>(resolution),
        static_cast<int>(resolution),
        1,
        pixels.data(),
        static_cast<int>(resolution));
    if (writeResult == 0)
    {
        GEN_LOG_WARN(kLogCategory, "Heightmap export failed: image write failed.");
        return false;
    }

    GEN_LOG_INFO(kLogCategory, "Heightmap export completed.");
    return true;
}

} // namespace Genesis::Scene
