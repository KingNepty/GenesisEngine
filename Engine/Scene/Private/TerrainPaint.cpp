/// @file TerrainPaint.cpp
/// @brief Terrain paint layer and weightmap data management helpers.

#include <Genesis/Scene/TerrainEditing.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace Genesis::Scene
{

namespace
{

constexpr f32 kMinWeightSum = 1e-6f;

[[nodiscard]] bool IsUsedLayer(const TerrainComponent& terrain, u32 layerIndex)
{
    return layerIndex < terrain.paintLayerUsed.size() && terrain.paintLayerUsed[layerIndex];
}

[[nodiscard]] u32 CountUsedLayers(const TerrainComponent& terrain)
{
    u32 usedCount = 0u;
    for (bool used : terrain.paintLayerUsed)
    {
        usedCount += used ? 1u : 0u;
    }

    return usedCount;
}

[[nodiscard]] int FindFirstUsedLayer(const TerrainComponent& terrain)
{
    for (u32 layerIndex = 0u; layerIndex < static_cast<u32>(TerrainComponent::MaxPaintLayers); ++layerIndex)
    {
        if (terrain.paintLayerUsed[layerIndex])
        {
            return static_cast<int>(layerIndex);
        }
    }

    return -1;
}

[[nodiscard]] u32 FindFirstUnusedLayer(const TerrainComponent& terrain)
{
    for (u32 layerIndex = 0u; layerIndex < static_cast<u32>(TerrainComponent::MaxPaintLayers); ++layerIndex)
    {
        if (!terrain.paintLayerUsed[layerIndex])
        {
            return layerIndex;
        }
    }

    return static_cast<u32>(TerrainComponent::MaxPaintLayers);
}

void AssignFixedLayerMappings(TerrainComponent& terrain)
{
    for (u32 layerIndex = 0u; layerIndex < static_cast<u32>(TerrainComponent::MaxPaintLayers); ++layerIndex)
    {
        terrain.paintLayers[layerIndex].weightmapIndex = 0u;
        terrain.paintLayers[layerIndex].channelIndex = layerIndex;
    }
}

[[nodiscard]] f32 GetWeightChannel(const glm::vec4& value, u32 channel)
{
    switch (channel)
    {
        case 0u: return value.x;
        case 1u: return value.y;
        case 2u: return value.z;
        case 3u: return value.w;
        default: return 0.0f;
    }
}

void SetWeightChannel(glm::vec4& value, u32 channel, f32 weight)
{
    switch (channel)
    {
        case 0u:
            value.x = weight;
            break;
        case 1u:
            value.y = weight;
            break;
        case 2u:
            value.z = weight;
            break;
        case 3u:
            value.w = weight;
            break;
        default:
            break;
    }
}

void ClampSelectedPaintLayer(TerrainComponent& terrain)
{
    if (terrain.selectedPaintLayer >= 0
        && static_cast<u32>(terrain.selectedPaintLayer) < static_cast<u32>(TerrainComponent::MaxPaintLayers)
        && IsUsedLayer(terrain, static_cast<u32>(terrain.selectedPaintLayer)))
    {
        return;
    }

    terrain.selectedPaintLayer = FindFirstUsedLayer(terrain);
}

[[nodiscard]] TerrainWeightmap* GetPrimaryWeightmap(TerrainComponent& terrain)
{
    if (terrain.weightmaps.empty())
    {
        return nullptr;
    }

    return &terrain.weightmaps[0];
}

void EnsurePrimaryWeightmapStorage(TerrainComponent& terrain)
{
    terrain.splatMapResolution = std::max(terrain.splatMapResolution, 1u);
    const u32 resolution = terrain.splatMapResolution;
    const usize texelCount = static_cast<usize>(resolution) * static_cast<usize>(resolution);

    if (terrain.weightmaps.empty())
    {
        terrain.weightmaps.resize(1u);
    }
    else if (terrain.weightmaps.size() > 1u)
    {
        terrain.weightmaps.resize(1u);
    }

    TerrainWeightmap& weightmap = terrain.weightmaps[0];
    if (weightmap.resolution != resolution || weightmap.weights.size() != texelCount)
    {
        std::vector<glm::vec4> resizedWeights(texelCount, glm::vec4(1.0f, 0.0f, 0.0f, 0.0f));

        if (!weightmap.weights.empty() && weightmap.resolution > 0u)
        {
            const u32 oldResolution = weightmap.resolution;
            for (u32 z = 0u; z < resolution; ++z)
            {
                const u32 srcZ = (oldResolution > 1u && resolution > 1u)
                    ? static_cast<u32>(std::lround(
                        static_cast<f32>(z) * static_cast<f32>(oldResolution - 1u) / static_cast<f32>(resolution - 1u)))
                    : 0u;
                for (u32 x = 0u; x < resolution; ++x)
                {
                    const u32 srcX = (oldResolution > 1u && resolution > 1u)
                        ? static_cast<u32>(std::lround(
                            static_cast<f32>(x) * static_cast<f32>(oldResolution - 1u) / static_cast<f32>(resolution - 1u)))
                        : 0u;

                    const usize dstIndex = static_cast<usize>(z) * static_cast<usize>(resolution) + static_cast<usize>(x);
                    const usize srcIndex = static_cast<usize>(srcZ) * static_cast<usize>(oldResolution) + static_cast<usize>(srcX);
                    if (srcIndex < weightmap.weights.size())
                    {
                        resizedWeights[dstIndex] = weightmap.weights[srcIndex];
                    }
                }
            }
        }

        weightmap.resolution = resolution;
        weightmap.weights.swap(resizedWeights);
        weightmap.gpuTexture = Asset::AssetHandleBase::Invalid();
        weightmap.dirty = true;
    }
}

[[nodiscard]] glm::vec3 WeightmapPixelToWorld(const TerrainComponent& terrain,
                                              u32 resolution,
                                              i32 x,
                                              i32 z)
{
    const f32 safeWidth = std::max(terrain.width, 0.001f);
    const f32 safeLength = std::max(terrain.length, 0.001f);
    const f32 denom = static_cast<f32>(std::max(resolution, 1u) - 1u);
    const f32 u = (denom > 0.0f) ? static_cast<f32>(x) / denom : 0.0f;
    const f32 v = (denom > 0.0f) ? static_cast<f32>(z) / denom : 0.0f;

    return glm::vec3(u * safeWidth, 0.0f, v * safeLength);
}

[[nodiscard]] f32 ComputeBrushDistance(const TerrainPaintBrushContext& context,
                                       const glm::vec3& brushCenter,
                                       const glm::vec3& sampleWorld)
{
    const glm::vec2 brushCenter2 = glm::vec2(brushCenter.x, brushCenter.z);
    const glm::vec2 sample2 = glm::vec2(sampleWorld.x, sampleWorld.z);
    const glm::vec2 delta = sample2 - brushCenter2;

    switch (context.brushShape)
    {
        case BrushShape::Square:
            return std::max(std::fabs(delta.x), std::fabs(delta.y));
        case BrushShape::AlphaTexture:
        case BrushShape::Circle:
        default:
            return std::sqrt(delta.x * delta.x + delta.y * delta.y);
    }
}

void NormalizeWeightmap(TerrainComponent& terrain)
{
    TerrainWeightmap* weightmap = GetPrimaryWeightmap(terrain);
    if (weightmap == nullptr)
    {
        return;
    }

    for (glm::vec4& pixel : weightmap->weights)
    {
        NormalizeTerrainWeightPixel(terrain, pixel);
    }

    weightmap->dirty = true;
}

} // namespace

bool AddTerrainPaintLayer(TerrainComponent& terrain, const TerrainPaintLayer& layer)
{
    EnsureTerrainSplatMaps(terrain);

    const u32 usedLayerCount = CountUsedLayers(terrain);
    if (usedLayerCount >= TerrainComponent::MaxPaintLayers)
    {
        ClampSelectedPaintLayer(terrain);
        return false;
    }

    const u32 slotIndex = (usedLayerCount == 0u) ? 0u : FindFirstUnusedLayer(terrain);
    if (slotIndex >= static_cast<u32>(TerrainComponent::MaxPaintLayers))
    {
        ClampSelectedPaintLayer(terrain);
        return false;
    }

    TerrainPaintLayer sanitizedLayer = layer;
    if (sanitizedLayer.name.empty())
    {
        sanitizedLayer.name = "Layer";
    }
    sanitizedLayer.tiling = std::max(sanitizedLayer.tiling, 0.01f);
    sanitizedLayer.weightmapIndex = 0u;
    sanitizedLayer.channelIndex = slotIndex;

    terrain.paintLayers[slotIndex] = std::move(sanitizedLayer);
    terrain.paintLayerUsed[slotIndex] = true;

    TerrainWeightmap* weightmap = GetPrimaryWeightmap(terrain);
    if (weightmap != nullptr)
    {
        if (usedLayerCount == 0u)
        {
            for (glm::vec4& pixel : weightmap->weights)
            {
                pixel = glm::vec4(1.0f, 0.0f, 0.0f, 0.0f);
            }
            weightmap->dirty = true;
        }
        else
        {
            NormalizeWeightmap(terrain);
        }
    }

    SelectTerrainPaintLayer(terrain, static_cast<int>(slotIndex));
    return true;
}

bool RemoveTerrainPaintLayer(TerrainComponent& terrain, u32 layerIndex)
{
    if (layerIndex >= static_cast<u32>(TerrainComponent::MaxPaintLayers)
        || !IsUsedLayer(terrain, layerIndex))
    {
        ClampSelectedPaintLayer(terrain);
        return false;
    }

    const u32 usedLayerCount = CountUsedLayers(terrain);
    if (layerIndex == 0u && usedLayerCount > 1u)
    {
        ClampSelectedPaintLayer(terrain);
        return false;
    }

    terrain.paintLayers[layerIndex] = TerrainPaintLayer{};
    terrain.paintLayers[layerIndex].weightmapIndex = 0u;
    terrain.paintLayers[layerIndex].channelIndex = layerIndex;
    terrain.paintLayerUsed[layerIndex] = false;

    TerrainWeightmap* weightmap = GetPrimaryWeightmap(terrain);
    if (weightmap != nullptr)
    {
        for (glm::vec4& pixel : weightmap->weights)
        {
            SetWeightChannel(pixel, layerIndex, 0.0f);
            NormalizeTerrainWeightPixel(terrain, pixel);
        }

        weightmap->dirty = true;
    }

    if (terrain.selectedPaintLayer == static_cast<int>(layerIndex))
    {
        terrain.selectedPaintLayer = -1;
    }
    ClampSelectedPaintLayer(terrain);
    return true;
}

void MoveTerrainPaintLayer(TerrainComponent& terrain, u32 fromIndex, u32 toIndex)
{
    if (fromIndex >= static_cast<u32>(TerrainComponent::MaxPaintLayers)
        || toIndex >= static_cast<u32>(TerrainComponent::MaxPaintLayers)
        || fromIndex == toIndex)
    {
        return;
    }

    std::swap(terrain.paintLayers[fromIndex], terrain.paintLayers[toIndex]);
    std::swap(terrain.paintLayerUsed[fromIndex], terrain.paintLayerUsed[toIndex]);
    AssignFixedLayerMappings(terrain);

    if (terrain.selectedPaintLayer == static_cast<int>(fromIndex))
    {
        terrain.selectedPaintLayer = static_cast<int>(toIndex);
    }
    else if (terrain.selectedPaintLayer == static_cast<int>(toIndex))
    {
        terrain.selectedPaintLayer = static_cast<int>(fromIndex);
    }

    NormalizeWeightmap(terrain);
    ClampSelectedPaintLayer(terrain);
}

void SelectTerrainPaintLayer(TerrainComponent& terrain, int layerIndex)
{
    if (layerIndex < 0
        || static_cast<u32>(layerIndex) >= static_cast<u32>(TerrainComponent::MaxPaintLayers)
        || !IsUsedLayer(terrain, static_cast<u32>(layerIndex)))
    {
        terrain.selectedPaintLayer = -1;
        return;
    }

    terrain.selectedPaintLayer = layerIndex;
}

void InitializeTerrainWeightmaps(TerrainComponent& terrain)
{
    terrain.splatMapResolution = std::max(terrain.splatMapResolution, 1u);
    const u32 resolution = terrain.splatMapResolution;
    const usize texelCount = static_cast<usize>(resolution) * static_cast<usize>(resolution);

    terrain.weightmaps.resize(1u);
    TerrainWeightmap& weightmap = terrain.weightmaps[0];
    weightmap.resolution = resolution;
    weightmap.weights.assign(texelCount, glm::vec4(1.0f, 0.0f, 0.0f, 0.0f));
    weightmap.gpuTexture = Asset::AssetHandleBase::Invalid();
    weightmap.dirty = true;

    AssignFixedLayerMappings(terrain);
    ClampSelectedPaintLayer(terrain);
}

void EnsureTerrainSplatMaps(TerrainComponent& terrain)
{
    EnsurePrimaryWeightmapStorage(terrain);
    AssignFixedLayerMappings(terrain);

    ClampSelectedPaintLayer(terrain);
}

void InitializeTerrainSplatMap(TerrainComponent& terrain)
{
    InitializeTerrainWeightmaps(terrain);
}

void NormalizeTerrainWeightPixel(TerrainComponent& terrain, glm::vec4& pixel)
{
    pixel.x = std::clamp(pixel.x, 0.0f, 1.0f);
    pixel.y = std::clamp(pixel.y, 0.0f, 1.0f);
    pixel.z = std::clamp(pixel.z, 0.0f, 1.0f);
    pixel.w = std::clamp(pixel.w, 0.0f, 1.0f);

    for (u32 layerIndex = 0u; layerIndex < static_cast<u32>(TerrainComponent::MaxPaintLayers); ++layerIndex)
    {
        if (!terrain.paintLayerUsed[layerIndex])
        {
            SetWeightChannel(pixel, layerIndex, 0.0f);
        }
    }

    f32 usedSum = 0.0f;
    for (u32 layerIndex = 0u; layerIndex < static_cast<u32>(TerrainComponent::MaxPaintLayers); ++layerIndex)
    {
        if (!terrain.paintLayerUsed[layerIndex])
        {
            continue;
        }

        usedSum += GetWeightChannel(pixel, layerIndex);
    }

    if (usedSum <= kMinWeightSum)
    {
        pixel = glm::vec4(1.0f, 0.0f, 0.0f, 0.0f);
        return;
    }

    const f32 invSum = 1.0f / usedSum;
    for (u32 layerIndex = 0u; layerIndex < static_cast<u32>(TerrainComponent::MaxPaintLayers); ++layerIndex)
    {
        if (!terrain.paintLayerUsed[layerIndex])
        {
            SetWeightChannel(pixel, layerIndex, 0.0f);
            continue;
        }

        SetWeightChannel(pixel, layerIndex, GetWeightChannel(pixel, layerIndex) * invSum);
    }
}

void NormalizeSplatWeight(glm::vec4& weight)
{
    weight.x = std::clamp(weight.x, 0.0f, 1.0f);
    weight.y = std::clamp(weight.y, 0.0f, 1.0f);
    weight.z = std::clamp(weight.z, 0.0f, 1.0f);
    weight.w = std::clamp(weight.w, 0.0f, 1.0f);

    const f32 total = weight.x + weight.y + weight.z + weight.w;
    if (total <= kMinWeightSum)
    {
        weight = glm::vec4(1.0f, 0.0f, 0.0f, 0.0f);
        return;
    }

    const f32 inv = 1.0f / total;
    weight *= inv;
}

void NormalizeAllSplatWeights(TerrainComponent& terrain)
{
    EnsureTerrainSplatMaps(terrain);
    NormalizeWeightmap(terrain);
}

glm::ivec2 WorldToSplatCoordinate(const TerrainComponent& terrain, const glm::vec3& worldPosition)
{
    const i32 maxIndex = static_cast<i32>(std::max(terrain.splatMapResolution, 1u) - 1u);
    if (maxIndex <= 0)
    {
        return glm::ivec2(0, 0);
    }

    const f32 safeWidth = std::max(terrain.width, 0.001f);
    const f32 safeLength = std::max(terrain.length, 0.001f);
    const f32 u = std::clamp(worldPosition.x / safeWidth, 0.0f, 1.0f);
    const f32 v = std::clamp(worldPosition.z / safeLength, 0.0f, 1.0f);
    const i32 x = static_cast<i32>(std::lround(u * static_cast<f32>(maxIndex)));
    const i32 z = static_cast<i32>(std::lround(v * static_cast<f32>(maxIndex)));

    return glm::ivec2(
        std::clamp(x, 0, maxIndex),
        std::clamp(z, 0, maxIndex));
}

void ApplyTerrainLayerPaintBrush(TerrainComponent& terrain, const TerrainPaintBrushContext& context)
{
    if (!terrain.IsValid() || context.radius <= 0.0f)
    {
        return;
    }

    EnsureTerrainSplatMaps(terrain);

    const u32 layerIndex = context.layerIndex;
    if (layerIndex >= static_cast<u32>(TerrainComponent::MaxPaintLayers)
        || !IsUsedLayer(terrain, layerIndex))
    {
        return;
    }

    TerrainPaintLayer& selectedLayer = terrain.paintLayers[layerIndex];
    if (selectedLayer.locked || !selectedLayer.visible)
    {
        return;
    }

    if (selectedLayer.weightmapIndex != 0u)
    {
        return;
    }

    TerrainWeightmap* weightmap = GetPrimaryWeightmap(terrain);
    if (weightmap == nullptr || weightmap->resolution == 0u)
    {
        return;
    }

    const u32 resolution = weightmap->resolution;
    const usize texelCount = static_cast<usize>(resolution) * static_cast<usize>(resolution);
    if (weightmap->weights.size() != texelCount)
    {
        return;
    }

    const f32 safeRadius = std::max(context.radius, 0.001f);
    const f32 paintStrength = std::clamp(context.strength, 0.0f, 1.0f);
    const f32 dt = std::max(context.deltaTime, 0.0f);
    if (paintStrength <= 0.0f || dt <= 0.0f)
    {
        return;
    }

    const glm::ivec2 center = WorldToSplatCoordinate(terrain, context.worldPosition);
    const f32 pixelsPerUnitX = static_cast<f32>(std::max(resolution, 1u) - 1u) / std::max(terrain.width, 0.001f);
    const f32 pixelsPerUnitZ = static_cast<f32>(std::max(resolution, 1u) - 1u) / std::max(terrain.length, 0.001f);
    const i32 radiusX = static_cast<i32>(std::ceil(safeRadius * pixelsPerUnitX));
    const i32 radiusZ = static_cast<i32>(std::ceil(safeRadius * pixelsPerUnitZ));
    const i32 maxIndex = static_cast<i32>(resolution - 1u);

    const i32 minX = std::clamp(center.x - std::max(radiusX, 1), 0, maxIndex);
    const i32 maxX = std::clamp(center.x + std::max(radiusX, 1), 0, maxIndex);
    const i32 minZ = std::clamp(center.y - std::max(radiusZ, 1), 0, maxIndex);
    const i32 maxZ = std::clamp(center.y + std::max(radiusZ, 1), 0, maxIndex);

    bool changed = false;
    constexpr f32 kChangeEpsilon = 1e-6f;

    for (i32 z = minZ; z <= maxZ; ++z)
    {
        for (i32 x = minX; x <= maxX; ++x)
        {
            const glm::vec3 sampleWorld = WeightmapPixelToWorld(terrain, resolution, x, z);
            const f32 distance = ComputeBrushDistance(context, context.worldPosition, sampleWorld);
            if (distance > safeRadius)
            {
                continue;
            }

            const f32 normalizedDistance = std::clamp(distance / safeRadius, 0.0f, 1.0f);
            const f32 falloff = ComputeBrushFalloff(normalizedDistance, context.brushFalloff);
            if (falloff <= 0.0f)
            {
                continue;
            }

            const f32 amount = std::max(paintStrength * falloff * dt, 0.0f);
            if (amount <= 0.0f)
            {
                continue;
            }

            const usize texelIndex = static_cast<usize>(z) * static_cast<usize>(resolution) + static_cast<usize>(x);
            glm::vec4 pixel = weightmap->weights[texelIndex];
            const glm::vec4 before = pixel;

            const u32 selectedChannel = selectedLayer.channelIndex;
            f32 selectedBefore = GetWeightChannel(pixel, selectedChannel);
            f32 selectedAfter = std::clamp(selectedBefore + amount, 0.0f, 1.0f);
            SetWeightChannel(pixel, selectedChannel, selectedAfter);

            const f32 selectedDelta = std::max(selectedAfter - selectedBefore, 0.0f);
            if (selectedDelta > 0.0f)
            {
                f32 reducibleTotal = 0.0f;
                for (u32 otherLayerIndex = 0u; otherLayerIndex < static_cast<u32>(TerrainComponent::MaxPaintLayers); ++otherLayerIndex)
                {
                    if (!terrain.paintLayerUsed[otherLayerIndex] || otherLayerIndex == layerIndex)
                    {
                        continue;
                    }

                    const TerrainPaintLayer& otherLayer = terrain.paintLayers[otherLayerIndex];
                    if (otherLayer.locked || !otherLayer.visible)
                    {
                        continue;
                    }

                    reducibleTotal += GetWeightChannel(pixel, otherLayer.channelIndex);
                }

                if (reducibleTotal > kMinWeightSum)
                {
                    const f32 reductionScale = std::min(selectedDelta / reducibleTotal, 1.0f);
                    for (u32 otherLayerIndex = 0u; otherLayerIndex < static_cast<u32>(TerrainComponent::MaxPaintLayers); ++otherLayerIndex)
                    {
                        if (!terrain.paintLayerUsed[otherLayerIndex] || otherLayerIndex == layerIndex)
                        {
                            continue;
                        }

                        const TerrainPaintLayer& otherLayer = terrain.paintLayers[otherLayerIndex];
                        if (otherLayer.locked || !otherLayer.visible)
                        {
                            continue;
                        }

                        const u32 otherChannel = otherLayer.channelIndex;
                        const f32 otherValue = GetWeightChannel(pixel, otherChannel);
                        const f32 reduced = std::clamp(otherValue * (1.0f - reductionScale), 0.0f, 1.0f);
                        SetWeightChannel(pixel, otherChannel, reduced);
                    }
                }
            }

            NormalizeTerrainWeightPixel(terrain, pixel);

            if (std::fabs(pixel.x - before.x) > kChangeEpsilon
                || std::fabs(pixel.y - before.y) > kChangeEpsilon
                || std::fabs(pixel.z - before.z) > kChangeEpsilon
                || std::fabs(pixel.w - before.w) > kChangeEpsilon)
            {
                weightmap->weights[texelIndex] = pixel;
                changed = true;
            }
        }
    }

    if (changed)
    {
        weightmap->dirty = true;
    }
}

void ApplyTerrainPaintBrush(TerrainComponent& terrain, const TerrainPaintBrushContext& context)
{
    ApplyTerrainLayerPaintBrush(terrain, context);
}

Asset::AssetID ResolveTerrainBaseMaterial(const TerrainComponent& terrain)
{
    for (u32 layerIndex = 0u; layerIndex < static_cast<u32>(TerrainComponent::MaxPaintLayers); ++layerIndex)
    {
        if (!terrain.paintLayerUsed[layerIndex])
        {
            continue;
        }

        const TerrainPaintLayer& layer = terrain.paintLayers[layerIndex];
        if (layer.visible && layer.material.IsValid())
        {
            return layer.material;
        }
    }

    return terrain.material;
}

} // namespace Genesis::Scene
