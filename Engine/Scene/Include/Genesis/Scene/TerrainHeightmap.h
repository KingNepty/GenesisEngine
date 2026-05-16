#pragma once

/// @file TerrainHeightmap.h
/// @brief Heightmap import, export, and procedural base generation helpers.

#include <Genesis/Core/Types.h>
#include <Genesis/Scene/TerrainComponent.h>

#include <filesystem>
#include <vector>

namespace Genesis::Scene
{

enum class TerrainBaseHeightMode : u8
{
    Flat = 0,
    Noise,
};

enum class NoiseType : u8
{
    Perlin = 0,
    Simplex,
    Value,
};

struct TerrainNoiseSettings
{
    NoiseType type = NoiseType::Perlin;

    u32 seed = 12345u;

    f32 frequency = 0.01f;
    u32 octaves = 4u;
    f32 lacunarity = 2.0f;
    f32 persistence = 0.5f;

    f32 heightScale = 0.25f;
    f32 heightOffset = 0.0f;

    bool normalize = true;
};

struct TerrainHeightmapImportSettings
{
    std::filesystem::path filePath{};

    bool resizeToTerrainResolution = true;

    bool flipX = false;
    bool flipZ = false;

    bool invert = false;

    f32 heightScale = 1.0f;
    f32 heightOffset = 0.0f;

    bool normalize = true;
};

struct TerrainHeightmapExportSettings
{
    std::filesystem::path filePath{};

    bool normalize = false;
    bool invert = false;

    bool flipX = false;
    bool flipZ = false;
};

[[nodiscard]] f32 SampleHeightmapBilinear(const std::vector<f32>& source,
                                          u32 sourceWidth,
                                          u32 sourceHeight,
                                          f32 u,
                                          f32 v);

void GenerateNoiseHeightmap(TerrainComponent& terrain,
                            const TerrainNoiseSettings& settings);

[[nodiscard]] bool ImportTerrainHeightmap(TerrainComponent& terrain,
                                          const TerrainHeightmapImportSettings& settings);

[[nodiscard]] bool ExportTerrainHeightmap(const TerrainComponent& terrain,
                                          const TerrainHeightmapExportSettings& settings);

} // namespace Genesis::Scene
