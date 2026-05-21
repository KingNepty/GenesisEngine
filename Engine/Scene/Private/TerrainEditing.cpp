/// @file TerrainEditing.cpp
/// @brief Brush-based CPU heightmap editing helpers for terrain authoring.

#include <Genesis/Scene/TerrainEditing.h>

#include <Genesis/Core/Math/Vec3.h>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/noise.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

#include <tracy/Tracy.hpp>

namespace Genesis::Scene
{

namespace
{

struct TerrainBrushRegion
{
    u32 minX = 0;
    u32 maxX = 0;
    u32 minZ = 0;
    u32 maxZ = 0;
    bool valid = false;
};

[[nodiscard]] static Vec3 BuildTerrainSamplePosition(const TerrainComponent& terrain, u32 sampleX, u32 sampleZ)
{
    const f32 denom = static_cast<f32>(terrain.heightResolution - 1u);
    const f32 u = static_cast<f32>(sampleX) / denom;
    const f32 v = static_cast<f32>(sampleZ) / denom;
    return Vec3(
        u * terrain.width,
        terrain.GetWorldHeight(sampleX, sampleZ),
        v * terrain.length);
}

[[nodiscard]] static glm::vec3 ResolveBrushCenter(const TerrainComponent& terrain,
                                                  const TerrainBrushContext& context)
{
    glm::vec3 center = context.worldPosition;
    if (!std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(center.z))
    {
        const u32 clampedCenterX = std::min(context.centerX, terrain.heightResolution - 1u);
        const u32 clampedCenterZ = std::min(context.centerZ, terrain.heightResolution - 1u);
        center = BuildTerrainSamplePosition(terrain, clampedCenterX, clampedCenterZ).Glm();
    }

    return center;
}

[[nodiscard]] static TerrainBrushRegion ComputeBrushRegion(const TerrainComponent& terrain,
                                                           const TerrainBrushContext& context,
                                                           const glm::vec3& brushCenter)
{
    TerrainBrushRegion region{};
    if (!terrain.IsValid() || terrain.heightResolution < 2u)
    {
        return region;
    }

    const f32 safeRadius = std::max(context.radius, 0.001f);
    const f32 sampleSpacingX = std::max(terrain.width, 0.001f) / static_cast<f32>(terrain.heightResolution - 1u);
    const f32 sampleSpacingZ = std::max(terrain.length, 0.001f) / static_cast<f32>(terrain.heightResolution - 1u);
    const i32 maxSampleIndex = static_cast<i32>(terrain.heightResolution - 1u);

    const i32 minX = static_cast<i32>(std::floor((brushCenter.x - safeRadius) / sampleSpacingX));
    const i32 maxX = static_cast<i32>(std::ceil((brushCenter.x + safeRadius) / sampleSpacingX));
    const i32 minZ = static_cast<i32>(std::floor((brushCenter.z - safeRadius) / sampleSpacingZ));
    const i32 maxZ = static_cast<i32>(std::ceil((brushCenter.z + safeRadius) / sampleSpacingZ));

    region.minX = static_cast<u32>(std::clamp(minX, 0, maxSampleIndex));
    region.maxX = static_cast<u32>(std::clamp(maxX, 0, maxSampleIndex));
    region.minZ = static_cast<u32>(std::clamp(minZ, 0, maxSampleIndex));
    region.maxZ = static_cast<u32>(std::clamp(maxZ, 0, maxSampleIndex));
    region.valid = region.minX <= region.maxX && region.minZ <= region.maxZ;
    return region;
}

[[nodiscard]] static f32 ComputeBrushInfluence(const TerrainBrushContext& context,
                                               const glm::vec3& brushCenter,
                                               const Vec3& samplePosition)
{
    const f32 safeRadius = std::max(context.radius, 0.001f);

    f32 normalizedDistance = 0.0f;
    switch (context.brushShape)
    {
        case BrushShape::Square:
        {
            const glm::vec2 delta = glm::abs(glm::vec2(samplePosition.x, samplePosition.z) - glm::vec2(brushCenter.x, brushCenter.z));
            normalizedDistance = std::max(delta.x, delta.y) / safeRadius;
            break;
        }
        case BrushShape::AlphaTexture:
        case BrushShape::Circle:
        default:
        {
            const f32 distance = glm::length(glm::vec2(samplePosition.x, samplePosition.z) - glm::vec2(brushCenter.x, brushCenter.z));
            normalizedDistance = distance / safeRadius;
            break;
        }
    }

    if (normalizedDistance > 1.0f)
    {
        return 0.0f;
    }

    return ComputeBrushFalloff(normalizedDistance, context.brushFalloff);
}

[[nodiscard]] static f32 NormalizeWorldHeight(const TerrainComponent& terrain, f32 worldHeight)
{
    return glm::clamp(worldHeight / std::max(terrain.maxHeight, 0.001f), -1.0f, 1.0f);
}

[[nodiscard]] static f32 BuildNoiseSample(const TerrainBrushContext& context, const Vec3& samplePosition)
{
    const f32 safeNoiseScale = std::max(context.noiseScale, 0.001f);
    const f32 seedX = static_cast<f32>((context.noiseSeed & 0xFFFFu) ^ 0x45D9u) * 0.0009765625f;
    const f32 seedY = static_cast<f32>(((context.noiseSeed >> 16u) & 0xFFFFu) ^ 0x9E37u) * 0.0009765625f;
    const glm::vec2 noiseCoord = glm::vec2(samplePosition.x, samplePosition.z) / safeNoiseScale + glm::vec2(seedX, seedY);
    return glm::perlin(noiseCoord);
}

[[nodiscard]] static f32 ApplyNoiseMode(f32 noise, TerrainNoiseMode mode)
{
    switch (mode)
    {
        case TerrainNoiseMode::RaiseOnly:
            return std::fabs(noise);
        case TerrainNoiseMode::LowerOnly:
            return -std::fabs(noise);
        case TerrainNoiseMode::Both:
        default:
            return noise;
    }
}

[[nodiscard]] static bool HeightsDiffer(f32 lhs, f32 rhs)
{
    return std::fabs(lhs - rhs) > 1e-6f;
}

static void RecordTerrainSampleBeforeEdit(const TerrainBrushContext& context,
                                          TerrainComponent& terrain,
                                          u32 index,
                                          f32 currentHeight)
{
    if (context.recordSampleBeforeEdit == nullptr)
    {
        return;
    }

    context.recordSampleBeforeEdit(
        context.recordSampleBeforeEditUserData,
        terrain,
        index,
        currentHeight);
}

[[nodiscard]] static bool ApplySmoothBrush(TerrainComponent& terrain,
                                           const TerrainBrushContext& context,
                                           const TerrainBrushRegion& region,
                                           const glm::vec3& brushCenter)
{
    const u32 iterations = std::max(context.smoothIterations, 1u);
    const i32 kernelRadius = 1;
    const i32 expansion = kernelRadius * static_cast<i32>(iterations);
    const i32 maxSampleIndex = static_cast<i32>(terrain.heightResolution - 1u);

    const u32 expandedMinX = static_cast<u32>(std::clamp(static_cast<i32>(region.minX) - expansion, 0, maxSampleIndex));
    const u32 expandedMaxX = static_cast<u32>(std::clamp(static_cast<i32>(region.maxX) + expansion, 0, maxSampleIndex));
    const u32 expandedMinZ = static_cast<u32>(std::clamp(static_cast<i32>(region.minZ) - expansion, 0, maxSampleIndex));
    const u32 expandedMaxZ = static_cast<u32>(std::clamp(static_cast<i32>(region.maxZ) + expansion, 0, maxSampleIndex));

    const u32 localWidth = expandedMaxX - expandedMinX + 1u;
    const u32 localHeight = expandedMaxZ - expandedMinZ + 1u;
    const usize localSampleCount = static_cast<usize>(localWidth) * static_cast<usize>(localHeight);

    std::vector<f32> source(localSampleCount, 0.0f);
    for (u32 z = expandedMinZ; z <= expandedMaxZ; ++z)
    {
        for (u32 x = expandedMinX; x <= expandedMaxX; ++x)
        {
            const usize localIndex = static_cast<usize>(z - expandedMinZ) * localWidth + (x - expandedMinX);
            source[localIndex] = terrain.GetHeight(x, z);
        }
    }

    std::vector<f32> working = source;
    std::vector<f32> next = source;

    for (u32 iteration = 0; iteration < iterations; ++iteration)
    {
        next = working;
        for (u32 z = region.minZ; z <= region.maxZ; ++z)
        {
            for (u32 x = region.minX; x <= region.maxX; ++x)
            {
                const Vec3 samplePosition = BuildTerrainSamplePosition(terrain, x, z);
                const f32 falloff = ComputeBrushInfluence(context, brushCenter, samplePosition);
                if (falloff <= 0.001f)
                {
                    continue;
                }

                const usize localIndex = static_cast<usize>(z - expandedMinZ) * localWidth + (x - expandedMinX);

                f32 accumulatedHeight = 0.0f;
                u32 sampleCount = 0u;
                for (i32 offsetZ = -kernelRadius; offsetZ <= kernelRadius; ++offsetZ)
                {
                    for (i32 offsetX = -kernelRadius; offsetX <= kernelRadius; ++offsetX)
                    {
                        const i32 neighborX = std::clamp(static_cast<i32>(x) + offsetX, static_cast<i32>(expandedMinX), static_cast<i32>(expandedMaxX));
                        const i32 neighborZ = std::clamp(static_cast<i32>(z) + offsetZ, static_cast<i32>(expandedMinZ), static_cast<i32>(expandedMaxZ));
                        const usize neighborIndex = static_cast<usize>(neighborZ - static_cast<i32>(expandedMinZ)) * localWidth
                            + static_cast<usize>(neighborX - static_cast<i32>(expandedMinX));
                        accumulatedHeight += working[neighborIndex];
                        ++sampleCount;
                    }
                }

                if (sampleCount == 0u)
                {
                    continue;
                }

                const f32 averageHeight = accumulatedHeight / static_cast<f32>(sampleCount);
                const f32 currentHeight = working[localIndex];
                const f32 blendAlpha = glm::clamp(falloff * std::max(context.strength, 0.0f) * 2.0f, 0.0f, 1.0f);
                next[localIndex] = glm::clamp(currentHeight + (averageHeight - currentHeight) * blendAlpha, -1.0f, 1.0f);
            }
        }

        working.swap(next);
    }

    bool changed = false;
    for (u32 z = region.minZ; z <= region.maxZ; ++z)
    {
        for (u32 x = region.minX; x <= region.maxX; ++x)
        {
            const usize terrainIndex = static_cast<usize>(terrain.GetIndex(x, z));
            const usize localIndex = static_cast<usize>(z - expandedMinZ) * localWidth + (x - expandedMinX);
            const f32 newHeight = glm::clamp(working[localIndex], -1.0f, 1.0f);
            const f32 currentHeight = terrain.heightData[terrainIndex];
            if (!HeightsDiffer(currentHeight, newHeight))
            {
                continue;
            }

            RecordTerrainSampleBeforeEdit(context, terrain, static_cast<u32>(terrainIndex), currentHeight);
            terrain.heightData[terrainIndex] = newHeight;
            changed = true;
        }
    }

    return changed;
}

} // namespace

f32 ComputeBrushFalloff(f32 normalizedDistance, BrushFalloff falloff)
{
    if (normalizedDistance >= 1.0f)
    {
        return 0.0f;
    }

    const f32 clampedDistance = glm::clamp(normalizedDistance, 0.0f, 1.0f);
    switch (falloff)
    {
        case BrushFalloff::Linear:
            return 1.0f - clampedDistance;
        case BrushFalloff::Constant:
            return 1.0f;
        case BrushFalloff::Smooth:
        default:
            return 1.0f - glm::smoothstep(0.0f, 1.0f, clampedDistance);
    }
}

void ApplyTerrainBrush(TerrainComponent& terrain,
                       TerrainBuildTool tool,
                       const TerrainBrushContext& context)
{
    ZoneScopedN("Terrain/ApplyBrush");

    if (!terrain.IsValid() || terrain.heightResolution < 2u || context.radius <= 0.0f)
    {
        return;
    }

    const glm::vec3 brushCenter = ResolveBrushCenter(terrain, context);
    const TerrainBrushRegion region = ComputeBrushRegion(terrain, context, brushCenter);
    if (!region.valid)
    {
        return;
    }

    bool changed = false;

    if (tool == TerrainBuildTool::Smooth)
    {
        changed = ApplySmoothBrush(terrain, context, region, brushCenter);
    }
    else
    {
        const f32 safeStrength = std::max(context.strength, 0.0f);
        const f32 safeDeltaTime = std::max(context.deltaTime, 0.0f);
        const f32 flattenTarget = NormalizeWorldHeight(terrain, context.flattenTargetHeight);
        const f32 noiseAmplitude = std::max(context.noiseStrength, 0.0f) / std::max(terrain.maxHeight, 0.001f);

        for (u32 z = region.minZ; z <= region.maxZ; ++z)
        {
            for (u32 x = region.minX; x <= region.maxX; ++x)
            {
                const Vec3 samplePosition = BuildTerrainSamplePosition(terrain, x, z);
                const f32 falloff = ComputeBrushInfluence(context, brushCenter, samplePosition);
                if (falloff <= 0.001f)
                {
                    continue;
                }

                const usize index = static_cast<usize>(terrain.GetIndex(x, z));
                const f32 currentHeight = terrain.heightData[index];
                f32 newHeight = currentHeight;

                switch (tool)
                {
                    case TerrainBuildTool::Sculpt:
                    {
                        const f32 direction = context.invert ? -1.0f : 1.0f;
                        const f32 delta = falloff * safeStrength * safeDeltaTime * direction;
                        newHeight = currentHeight + delta;
                        break;
                    }
                    case TerrainBuildTool::Flatten:
                    {
                        const bool allowRaise = context.flattenMode != TerrainFlattenMode::LowerOnly;
                        const bool allowLower = context.flattenMode != TerrainFlattenMode::RaiseOnly;
                        const bool shouldRaise = flattenTarget > currentHeight;
                        const bool shouldLower = flattenTarget < currentHeight;
                        if ((shouldRaise && !allowRaise) || (shouldLower && !allowLower))
                        {
                            continue;
                        }

                        const f32 blendAlpha = glm::clamp(falloff * safeStrength, 0.0f, 1.0f);
                        newHeight = currentHeight + (flattenTarget - currentHeight) * blendAlpha;
                        break;
                    }
                    case TerrainBuildTool::Noise:
                    {
                        const f32 noise = ApplyNoiseMode(BuildNoiseSample(context, samplePosition), context.noiseMode);
                        newHeight = currentHeight + noise * noiseAmplitude * safeStrength * falloff;
                        break;
                    }
                    case TerrainBuildTool::Smooth:
                    default:
                        continue;
                }

                newHeight = glm::clamp(newHeight, -1.0f, 1.0f);
                if (!HeightsDiffer(currentHeight, newHeight))
                {
                    continue;
                }

                RecordTerrainSampleBeforeEdit(context, terrain, static_cast<u32>(index), currentHeight);
                terrain.heightData[index] = newHeight;
                changed = true;
            }
        }
    }

    if (changed)
    {
        MarkChunksDirty(terrain, region.minX, region.minZ, region.maxX, region.maxZ);
        const u32 splatResolution = std::max(terrain.splatMapResolution, 1u);
        const u32 maxSplat = splatResolution - 1u;
        const f32 heightDenom = static_cast<f32>(std::max(terrain.heightResolution, 2u) - 1u);
        const auto toSplat = [&](u32 sample)
        {
            const f32 uv = static_cast<f32>(sample) / heightDenom;
            return static_cast<u32>(std::clamp(
                static_cast<i32>(std::lround(uv * static_cast<f32>(maxSplat))),
                0,
                static_cast<i32>(maxSplat)));
        };
        MarkTerrainAutoLayerWeightsDirtyRegion(
            terrain,
            toSplat(region.minX),
            toSplat(region.minZ),
            toSplat(region.maxX),
            toSplat(region.maxZ));
    }
}

} // namespace Genesis::Scene
