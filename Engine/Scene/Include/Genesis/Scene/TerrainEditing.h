#pragma once

/// @file TerrainEditing.h
/// @brief Brush-based CPU heightmap editing helpers for terrain authoring.

#include <Genesis/Core/Types.h>
#include <Genesis/Scene/TerrainComponent.h>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

namespace Genesis::Scene
{

enum class BrushShape : u8
{
    Circle = 0,
    Square,
    AlphaTexture,
};

enum class BrushFalloff : u8
{
    Smooth = 0,
    Linear,
    Constant,
};

enum class TerrainBuildTool : u8
{
    Sculpt = 0,
    Smooth,
    Flatten,
    Noise,
};

enum class TerrainFlattenMode : u8
{
    Both = 0,
    RaiseOnly,
    LowerOnly,
};

enum class TerrainNoiseMode : u8
{
    Both = 0,
    RaiseOnly,
    LowerOnly,
};

struct TerrainBrushContext
{
    using RecordSampleBeforeEditFn = void (*)(void* userData,
                                              TerrainComponent& terrain,
                                              u32 index,
                                              f32 currentHeight);

    glm::vec3 worldPosition{};

    u32 centerX = 0;
    u32 centerZ = 0;

    f32 radius = 25.0f;
    f32 strength = 0.5f;

    BrushShape brushShape = BrushShape::Circle;
    BrushFalloff brushFalloff = BrushFalloff::Smooth;

    bool invert = false;

    f32 deltaTime = 1.0f / 60.0f;
    u32 smoothIterations = 1;

    f32 flattenTargetHeight = 0.0f;
    TerrainFlattenMode flattenMode = TerrainFlattenMode::Both;

    f32 noiseScale = 20.0f;
    f32 noiseStrength = 10.0f;
    TerrainNoiseMode noiseMode = TerrainNoiseMode::Both;
    u32 noiseSeed = 12345u;

    RecordSampleBeforeEditFn recordSampleBeforeEdit = nullptr;
    void* recordSampleBeforeEditUserData = nullptr;
};

struct TerrainPaintBrushContext
{
    glm::vec3 worldPosition{};
    u32 centerX = 0;
    u32 centerZ = 0;

    f32 radius = 25.0f;
    f32 strength = 0.5f;

    BrushShape brushShape = BrushShape::Circle;
    BrushFalloff brushFalloff = BrushFalloff::Smooth;

    f32 deltaTime = 1.0f / 60.0f;
    u32 layerIndex = 0;
};

[[nodiscard]] f32 ComputeBrushFalloff(f32 normalizedDistance, BrushFalloff falloff);
[[nodiscard]] glm::ivec2 WorldToSplatCoordinate(const TerrainComponent& terrain,
                                                const glm::vec3& worldPosition);

void ApplyTerrainBrush(TerrainComponent& terrain,
                       TerrainBuildTool tool,
                       const TerrainBrushContext& context);
void ApplyTerrainLayerPaintBrush(TerrainComponent& terrain,
                                 const TerrainPaintBrushContext& context);
void ApplyTerrainPaintBrush(TerrainComponent& terrain,
                            const TerrainPaintBrushContext& context);

} // namespace Genesis::Scene
