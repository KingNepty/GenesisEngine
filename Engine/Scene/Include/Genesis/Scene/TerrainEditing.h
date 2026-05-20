#pragma once

/// @file TerrainEditing.h
/// @brief Brush-based CPU heightmap editing helpers for terrain authoring.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/Mat4x4.h>
#include <Genesis/Core/Math/Ray.h>
#include <Genesis/Scene/TerrainComponent.h>
#include <Genesis/Scene/TerrainInteraction.h>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <limits>

namespace Genesis::ECS
{
class Registry;
}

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
    using RecordPixelBeforeEditFn = void (*)(void* userData,
                                             TerrainComponent& terrain,
                                             u32 pixelIndex,
                                             const glm::vec4& currentWeight);

    glm::vec3 worldPosition{};
    u32 centerX = 0;
    u32 centerZ = 0;

    f32 radius = 25.0f;
    f32 strength = 0.5f;

    BrushShape brushShape = BrushShape::Circle;
    BrushFalloff brushFalloff = BrushFalloff::Smooth;

    f32 deltaTime = 1.0f / 60.0f;
    u32 layerIndex = 0;

    RecordPixelBeforeEditFn recordPixelBeforeEdit = nullptr;
    void* recordPixelBeforeEditUserData = nullptr;
};

struct FoliageBrushContext
{
    using RecordInstanceFn = void (*)(void* userData, const FoliageInstance& instance);

    FoliagePlacementMode mode = FoliagePlacementMode::Paint;

    glm::vec3 worldPosition{};
    glm::vec3 worldNormal = glm::vec3(0.0f, 1.0f, 0.0f);
    Ray surfaceRay{};
    bool useSurfaceRayProjection = false;

    float brushRadius = 8.0f;
    float brushStrength = 1.0f;
    float density = 1.0f;

    uint32_t selectedFoliageType = std::numeric_limits<uint32_t>::max();

    float deltaTime = 1.0f / 60.0f;
    u64 strokeId = 0ull;

    RecordInstanceFn recordInstanceAdded = nullptr;
    RecordInstanceFn recordInstanceRemoved = nullptr;
    void* recordInstanceUserData = nullptr;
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
[[nodiscard]] bool CanPlaceFoliageInstance(const ECS::Registry& scene,
                                           const TerrainComponent& foliageOwner,
                                           const Mat4x4& foliageOwnerWorldMatrix,
                                           const FoliageType& type,
                                           const FoliageSurfaceHit& hit,
                                           uint32_t selectedFoliageType);
void ApplyFoliageBrush(ECS::Registry& scene,
                       TerrainComponent& foliageOwner,
                       const Mat4x4& foliageOwnerWorldMatrix,
                       const FoliageBrushContext& context);

} // namespace Genesis::Scene
