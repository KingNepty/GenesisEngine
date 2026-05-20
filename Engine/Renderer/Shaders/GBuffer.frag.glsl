#version 450
#extension GL_EXT_nonuniform_qualifier : require

layout(set = 0, binding = 0) uniform sampler2D textures[1024];

#include "Shared/GpuMaterial.glslinc"
#include "Shared/GpuDrawParameters.glslinc"

layout(location = 0) in vec2 fragTexCoord;
layout(location = 1) in flat uint fragMaterialIndex;
layout(location = 2) in vec3 fragWorldPos;
layout(location = 3) in vec3 fragWorldNormal;
layout(location = 5) in flat uint fragDrawIndex;
layout(location = 6) in vec4 fragWorldTangent;

layout(location = 0) out vec4 outAlbedoAo;
layout(location = 1) out vec4 outNormal;
layout(location = 2) out float outMetallic;
layout(location = 3) out float outRoughness;
layout(location = 4) out vec4 outEmissive;
layout(location = 5) out vec2 outMaterialMeta;

const uint kInvalidTextureIndex = 0xFFFFFFFFu;
const uint kTerrainPaintLayerCount = 4u;
const uint kMaterialFlagTwoSided = 1u;

vec2 RotateUvAroundCenter(vec2 uv, float radians)
{
    float c = cos(radians);
    float s = sin(radians);
    vec2 centered = uv - vec2(0.5);
    vec2 rotated = vec2(
        centered.x * c - centered.y * s,
        centered.x * s + centered.y * c);
    return rotated + vec2(0.5);
}

vec3 SampleEmissive(GpuMaterial mat, vec2 uv)
{
    uint texIdx = mat.emissiveTextureIndex;
    if (texIdx == 0xFFFFFFFFu)
    {
        texIdx = mat.textureIndex;
    }
    if (texIdx == kInvalidTextureIndex)
    {
        return mat.emissiveColor.rgb * mat.emissiveColor.w;
    }
    vec3 emissiveTex = texture(textures[nonuniformEXT(texIdx)], uv).rgb;
    return emissiveTex * mat.emissiveColor.rgb * mat.emissiveColor.w;
}

vec2 ComputeMaterialUv(GpuMaterial mat, vec2 baseUv)
{
    vec2 uv = baseUv * mat.uvTiling + mat.uvOffset;
    float rotation = mat.uvRotationSpeed;
    if (abs(rotation) > 1e-6)
    {
        uv = RotateUvAroundCenter(uv, rotation);
    }

    if (mat.uvType == 0u)
    {
        // Hardware repeat (no fract): avoids bilinear seams at tile boundaries.
        return uv;
    }
    return clamp(uv, vec2(0.0), vec2(1.0));
}

float GetTerrainWeightChannel(vec4 weights, uint layerIndex)
{
    // Terrain Paint v1 fixed mapping: layer0->R, layer1->G, layer2->B, layer3->A.
    if (layerIndex == 0u) return weights.r;
    if (layerIndex == 1u) return weights.g;
    if (layerIndex == 2u) return weights.b;
    return weights.a;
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
    if (textureIndex == kInvalidTextureIndex)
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

vec3 BuildTwoSidedBlueNormalWorld(vec3 worldNormal, vec4 worldTangent)
{
    vec3 n = normalize(worldNormal);
    vec3 t = worldTangent.xyz - n * dot(worldTangent.xyz, n);
    float tLenSq = dot(t, t);
    if (tLenSq <= 1e-6)
    {
        return n * (gl_FrontFacing ? 1.0 : -1.0);
    }

    t = t * inversesqrt(tLenSq);
    vec3 b = normalize(cross(n, t) * worldTangent.w);
    float twoSidedSign = gl_FrontFacing ? 1.0 : -1.0;
    return normalize(mat3(t, b, n) * vec3(0.0, 0.0, twoSidedSign));
}

void main()
{
    GpuMaterial mat = materials[fragMaterialIndex];
    GpuDrawParameters drawMeta = drawParams[fragDrawIndex];

    vec2 uv = ComputeMaterialUv(mat, fragTexCoord);
    vec4 sampled = vec4(1.0);
    if (mat.textureIndex != kInvalidTextureIndex)
    {
        sampled = texture(textures[nonuniformEXT(mat.textureIndex)], uv);
    }
    float foliageAlbedoInfluence = clamp(mat.foliageAlbedoInfluence, 0.0, 1.0);
    vec3 textureRgb = mix(vec3(1.0), sampled.rgb, foliageAlbedoInfluence);
    vec4 base = vec4(textureRgb * mat.baseColor.rgb, sampled.a * mat.baseColor.a);

    if (drawMeta.terrainPaintLayerCount > 0u)
    {
        vec4 terrainBase = vec4(0.0);
        bool hasTerrainColor = false;
        const bool hasSplatMap = drawMeta.terrainSplatMapCount > 0u
            && drawMeta.terrainSplatTextureIndices[0] != kInvalidTextureIndex;

        if (!hasSplatMap)
        {
            // Terrain Paint v1 fallback: missing splat map renders layer 0 only.
            hasTerrainColor = SampleTerrainLayerAlbedo(drawMeta, 0u, terrainBase);
        }
        else
        {
            vec4 weights = texture(
                textures[nonuniformEXT(drawMeta.terrainSplatTextureIndices[0])],
                fragTexCoord);
            weights = clamp(weights, vec4(0.0), vec4(1.0));

            for (uint layerIndex = 0u; layerIndex < kTerrainPaintLayerCount; ++layerIndex)
            {
                const float weight = GetTerrainWeightChannel(weights, layerIndex);
                if (weight <= 0.0)
                {
                    continue;
                }

                vec4 layerAlbedo = vec4(0.0);
                if (!SampleTerrainLayerAlbedo(drawMeta, layerIndex, layerAlbedo))
                {
                    // Terrain Paint v1 fallback: missing layer material/texture is skipped.
                    continue;
                }

                terrainBase += layerAlbedo * weight;
                hasTerrainColor = true;
            }
        }

        if (hasTerrainColor)
        {
            sampled = terrainBase;
            base = vec4(sampled.rgb, clamp(sampled.a, 0.0, 1.0));
        }
    }

    if (mat.foliageGradientEnabled != 0u)
    {
        float bladeHeight01 = clamp(fragTexCoord.y, 0.0, 1.0);
        vec3 gradientTint = mix(mat.foliageRootColor.rgb, mat.foliageTipColor.rgb, bladeHeight01);
        gradientTint = mix(vec3(1.0), gradientTint, clamp(mat.foliageGradientStrength, 0.0, 1.0));
        base.rgb *= gradientTint;
    }

    if (mat.alphaType == 1u && base.a < mat.alphaCutoff)
    {
        discard;
    }

    const bool twoSidedLighting = drawMeta.grassRenderEnabled != 0u
        || (mat.materialFlags & kMaterialFlagTwoSided) != 0u;
    vec3 n = twoSidedLighting
        ? BuildTwoSidedBlueNormalWorld(fragWorldNormal, fragWorldTangent)
        : normalize(fragWorldNormal);
    float twoSidedMaterialMask = twoSidedLighting ? 1.0 : 0.0;
    // Pack opacity into albedo alpha for deferred composition.
    outAlbedoAo = vec4(base.rgb, clamp(base.a, 0.0, 1.0));
    outNormal = vec4(n * 0.5 + 0.5, twoSidedMaterialMask);
    outMetallic = clamp(mat.metallic, 0.0, 1.0);
    outRoughness = clamp(mat.roughness, 0.04, 1.0);
    vec3 emissiveRgb = SampleEmissive(mat, uv);
    outEmissive = vec4(emissiveRgb, 1.0);
    outMaterialMeta = vec2(
        float(mat.alphaType) / 255.0,
        float(mat.materialType) / 255.0);
}
