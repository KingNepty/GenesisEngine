#version 450
#extension GL_EXT_nonuniform_qualifier : require

/// @brief Bindless fragment shader (Phase 8, updated Phase 15-RT for RT-primary shadows).
///
/// Performs directional lighting with ray-traced shadows as the primary system.
/// CSM is retained as a debug-only fallback, never used in production.
/// Reads the scene data SSBO for light/shadow parameters and samples the
/// denoised RT shadow mask from the bindless texture array.

#define MAX_POINT_LIGHTS 32
#define MAX_SPOT_LIGHTS 32
#define TILE_MAX_X 160
#define TILE_MAX_Y 90
#define TILE_MAX_COUNT (TILE_MAX_X * TILE_MAX_Y)
#define MATERIAL_TYPE_LIT 0u
#define MATERIAL_TYPE_UNLIT 1u
#define MATERIAL_TYPE_TRANSLUCENT 2u
#define ALPHA_TYPE_OPAQUE 0u
#define ALPHA_TYPE_MASKED 1u
#define ALPHA_TYPE_TRANSPARENT 2u
#define BINDLESS_TERRAIN_DEBUG_BRANCH 0

const uint kInvalidTextureIndex = 0xFFFFFFFFu;
const uint kTerrainPaintLayerCount = 4u;
const uint kMaterialFlagTwoSided = 1u;

// ── Bindless texture array (set 0, binding 0) ────────────────────────────────

layout(set = 0, binding = 0) uniform sampler2D textures[1024];

// ── Material SSBO (set 1, binding 1) ─────────────────────────────────────────

#include "Shared/GpuMaterial.glslinc"
#include "Shared/GpuDrawParameters.glslinc"

// ── Scene Data SSBO (set 1, binding 2) ───────────────────────────────────────

layout(set = 1, binding = 2) readonly buffer SceneDataBuffer
{
    mat4 viewMatrix;
    mat4 projMatrix;
    mat4 viewProjMatrix;
    vec4 cameraPosition;

    vec4 lightDirection;    // xyz = dir, w = intensity
    vec4 lightColor;        // rgb = color, a = castShadows (1.0 or 0.0)
    vec4 skylightColorIntensity; // rgb = color, w = intensity

    mat4 cascadeViewProj[4];
    vec4 cascadeSplits;     // view-space split distances
    vec4 shadowParams;      // x = shadow tex index, y = bias, z = atlas size, w = normal bias
    vec4 shadowCascadeCount; // x = num cascades
    vec4 rtShadowParams;    // x = RT shadow tex index, y = RT enabled (0/1), z = RT range, w = min remap visibility
    mat4 rtShadowViewProj;  // View-projection matching the RT shadow mask frame
    vec4 localLightCounts;
    vec4 pointPosRadius[MAX_POINT_LIGHTS];
    vec4 pointColorIntensity[MAX_POINT_LIGHTS];
    vec4 spotPosRange[MAX_SPOT_LIGHTS];
    vec4 spotDirCosOuter[MAX_SPOT_LIGHTS];
    vec4 spotColorIntensity[MAX_SPOT_LIGHTS];
    vec4 spotConeParams[MAX_SPOT_LIGHTS];
    uvec4 tileConfig;
    uint tilePointMasks[TILE_MAX_COUNT];
    uint tileSpotMasks[TILE_MAX_COUNT];

    vec4 skyboxGradientTop;
    vec4 skyboxGradientHorizon;
    vec4 skyboxGradientBottom;
    vec4 skyboxParams;
    uvec4 skyboxCubemapFacesA;
    uvec4 skyboxCubemapFacesB;
    vec4 skyboxCubemapTintAmbient;
    vec4 skyboxAmbientColor;

    uvec4 iblDiffuseFacesA;
    uvec4 iblDiffuseFacesB;
    uvec4 iblSpecularFacesA;
    uvec4 iblSpecularFacesB;
    vec4 iblTintIntensity;
    uvec4 iblParams;
    vec4 ssaoParams;
    uvec4 deferredGBufferA;
    uvec4 deferredGBufferB;
    vec4 postProcessParamsA;
    vec4 postProcessParamsB;
    vec4 postProcessParamsC;
    vec4 postProcessParamsD;
} scene;

// ── Push constants ────────────────────────────────────────────────────────────

layout(push_constant) uniform PC
{
    uint transformIndex;
    uint materialIndex;
} pc;

// ── Fragment inputs ───────────────────────────────────────────────────────────

layout(location = 0) in vec2      fragTexCoord;
layout(location = 1) in flat uint fragMaterialIndex;
layout(location = 2) in vec3      fragWorldPos;
layout(location = 3) in vec3      fragWorldNormal;
layout(location = 5) in flat uint fragDrawIndex;
layout(location = 6) in vec4      fragWorldTangent;

// ── Fragment output ───────────────────────────────────────────────────────────

layout(location = 0) out vec4 outColor;

// ── Shadow Sampling ───────────────────────────────────────────────────────────

/// @brief Determines which cascade the fragment belongs to based on view-space depth.
int SelectCascade(float viewDepth)
{
    int cascadeCount = int(scene.shadowCascadeCount.x);
    for (int i = 0; i < cascadeCount; ++i)
    {
        if (viewDepth < scene.cascadeSplits[i])
        {
            return i;
        }
    }
    return cascadeCount - 1;
}

/// @brief Computes UV offset for a cascade index in the 2x2 atlas layout.
vec2 CascadeOffset(int cascade)
{
    return vec2(float(cascade & 1), float((cascade >> 1) & 1)) * 0.5;
}

/// @brief Samples the shadow map with 3x3 PCF for soft edges.
float SampleShadowPCF(vec3 shadowCoord, int cascade)
{
    uint shadowTexIdx = uint(scene.shadowParams.x);
    float atlasSize = scene.shadowParams.z;

    vec2 cascadeOff = CascadeOffset(cascade);
    vec2 uvInCascade = shadowCoord.xy * 0.5 + cascadeOff;

    float currentDepth = shadowCoord.z;   // bias already applied by ComputeShadow caller
    float texelSize = 1.0 / atlasSize;

    float shadow = 0.0;
    for (int x = -1; x <= 1; ++x)
    {
        for (int y = -1; y <= 1; ++y)
        {
            vec2 sampleUV = uvInCascade + vec2(float(x), float(y)) * texelSize;
            float closestDepth = texture(textures[nonuniformEXT(shadowTexIdx)], sampleUV).r;
            shadow += (currentDepth > closestDepth) ? 0.0 : 1.0;
        }
    }
    return shadow / 9.0;
}

/// @brief Samples screen-space RT shadow mask produced by compute + denoiser.
float SampleRTShadow(vec3 worldPos)
{
    if (scene.rtShadowParams.y < 0.5)
    {
        return 1.0;
    }

    uint rtShadowTexIdx = uint(scene.rtShadowParams.x);

    // RT shadow mask is generated in screen space from viewport depth.
    // Sample using current screen UV to avoid world reprojection mismatch.
    vec2 uv = gl_FragCoord.xy / vec2(textureSize(textures[nonuniformEXT(rtShadowTexIdx)], 0));
    uv = clamp(uv, vec2(0.0), vec2(1.0));

    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0)
    {
        return 1.0;
    }

    float visibility = texture(textures[nonuniformEXT(rtShadowTexIdx)], uv).r;
    float remapMin = clamp(scene.rtShadowParams.w, 0.0, 0.9);
    visibility = mix(remapMin, 1.0, visibility);

    float shadowRange = scene.rtShadowParams.z;
    if (shadowRange > 0.0)
    {
        float fadeWidth = max(shadowRange * 0.20, 5.0);
        float fadeStart = max(shadowRange - fadeWidth, 0.0);
        float distToCamera = distance(worldPos, scene.cameraPosition.xyz);
        float fadeWeight = 1.0 - smoothstep(fadeStart, shadowRange, distToCamera);
        visibility = mix(1.0, visibility, fadeWeight);
    }

    return visibility;
}

bool HasDebugCSMShadowData()
{
    return scene.shadowCascadeCount.x > 0.5 && scene.shadowParams.x >= 0.0 && scene.shadowParams.z > 0.0;
}

/// @brief Computes shadow factor for a world-space fragment position.
///
/// Ray-traced shadows are the primary and default method.  CSM is retained as a
/// debug-only fallback activated via rtShadowParams.y == 0 (set by the CPU when
/// ShadowMode::CSMDebug is active).
float ComputeShadow(vec3 worldPos)
{
    bool castShadows = scene.lightColor.a > 0.5;
    if (!castShadows)
    {
        return 1.0;
    }

    // ── Primary path: ray-traced shadows ──────────────────────────────────
    if (scene.rtShadowParams.y > 0.5)
    {
        return SampleRTShadow(worldPos);
    }

    if (!HasDebugCSMShadowData())
    {
        return 1.0;
    }

    // ── Debug-only fallback: CSM + PCF ────────────────────────────────────
    // This branch executes ONLY when the renderer is in CSMDebug mode.
    // It is never reached during normal (RT) rendering.
    vec4 viewPos = scene.viewMatrix * vec4(worldPos, 1.0);
    float viewDepth = -viewPos.z;

    int cascade = SelectCascade(viewDepth);

    vec4 shadowPos = scene.cascadeViewProj[cascade] * vec4(worldPos, 1.0);
    vec3 projCoords = shadowPos.xyz / shadowPos.w;
    projCoords.xy = projCoords.xy * 0.5 + 0.5;

    if (projCoords.x < 0.0 || projCoords.x > 1.0 ||
        projCoords.y < 0.0 || projCoords.y > 1.0 ||
        projCoords.z > 1.0)
    {
        return 1.0;
    }

    float normalBias = scene.shadowParams.w;
    vec3 lightDir = normalize(scene.lightDirection.xyz);
    vec3 normal = normalize(fragWorldNormal);
    float biasScale = max(normalBias * (1.0 - dot(normal, -lightDir)), scene.shadowParams.y);

    vec3 biasedCoords = projCoords;
    biasedCoords.z -= biasScale;

    return SampleShadowPCF(biasedCoords, cascade);
}

float ComputeDistanceAttenuation(float distanceSq, float invRangeSq)
{
    float rangeAtten = clamp(1.0 - (distanceSq * invRangeSq), 0.0, 1.0);
    return (rangeAtten * rangeAtten) / (1.0 + distanceSq);
}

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

uint BuildLightMask(int lightCount)
{
    if (lightCount >= 32)
    {
        return 0xFFFFFFFFu;
    }
    if (lightCount <= 0)
    {
        return 0u;
    }
    return (1u << uint(lightCount)) - 1u;
}

uint GetCubemapFaceTextureIndex(uint face, uvec4 facesA, uvec4 facesB)
{
    if (face < 4u)
    {
        return facesA[face];
    }

    if (face == 4u)
    {
        return facesB.x;
    }

    if (face == 5u)
    {
        return facesB.y;
    }

    return 0xFFFFFFFFu;
}

void CubemapDirectionToFaceUv(vec3 dir, out uint face, out vec2 uv)
{
    vec3 a = abs(dir);
    if (a.x >= a.y && a.x >= a.z)
    {
        if (dir.x >= 0.0)
        {
            face = 0u;
            uv = vec2(-dir.z, -dir.y) / a.x;
        }
        else
        {
            face = 1u;
            uv = vec2(dir.z, -dir.y) / a.x;
        }
    }
    else if (a.y >= a.x && a.y >= a.z)
    {
        if (dir.y >= 0.0)
        {
            face = 2u;
            uv = vec2(dir.x, dir.z) / a.y;
        }
        else
        {
            face = 3u;
            uv = vec2(dir.x, -dir.z) / a.y;
        }
    }
    else
    {
        if (dir.z >= 0.0)
        {
            face = 4u;
            uv = vec2(dir.x, -dir.y) / a.z;
        }
        else
        {
            face = 5u;
            uv = vec2(-dir.x, -dir.y) / a.z;
        }
    }

    uv = uv * 0.5 + 0.5;
}

vec3 SampleEnvironmentFaces(vec3 dir, float lod, uvec4 facesA, uvec4 facesB)
{
    uint face = 0u;
    vec2 uv = vec2(0.5);
    CubemapDirectionToFaceUv(normalize(dir), face, uv);
    uint texIndex = GetCubemapFaceTextureIndex(face, facesA, facesB);
    if (texIndex == 0xFFFFFFFFu)
    {
        float upT = clamp(dir.y * 0.5 + 0.5, 0.0, 1.0);
        float exponent = max(scene.skyboxParams.y, 0.001);
        float shaped = pow(upT, exponent);
        vec3 horizonBlend = mix(scene.skyboxGradientBottom.rgb, scene.skyboxGradientHorizon.rgb, smoothstep(0.0, 0.5, shaped));
        return mix(horizonBlend, scene.skyboxGradientTop.rgb, smoothstep(0.45, 1.0, shaped));
    }

    return textureLod(textures[nonuniformEXT(texIndex)], uv, max(lod, 0.0)).rgb;
}

vec3 ToneMapACES(vec3 color)
{
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((color * (a * color + b)) / (color * (c * color + d) + e), 0.0, 1.0);
}

float ResolveMaterialOpacity(GpuMaterial mat, float sampledAlpha)
{
    float baseAlpha = clamp(mat.baseColor.a, 0.0, 1.0);
    if (mat.alphaType == ALPHA_TYPE_TRANSPARENT || mat.alphaType == ALPHA_TYPE_MASKED)
    {
        return clamp(sampledAlpha, 0.0, 1.0) * baseAlpha;
    }

    // Opaque alpha mode keeps authored opacity and ignores texture alpha garbage.
    return baseAlpha;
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

vec3 OrientGrassNormalForView(vec3 normal, vec3 viewDir, bool twoSidedGrass)
{
    if (twoSidedGrass && dot(normal, viewDir) < 0.0)
    {
        return -normal;
    }
    return normal;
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

float ComputeGrassAwareNdotL(vec3 normal, vec3 lightDir, bool twoSidedGrass)
{
    if (twoSidedGrass)
    {
        return clamp(abs(dot(normal, lightDir)) * 0.75 + 0.25, 0.0, 1.0);
    }
    return max(dot(normal, lightDir), 0.0);
}

// ── Main ──────────────────────────────────────────────────────────────────────

void main()
{
    GpuMaterial mat = materials[fragMaterialIndex];
    GpuDrawParameters drawMeta = drawParams[fragDrawIndex];
    vec2 uv         = ComputeMaterialUv(mat, fragTexCoord);
    vec4 texColor   = vec4(1.0);
    if (mat.textureIndex != kInvalidTextureIndex)
    {
        texColor = texture(textures[nonuniformEXT(mat.textureIndex)], uv);
    }
    float foliageAlbedoInfluence = clamp(mat.foliageAlbedoInfluence, 0.0, 1.0);
    vec3 textureRgb = mix(vec3(1.0), texColor.rgb, foliageAlbedoInfluence);
    vec4 albedo     = vec4(textureRgb * mat.baseColor.rgb, texColor.a * mat.baseColor.a);
    float opacity   = ResolveMaterialOpacity(mat, texColor.a);
    bool usedTerrainBranch = false;
    vec4 terrainDebugWeights = vec4(0.0);

    if (drawMeta.terrainPaintLayerCount > 0u)
    {
        vec4 terrainBase = vec4(0.0);
        bool hasTerrainColor = false;
        const bool hasSplatMap = drawMeta.terrainSplatMapCount > 0u
            && drawMeta.terrainSplatTextureIndices[0] != kInvalidTextureIndex;

        if (!hasSplatMap)
        {
            // Terrain Paint v1 fallback: missing splat map renders layer 0 only.
            terrainDebugWeights = vec4(1.0, 0.0, 0.0, 1.0);
            hasTerrainColor = SampleTerrainLayerAlbedo(drawMeta, 0u, terrainBase);
        }
        else
        {
            vec4 weights = texture(
                textures[nonuniformEXT(drawMeta.terrainSplatTextureIndices[0])],
                fragTexCoord);
            weights = clamp(weights, vec4(0.0), vec4(1.0));
            terrainDebugWeights = weights;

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
            texColor = terrainBase;
            albedo = vec4(texColor.rgb, clamp(texColor.a, 0.0, 1.0));
            opacity = clamp(texColor.a, 0.0, 1.0);
            usedTerrainBranch = true;
        }
    }

    float grassRoughnessOverride = -1.0;
    float grassMetallicOverride = -1.0;
    if (drawMeta.grassRenderEnabled != 0u)
    {
        if (drawMeta.grassTextureCount > 0u && drawMeta.grassTextureIndices[0] != kInvalidTextureIndex)
        {
            vec4 grassTextureColor = texture(textures[nonuniformEXT(drawMeta.grassTextureIndices[0])], uv);
            albedo *= grassTextureColor;
        }

        if (drawMeta.grassVectorCount > 0u)
        {
            albedo *= drawMeta.grassVectorValues[0];
        }

        if (drawMeta.grassFloatCount > 0u)
        {
            albedo.rgb *= max(drawMeta.grassFloatValues[0], 0.0);
        }

        if (drawMeta.grassFloatCount > 1u)
        {
            grassRoughnessOverride = clamp(drawMeta.grassFloatValues[1], 0.02, 1.0);
        }

        if (drawMeta.grassFloatCount > 2u)
        {
            grassMetallicOverride = clamp(drawMeta.grassFloatValues[2], 0.0, 1.0);
        }
    }

    if (mat.foliageGradientEnabled != 0u)
    {
        float bladeHeight01 = clamp(fragTexCoord.y, 0.0, 1.0);
        vec3 gradientTint = mix(mat.foliageRootColor.rgb, mat.foliageTipColor.rgb, bladeHeight01);
        gradientTint = mix(vec3(1.0), gradientTint, clamp(mat.foliageGradientStrength, 0.0, 1.0));
        albedo.rgb *= gradientTint;
    }

    if (mat.alphaType == ALPHA_TYPE_MASKED && opacity < mat.alphaCutoff)
    {
        discard;
    }

    if (mat.materialType == MATERIAL_TYPE_UNLIT)
    {
        vec3 emissiveUnlit = SampleEmissive(mat, uv);
        outColor = vec4(albedo.rgb + emissiveUnlit, opacity);
        return;
    }

    bool isTranslucent = (mat.materialType == MATERIAL_TYPE_TRANSLUCENT);

    bool twoSidedGrass = drawMeta.grassRenderEnabled != 0u
        || (mat.materialFlags & kMaterialFlagTwoSided) != 0u;
    vec3 viewDir = normalize(scene.cameraPosition.xyz - fragWorldPos);
    vec3 normal = twoSidedGrass
        ? BuildTwoSidedBlueNormalWorld(fragWorldNormal, fragWorldTangent)
        : normalize(fragWorldNormal);
    normal = OrientGrassNormalForView(normal, viewDir, twoSidedGrass);
    vec3 rawLightDir = scene.lightDirection.xyz;
    float lightLen = length(rawLightDir);
    vec3 lightDir = (lightLen > 0.001) ? normalize(-rawLightDir) : vec3(0.0, 1.0, 0.0);
    float intensity = scene.lightDirection.w;
    vec3 lightCol = scene.lightColor.rgb;

    // Lambertian diffuse
    float NdotL = ComputeGrassAwareNdotL(normal, lightDir, twoSidedGrass);

    vec3 halfDir = normalize(lightDir + viewDir);
    float roughness = (grassRoughnessOverride >= 0.0)
        ? grassRoughnessOverride
        : clamp(mat.roughness, 0.02, 1.0);
    float shininess = mix(128.0, 4.0, roughness);
    float specularN = pow(max(dot(normal, halfDir), 0.0), shininess);
    float specularStrength = clamp(mat.specular, 0.0, 1.0);
    float metallic = (grassMetallicOverride >= 0.0)
        ? grassMetallicOverride
        : clamp(mat.metallic, 0.0, 1.0);

    // Ambient
    vec3 ambient = scene.skylightColorIntensity.rgb * scene.skylightColorIntensity.w * albedo.rgb;

    // Shadow
    float shadow = ComputeShadow(fragWorldPos);
    vec3 emissive = SampleEmissive(mat, uv);
    float emissivePeak = max(emissive.r, max(emissive.g, emissive.b));
    float emissiveBypass = smoothstep(0.02, 0.10, emissivePeak);
    shadow = mix(shadow, 1.0, emissiveBypass);
    if (twoSidedGrass)
    {
        shadow = max(shadow, 0.45);
    }

    // Final lighting
    vec3 diffuse = NdotL * lightCol * intensity * shadow * albedo.rgb;
    vec3 specularColor = mix(vec3(specularStrength), albedo.rgb, metallic);
    vec3 specular = specularN * specularColor * lightCol * intensity * shadow;
    vec3 transluency = vec3(0.0);
    if (isTranslucent)
    {
        float backScatter = max(dot(-normal, lightDir), 0.0);
        float transluencyStrength = clamp(1.0 - roughness, 0.0, 1.0) * 0.45;
        transluency = backScatter * lightCol * intensity * shadow * albedo.rgb * transluencyStrength;
    }

    vec3 localDiffuse = vec3(0.0);
    vec3 localSpecular = vec3(0.0);

    int pointCount = clamp(int(scene.localLightCounts.x), 0, MAX_POINT_LIGHTS);
    int spotCount = clamp(int(scene.localLightCounts.y), 0, MAX_SPOT_LIGHTS);

    uint pointMask = BuildLightMask(pointCount);
    uint spotMask = BuildLightMask(spotCount);
    if (scene.tileConfig.w != 0u)
    {
        uint tilesX = max(scene.tileConfig.x, 1u);
        uint tilesY = max(scene.tileConfig.y, 1u);
        uint tileSize = max(scene.tileConfig.z, 1u);
        uvec2 tile = uvec2(gl_FragCoord.xy) / tileSize;
        if (tile.x < tilesX && tile.y < tilesY)
        {
            uint tileIndex = tile.y * tilesX + tile.x;
            pointMask &= scene.tilePointMasks[tileIndex];
            spotMask &= scene.tileSpotMasks[tileIndex];
        }
        else
        {
            pointMask = 0u;
            spotMask = 0u;
        }
    }

    while (pointMask != 0u)
    {
        uint bit = uint(findLSB(pointMask));
        pointMask &= (pointMask - 1u);
        int i = int(bit);

        vec3 toLight = scene.pointPosRadius[i].xyz - fragWorldPos;
        float distSq = dot(toLight, toLight);
        float radius = max(scene.pointPosRadius[i].w, 0.001);
        float radiusSq = radius * radius;
        if (distSq >= radiusSq)
        {
            continue;
        }

        float invDist = inversesqrt(max(distSq, 1e-4));
        vec3 localLightDir = toLight * invDist;
        float atten = ComputeDistanceAttenuation(distSq, 1.0 / radiusSq);
        float localNdotL = ComputeGrassAwareNdotL(normal, localLightDir, twoSidedGrass);
        if (!twoSidedGrass && localNdotL <= 0.0)
        {
            continue;
        }

        vec3 localHalfDir = normalize(localLightDir + viewDir);
        float localSpecN = pow(max(dot(normal, localHalfDir), 0.0), shininess);
        vec3 localColor = scene.pointColorIntensity[i].rgb;
        float localIntensity = scene.pointColorIntensity[i].w;

        localDiffuse += localNdotL * localColor * localIntensity * atten * albedo.rgb;
        localSpecular += localSpecN * specularColor * localColor * localIntensity * atten;
    }

    while (spotMask != 0u)
    {
        uint bit = uint(findLSB(spotMask));
        spotMask &= (spotMask - 1u);
        int i = int(bit);

        vec3 toLight = scene.spotPosRange[i].xyz - fragWorldPos;
        float distSq = dot(toLight, toLight);
        float range = max(scene.spotPosRange[i].w, 0.001);
        float rangeSq = range * range;
        if (distSq >= rangeSq)
        {
            continue;
        }

        float invDist = inversesqrt(max(distSq, 1e-4));
        vec3 localLightDir = toLight * invDist;
        float atten = ComputeDistanceAttenuation(distSq, 1.0 / rangeSq);

        vec3 spotDir = normalize(scene.spotDirCosOuter[i].xyz);
        float cosOuter = scene.spotDirCosOuter[i].w;
        float coneWeight = clamp((dot(spotDir, -localLightDir) - cosOuter) * scene.spotConeParams[i].x, 0.0, 1.0);
        if (coneWeight <= 0.0)
        {
            continue;
        }

        float localNdotL = ComputeGrassAwareNdotL(normal, localLightDir, twoSidedGrass);
        if (!twoSidedGrass && localNdotL <= 0.0)
        {
            continue;
        }

        float shapedCone = coneWeight * coneWeight;
        float totalAtten = atten * shapedCone;
        vec3 localHalfDir = normalize(localLightDir + viewDir);
        float localSpecN = pow(max(dot(normal, localHalfDir), 0.0), shininess);
        vec3 localColor = scene.spotColorIntensity[i].rgb;
        float localIntensity = scene.spotColorIntensity[i].w;

        localDiffuse += localNdotL * localColor * localIntensity * totalAtten * albedo.rgb;
        localSpecular += localSpecN * specularColor * localColor * localIntensity * totalAtten;
    }

    vec3 iblDiffuse = vec3(0.0);
    vec3 iblSpecular = vec3(0.0);
    if (scene.iblParams.x != 0u && scene.iblParams.z != 0xFFFFFFFFu)
    {
        vec3 iblTint = scene.iblTintIntensity.rgb * scene.iblTintIntensity.a;

        vec3 irradiance = SampleEnvironmentFaces(normal, 5.0, scene.iblDiffuseFacesA, scene.iblDiffuseFacesB);
        iblDiffuse = irradiance * albedo.rgb * (1.0 / 3.14159265) * iblTint;

        vec3 reflectionDir = reflect(-viewDir, normal);
        float specularLod = roughness * 6.0;
        vec3 prefiltered = SampleEnvironmentFaces(reflectionDir, specularLod, scene.iblSpecularFacesA, scene.iblSpecularFacesB);

        float NoV = clamp(dot(normal, viewDir), 0.001, 1.0);
        uint brdfTexIndex = scene.iblParams.z;
        vec2 brdf = texture(textures[nonuniformEXT(brdfTexIndex)], vec2(NoV, roughness)).rg;
        iblSpecular = prefiltered * (specularColor * brdf.x + brdf.y) * iblTint;

        ambient = vec3(0.0);
    }

    vec3 finalColor = ambient + iblDiffuse + iblSpecular + diffuse + specular + localDiffuse + localSpecular + transluency + emissive;

    if (scene.postProcessParamsA.x > 0.5)
    {
        float fogDensity = max(scene.postProcessParamsA.y, 0.0);
        if (fogDensity > 0.0)
        {
            float viewDistance = length(scene.cameraPosition.xyz - fragWorldPos);
            float fogFactor = 1.0 - exp(-fogDensity * viewDistance);
            fogFactor = clamp(fogFactor, 0.0, 1.0);
            finalColor = mix(finalColor, scene.postProcessParamsC.rgb, fogFactor);
        }
    }

    float exposureMode = scene.postProcessParamsA.z;
    if (exposureMode > 0.5)
    {
        float exposureValue = max(scene.postProcessParamsA.w, 0.0);
        if (exposureMode > 1.5)
        {
            float luminance = max(dot(finalColor, vec3(0.2126, 0.7152, 0.0722)), 1e-4);
            float autoExposure = clamp(0.18 / luminance, 0.25, 4.0);
            exposureValue *= autoExposure;
        }
        finalColor *= exposureValue;
    }

    if (scene.postProcessParamsB.x > 0.5)
    {
        finalColor = ToneMapACES(max(finalColor, vec3(0.0)));
    }

    if (scene.postProcessParamsC.a > 0.5)
    {
        float saturation = max(scene.postProcessParamsB.w, 0.0);
        float luma = dot(finalColor, vec3(0.2126, 0.7152, 0.0722));
        finalColor = mix(vec3(luma), finalColor, saturation);
    }

    if (scene.postProcessParamsB.y > 0.5)
    {
        float gammaValue = max(scene.postProcessParamsB.z, 1e-4);
        finalColor = pow(max(finalColor, vec3(0.0)), vec3(1.0 / gammaValue));
    }

    #if BINDLESS_TERRAIN_DEBUG_BRANCH
    if (usedTerrainBranch)
    {
        finalColor = terrainDebugWeights.rgb;
    }
    #endif

    outColor = vec4(finalColor, opacity);
}
