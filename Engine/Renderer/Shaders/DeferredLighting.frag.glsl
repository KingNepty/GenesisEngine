#version 460
#extension GL_EXT_nonuniform_qualifier : require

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

layout(set = 0, binding = 0) uniform sampler2D textures[1024];

layout(set = 1, binding = 2) readonly buffer SceneDataBuffer
{
    mat4 viewMatrix;
    mat4 projMatrix;
    mat4 viewProjMatrix;
    vec4 cameraPosition;

    vec4 lightDirection;
    vec4 lightColor;
    vec4 skylightColorIntensity;

    mat4 cascadeViewProj[4];
    vec4 cascadeSplits;
    vec4 shadowParams;
    vec4 shadowCascadeCount;
    vec4 rtShadowParams;
    mat4 rtShadowViewProj;
    vec4 editorSelectionColor;
    vec4 editorSelectionParams;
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

layout(location = 0) out vec4 outColor;

const float PI = 3.14159265;
const float kLegacyLightUnitScale = PI;

vec3 ToneMapACES(vec3 color)
{
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return clamp((color * (a * color + b)) / (color * (c * color + d) + e), 0.0, 1.0);
}

float ComputeDistanceAttenuation(float distanceSq, float invRangeSq)
{
    float rangeAtten = clamp(1.0 - (distanceSq * invRangeSq), 0.0, 1.0);
    return (rangeAtten * rangeAtten) / (1.0 + distanceSq);
}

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
    return max(cascadeCount - 1, 0);
}

vec2 CascadeOffset(int cascade)
{
    return vec2(float(cascade & 1), float((cascade >> 1) & 1)) * 0.5;
}

float SampleShadowPCF(vec3 shadowCoord, int cascade)
{
    uint shadowTexIdx = uint(scene.shadowParams.x);
    float atlasSize = scene.shadowParams.z;

    vec2 cascadeOff = CascadeOffset(cascade);
    vec2 uvInCascade = shadowCoord.xy * 0.5 + cascadeOff;
    float currentDepth = shadowCoord.z;
    float texelSize = 1.0 / max(atlasSize, 1.0);

    float visibility = 0.0;
    for (int x = -1; x <= 1; ++x)
    {
        for (int y = -1; y <= 1; ++y)
        {
            vec2 sampleUv = uvInCascade + vec2(float(x), float(y)) * texelSize;
            float closestDepth = texture(textures[nonuniformEXT(shadowTexIdx)], sampleUv).r;
            visibility += (currentDepth > closestDepth) ? 0.0 : 1.0;
        }
    }

    return visibility / 9.0;
}

float SampleRTShadow(vec3 worldPos, vec2 screenUv)
{
    if (scene.rtShadowParams.y < 0.5)
    {
        return 1.0;
    }

    uint rtShadowTexIdx = uint(scene.rtShadowParams.x);
    vec2 uv = clamp(screenUv, vec2(0.0), vec2(1.0));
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

float ComputeDirectionalShadow(vec3 worldPos, vec3 normal, vec3 lightDir, vec2 screenUv)
{
    bool castShadows = scene.lightColor.a > 0.5;
    if (!castShadows)
    {
        return 1.0;
    }

    if (scene.rtShadowParams.y > 0.5)
    {
        return SampleRTShadow(worldPos, screenUv);
    }

    if (!HasDebugCSMShadowData())
    {
        return 1.0;
    }

    vec4 viewPos = scene.viewMatrix * vec4(worldPos, 1.0);
    float viewDepth = -viewPos.z;
    int cascade = SelectCascade(viewDepth);

    vec4 shadowPos = scene.cascadeViewProj[cascade] * vec4(worldPos, 1.0);
    vec3 projCoords = shadowPos.xyz / max(shadowPos.w, 1e-6);

    if (projCoords.x < -1.0 || projCoords.x > 1.0 ||
        projCoords.y < -1.0 || projCoords.y > 1.0 ||
        projCoords.z > 1.0)
    {
        return 1.0;
    }

    float normalBias = scene.shadowParams.w;
    float slopeBias = max(normalBias * (1.0 - max(dot(normal, lightDir), 0.0)), scene.shadowParams.y);
    projCoords.z -= slopeBias;

    return SampleShadowPCF(projCoords, cascade);
}

vec3 ReconstructWorldPos(vec2 uv, float depth)
{
    vec4 ndc = vec4(uv * 2.0 - 1.0, depth, 1.0);
    mat4 invViewProj = inverse(scene.viewProjMatrix);
    vec4 world = invViewProj * ndc;
    return world.xyz / max(world.w, 1e-6);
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

vec3 FresnelSchlick(float cosTheta, vec3 F0)
{
    return F0 + (1.0 - F0) * pow(1.0 - clamp(cosTheta, 0.0, 1.0), 5.0);
}

float DistributionGGX(float NdotH, float roughness)
{
    float a = roughness * roughness;
    float a2 = a * a;
    float denom = (NdotH * NdotH) * (a2 - 1.0) + 1.0;
    return a2 / max(PI * denom * denom, 1e-5);
}

float GeometrySchlickGGX(float NdotV, float roughness)
{
    float k = ((roughness + 1.0) * (roughness + 1.0)) / 8.0;
    return NdotV / max(NdotV * (1.0 - k) + k, 1e-5);
}

float GeometrySmith(float NdotV, float NdotL, float roughness)
{
    return GeometrySchlickGGX(NdotV, roughness) * GeometrySchlickGGX(NdotL, roughness);
}

vec3 EvaluateBRDF(
    vec3 normal,
    vec3 viewDir,
    vec3 lightDir,
    vec3 radiance,
    vec3 albedo,
    float metallic,
    float roughness,
    bool twoSidedFoliage)
{
    float NdotL = twoSidedFoliage
        ? clamp(abs(dot(normal, lightDir)) * 0.75 + 0.25, 0.0, 1.0)
        : max(dot(normal, lightDir), 0.0);
    if (NdotL <= 0.0)
    {
        return vec3(0.0);
    }

    vec3 halfDir = normalize(viewDir + lightDir);
    float NdotV = twoSidedFoliage
        ? max(abs(dot(normal, viewDir)), 0.001)
        : max(dot(normal, viewDir), 0.001);
    float NdotH = max(dot(normal, halfDir), 0.0);
    float HdotV = max(dot(halfDir, viewDir), 0.0);

    vec3 F0 = mix(vec3(0.04), albedo, metallic);
    vec3 F = FresnelSchlick(HdotV, F0);
    float D = DistributionGGX(NdotH, roughness);
    float G = GeometrySmith(NdotV, NdotL, roughness);

    vec3 numerator = D * G * F;
    float denominator = max(4.0 * NdotV * NdotL, 1e-4);
    vec3 specular = numerator / denominator;

    vec3 kS = F;
    vec3 kD = (vec3(1.0) - kS) * (1.0 - metallic);
    vec3 diffuse = kD * albedo / PI;

    // Keep deferred light intensity semantics aligned with legacy forward/bindless
    // lighting so authored light intensities (e.g. 1.0) remain visually consistent.
    return (diffuse + specular) * radiance * NdotL * kLegacyLightUnitScale;
}

vec3 ComputeLocalLights(
    vec3 worldPos,
    vec3 normal,
    vec3 viewDir,
    vec3 albedo,
    float metallic,
    float roughness,
    bool twoSidedFoliage)
{
    vec3 accum = vec3(0.0);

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
            pointMask = scene.tilePointMasks[tileIndex];
            spotMask = scene.tileSpotMasks[tileIndex];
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

        vec3 toLight = scene.pointPosRadius[i].xyz - worldPos;
        float distSq = dot(toLight, toLight);
        float radius = max(scene.pointPosRadius[i].w, 0.001);
        float radiusSq = radius * radius;
        if (distSq >= radiusSq)
        {
            continue;
        }

        vec3 lightDir = normalize(toLight);
        float attenuation = ComputeDistanceAttenuation(distSq, 1.0 / radiusSq);
        vec3 radiance = scene.pointColorIntensity[i].rgb * scene.pointColorIntensity[i].a * attenuation;
        accum += EvaluateBRDF(normal, viewDir, lightDir, radiance, albedo, metallic, roughness, twoSidedFoliage);
    }

    while (spotMask != 0u)
    {
        uint bit = uint(findLSB(spotMask));
        spotMask &= (spotMask - 1u);
        int i = int(bit);

        vec3 toLight = scene.spotPosRange[i].xyz - worldPos;
        float distSq = dot(toLight, toLight);
        float range = max(scene.spotPosRange[i].w, 1e-4);
        float rangeSq = range * range;
        if (distSq >= rangeSq)
        {
            continue;
        }

        vec3 lightDir = normalize(toLight);
        vec3 spotDir = normalize(scene.spotDirCosOuter[i].xyz);
        float cosOuter = scene.spotDirCosOuter[i].w;
        float cone = clamp((dot(spotDir, -lightDir) - cosOuter) * scene.spotConeParams[i].x, 0.0, 1.0);
        if (cone <= 0.0f)
        {
            continue;
        }

        float attenuation = ComputeDistanceAttenuation(distSq, 1.0 / rangeSq);
        float shapedCone = cone * cone;
        vec3 radiance = scene.spotColorIntensity[i].rgb * scene.spotColorIntensity[i].a * attenuation * shapedCone;
        accum += EvaluateBRDF(normal, viewDir, lightDir, radiance, albedo, metallic, roughness, twoSidedFoliage);
    }

    return accum;
}

void main()
{
    uint albedoAoIndex = scene.deferredGBufferA.x;
    uint normalIndex = scene.deferredGBufferA.y;
    uint metallicIndex = scene.deferredGBufferA.z;
    uint roughnessIndex = scene.deferredGBufferA.w;
    uint emissiveIndex = scene.deferredGBufferB.x;
    uint depthIndex = scene.deferredGBufferB.y;
    uint materialMetaIndex = scene.deferredGBufferB.z;

    vec2 uv = gl_FragCoord.xy / vec2(textureSize(textures[nonuniformEXT(depthIndex)], 0));
    float depth = texture(textures[nonuniformEXT(depthIndex)], uv).r;

    if (depth <= 0.00001)
    {
        outColor = vec4(0.0, 0.0, 0.0, 0.0);
        return;
    }

    vec4 albedoAo = texture(textures[nonuniformEXT(albedoAoIndex)], uv);
    vec3 albedo = albedoAo.rgb;
    float opacity = clamp(albedoAo.a, 0.0, 1.0);
    float ao = 1.0;

    vec4 normalSample = texture(textures[nonuniformEXT(normalIndex)], uv);
    vec3 normal = normalSample.xyz * 2.0 - 1.0;
    normal = normalize(normal);
    bool twoSidedFoliage = normalSample.a > 0.5;
    vec2 materialMeta = texture(textures[nonuniformEXT(materialMetaIndex)], uv).rg;
    uint alphaType = uint(round(clamp(materialMeta.x, 0.0, 1.0) * 255.0));

    float metallic = texture(textures[nonuniformEXT(metallicIndex)], uv).r;
    float roughness = texture(textures[nonuniformEXT(roughnessIndex)], uv).r;
    vec4 emissiveSample = texture(textures[nonuniformEXT(emissiveIndex)], uv);
    vec3 emissive = emissiveSample.rgb;
    uint materialType = uint(round(clamp(materialMeta.y, 0.0, 1.0) * 255.0));

    metallic = clamp(metallic, 0.0, 1.0);
    roughness = clamp(roughness, 0.04, 1.0);

    vec3 worldPos = ReconstructWorldPos(uv, depth);
    vec3 viewDir = normalize(scene.cameraPosition.xyz - worldPos);
    if (twoSidedFoliage && dot(normal, viewDir) < 0.0)
    {
        normal = -normal;
    }

    vec3 rawLightDir = scene.lightDirection.xyz;
    float lightLen = length(rawLightDir);
    vec3 lightDir = (lightLen > 0.001) ? normalize(-rawLightDir) : vec3(0.0, 1.0, 0.0);
    vec3 directionalRadiance = scene.lightColor.rgb * max(scene.lightDirection.w, 0.0);
    float shadow = ComputeDirectionalShadow(worldPos, normal, lightDir, uv);
    // Keep emissive fully independent from shadowing: emissive-marked pixels
    // bypass directional shadow attenuation in both RT and CSM paths.
    float emissivePeak = max(emissive.r, max(emissive.g, emissive.b));
    float emissiveBypass = smoothstep(0.02, 0.10, emissivePeak);
    shadow = mix(shadow, 1.0, emissiveBypass);
    if (twoSidedFoliage)
    {
        shadow = max(shadow, 0.45);
    }
    vec3 directional = EvaluateBRDF(
        normal,
        viewDir,
        lightDir,
        directionalRadiance * shadow,
        albedo,
        metallic,
        roughness,
        twoSidedFoliage);

    vec3 localLights = ComputeLocalLights(worldPos, normal, viewDir, albedo, metallic, roughness, twoSidedFoliage);

    vec3 ambient = albedo * scene.skylightColorIntensity.rgb * scene.skylightColorIntensity.a * ao;
    vec3 iblDiffuse = vec3(0.0);
    vec3 iblSpecular = vec3(0.0);

    if (scene.iblParams.x != 0u && scene.iblParams.z != 0xFFFFFFFFu)
    {
        vec3 iblTint = scene.iblTintIntensity.rgb * scene.iblTintIntensity.a;
        vec3 irradiance = SampleEnvironmentFaces(normal, 5.0, scene.iblDiffuseFacesA, scene.iblDiffuseFacesB);

        vec3 F0 = mix(vec3(0.04), albedo, metallic);
        float NoV = clamp(dot(normal, viewDir), 0.001, 1.0);
        vec3 F = FresnelSchlick(NoV, F0);
        vec3 kD = (vec3(1.0) - F) * (1.0 - metallic);
        iblDiffuse = irradiance * albedo * kD * iblTint;

        vec3 reflectionDir = reflect(-viewDir, normal);
        float specularLod = roughness * 6.0;
        vec3 prefiltered = SampleEnvironmentFaces(reflectionDir, specularLod, scene.iblSpecularFacesA, scene.iblSpecularFacesB);

        uint brdfTexIndex = scene.iblParams.z;
        vec2 brdf = texture(textures[nonuniformEXT(brdfTexIndex)], vec2(NoV, roughness)).rg;
        iblSpecular = prefiltered * (F0 * brdf.x + brdf.y) * iblTint;

        ambient = vec3(0.0);
    }

    vec3 lit = ambient + directional + localLights + iblDiffuse + iblSpecular + emissive;
    if (materialType == MATERIAL_TYPE_UNLIT)
    {
        lit = albedo + emissive;
    }
    else if (materialType == MATERIAL_TYPE_TRANSLUCENT)
    {
        float backScatter = max(dot(-normal, lightDir), 0.0);
        float transluencyStrength = clamp(1.0 - roughness, 0.0, 1.0) * 0.45;
        lit += backScatter * directionalRadiance * shadow * albedo * transluencyStrength;
    }

    if (scene.postProcessParamsA.x > 0.5)
    {
        float fogDensity = max(scene.postProcessParamsA.y, 0.0);
        if (fogDensity > 0.0)
        {
            float viewDistance = length(scene.cameraPosition.xyz - worldPos);
            float fogFactor = 1.0 - exp(-fogDensity * viewDistance);
            fogFactor = clamp(fogFactor, 0.0, 1.0);
            lit = mix(lit, scene.postProcessParamsC.rgb, fogFactor);
        }
    }

    float exposureMode = scene.postProcessParamsA.z;
    if (exposureMode > 0.5)
    {
        float exposureValue = max(scene.postProcessParamsA.w, 0.0);
        if (exposureMode > 1.5)
        {
            float luminance = max(dot(lit, vec3(0.2126, 0.7152, 0.0722)), 1e-4);
            float autoExposure = clamp(0.18 / luminance, 0.25, 4.0);
            exposureValue *= autoExposure;
        }
        lit *= exposureValue;
    }

    float outAlpha = 1.0;
    if (materialType == MATERIAL_TYPE_TRANSLUCENT || alphaType == ALPHA_TYPE_TRANSPARENT)
    {
        outAlpha = opacity;
    }
    outColor = vec4(lit, outAlpha);
}
