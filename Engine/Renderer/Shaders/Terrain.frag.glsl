#version 450
#extension GL_EXT_nonuniform_qualifier : require

#define TERRAIN_DEBUG_MODE 0

const uint kInvalidTextureIndex = 0xFFFFFFFFu;
const uint kTerrainPaintLayerCount = 4u;
const uint kBindlessTextureCapacity = 1024u;

layout(set = 0, binding = 0) uniform sampler2D textures[1024];

#include "Shared/GpuMaterial.glslinc"
#include "Shared/GpuDrawParameters.glslinc"

layout(location = 0) in vec2 fragTexCoord;
layout(location = 1) in flat uint fragMaterialIndex;
layout(location = 2) in vec3 fragWorldPos;
layout(location = 3) in vec3 fragWorldNormal;
layout(location = 5) in flat uint fragDrawIndex;

layout(location = 0) out vec4 outColor;

float GetTerrainWeightChannel(vec4 weights, uint layerIndex)
{
    // Terrain Paint v1 fixed mapping: layer0->R, layer1->G, layer2->B, layer3->A.
    if (layerIndex == 0u) return weights.r;
    if (layerIndex == 1u) return weights.g;
    if (layerIndex == 2u) return weights.b;
    return weights.a;
}

bool IsTextureIndexValidForSampling(uint textureIndex)
{
    return textureIndex != kInvalidTextureIndex && textureIndex < kBindlessTextureCapacity;
}

vec3 GetLayerDebugColor(uint layerIndex)
{
    if (layerIndex == 0u) return vec3(1.0, 0.1, 0.1);
    if (layerIndex == 1u) return vec3(0.1, 1.0, 0.1);
    if (layerIndex == 2u) return vec3(0.1, 0.3, 1.0);
    return vec3(1.0, 0.9, 0.1);
}

bool SampleTerrainLayerAlbedo(const GpuDrawParameters drawMeta, uint layerIndex, out vec4 sampled)
{
    sampled = vec4(0.0);
    if (layerIndex >= kTerrainPaintLayerCount || layerIndex >= drawMeta.terrainPaintLayerCount)
    {
        return false;
    }

    const uint textureIndex = drawMeta.terrainLayerAlbedoTextureIndices[layerIndex];
    const vec4 baseColor = drawMeta.terrainLayerBaseColors[layerIndex];
    if (!IsTextureIndexValidForSampling(textureIndex))
    {
        if (baseColor.a <= 0.0)
        {
            return false;
        }

        sampled = baseColor;
        return true;
    }

    const float safeTiling = max(drawMeta.terrainLayerTiling[layerIndex], 0.01);
    const vec2 tiledUv = fragTexCoord * vec2(safeTiling);
    sampled = texture(textures[nonuniformEXT(textureIndex)], tiledUv) * baseColor;
    return true;
}

void main()
{
    const GpuMaterial mat = materials[fragMaterialIndex];
    const GpuDrawParameters drawMeta = drawParams[fragDrawIndex];

    vec4 terrainBase = vec4(0.0);
    bool hasTerrainColor = false;

    const bool hasSplatMap = drawMeta.terrainPaintLayerCount > 0u
        && drawMeta.terrainSplatMapCount > 0u
        && IsTextureIndexValidForSampling(drawMeta.terrainSplatTextureIndices[0]);

    if (hasSplatMap)
    {
        vec4 splat = texture(textures[nonuniformEXT(drawMeta.terrainSplatTextureIndices[0])], fragTexCoord);
        splat = clamp(splat, vec4(0.0), vec4(1.0));

#if TERRAIN_DEBUG_MODE == 1
        outColor = vec4(splat.rgb, 1.0);
        return;
#endif

#if TERRAIN_DEBUG_MODE == 2
        outColor = vec4(vec3(splat.a), 1.0);
        return;
#endif

#if TERRAIN_DEBUG_MODE == 3
        uint dominantLayer = 0u;
        float dominantWeight = -1.0;
        for (uint layerIndex = 0u; layerIndex < kTerrainPaintLayerCount; ++layerIndex)
        {
            const float weight = GetTerrainWeightChannel(splat, layerIndex);
            if (weight > dominantWeight)
            {
                dominantWeight = weight;
                dominantLayer = layerIndex;
            }
        }

        if (dominantWeight <= 0.0)
        {
            outColor = vec4(0.0, 0.0, 0.0, 1.0);
            return;
        }

        const uint textureIndex = drawMeta.terrainLayerAlbedoTextureIndices[dominantLayer];
        if (textureIndex == kInvalidTextureIndex)
        {
            outColor = vec4(GetLayerDebugColor(dominantLayer), 1.0);
            return;
        }

        if (textureIndex >= kBindlessTextureCapacity)
        {
            outColor = vec4(1.0, 0.0, 1.0, 1.0);
            return;
        }

        outColor = vec4(0.0, 1.0, 1.0, 1.0);
        return;
#endif

        for (uint layerIndex = 0u; layerIndex < kTerrainPaintLayerCount; ++layerIndex)
        {
            const float weight = GetTerrainWeightChannel(splat, layerIndex);
            if (weight <= 0.0)
            {
                continue;
            }

            vec4 layerAlbedo = vec4(0.0);
            if (!SampleTerrainLayerAlbedo(drawMeta, layerIndex, layerAlbedo))
            {
                continue;
            }

            terrainBase += layerAlbedo * weight;
            hasTerrainColor = true;
        }
    }
    else if (drawMeta.terrainPaintLayerCount > 0u)
    {
        hasTerrainColor = SampleTerrainLayerAlbedo(drawMeta, 0u, terrainBase);
    }

    if (!hasTerrainColor)
    {
        vec4 fallbackSample = vec4(1.0);
        if (IsTextureIndexValidForSampling(mat.textureIndex))
        {
            fallbackSample = texture(textures[nonuniformEXT(mat.textureIndex)], fragTexCoord);
        }
        terrainBase = fallbackSample * mat.baseColor;
    }

    outColor = vec4(terrainBase.rgb, clamp(terrainBase.a, 0.0, 1.0));
}
