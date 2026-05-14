#pragma once

/// @file TerrainComponent.h
/// @brief Scene metadata for authored terrain entities.

#include <Genesis/Core/Types.h>

namespace Genesis::Scene
{

enum class TerrainType : u32
{
    Static = 0,
    Infinite = 1,
    Voxel = 2,
    VoxelInfinite = 3,
};

struct TerrainComponent
{
    TerrainType type = TerrainType::Static;
    f32         width = 1000.0f;
    f32         length = 1000.0f;
    f32         maxHeight = 100.0f;
    f32         lodDistance = 500.0f;
    i32         heightResolution = 512;
    i32         detailResolution = 256;
    f32         chunkSize = 256.0f;
    f32         viewDistance = 2000.0f;
    i32         lodLevels = 4;
    f32         voxelSize = 1.0f;
    i32         chunkResolution = 32;
    f32         streamingRadius = 1024.0f;
};

} // namespace Genesis::Scene