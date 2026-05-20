#version 450
#extension GL_EXT_nonuniform_qualifier : require

layout(set = 0, binding = 0) uniform sampler2D textures[1024];

#include "Shared/GpuMaterial.glslinc"

#define ALPHA_TYPE_OPAQUE 0u
#define ALPHA_TYPE_MASKED 1u
#define ALPHA_TYPE_TRANSPARENT 2u
const uint kInvalidTextureIndex = 0xFFFFFFFFu;

layout(set = 1, binding = 2) readonly buffer SceneDataBuffer
{
    mat4 viewMatrix;
    mat4 projMatrix;
    mat4 viewProjMatrix;
    vec4 cameraPosition;

    vec4 lightDirection;
    vec4 lightColor;
} scene;

layout(push_constant) uniform PC
{
    uint transformIndex;
    uint materialIndex;
    uint auxIndex0;
    uint auxIndex1;
    uint packed0;
    uint packed1;
    uint flags;
    uint reserved;
} pc;

layout(location = 0) in vec2 fragTexCoord;
layout(location = 1) in flat uint fragMaterialIndex;
layout(location = 2) in vec3 fragWorldPos;
layout(location = 3) in vec3 fragWorldNormal;

layout(location = 0) out vec4 outColor;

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
        return uv;
    }
    return clamp(uv, vec2(0.0), vec2(1.0));
}

vec2 ProjectViewPosToUv(vec3 viewPos)
{
    vec4 clip = scene.projMatrix * vec4(viewPos, 1.0);
    if (abs(clip.w) <= 1e-6)
    {
        return vec2(-1.0);
    }

    vec2 ndc = clip.xy / clip.w;
    return ndc * 0.5 + 0.5;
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

void main()
{
    uint sceneTexIdx = pc.auxIndex0;
    if (sceneTexIdx == 0xFFFFFFFFu)
    {
        discard;
    }

    const float kIorMin = 1.0;
    const float kIorMax = 2.5;
    const float kThicknessMin = 0.0;
    const float kThicknessMax = 0.5;

    GpuMaterial mat = materials[fragMaterialIndex];
    vec2 materialUv = ComputeMaterialUv(mat, fragTexCoord);
    vec4 sampled = vec4(1.0);
    if (mat.textureIndex != kInvalidTextureIndex)
    {
        sampled = texture(textures[nonuniformEXT(mat.textureIndex)], materialUv);
    }
    vec4 albedo = sampled * mat.baseColor;
    float opacity = ResolveMaterialOpacity(mat, sampled.a);

    if (mat.alphaType == ALPHA_TYPE_MASKED && opacity < mat.alphaCutoff)
    {
        discard;
    }

    vec2 sceneSize = vec2(textureSize(textures[nonuniformEXT(sceneTexIdx)], 0));
    if (sceneSize.x <= 0.0 || sceneSize.y <= 0.0)
    {
        discard;
    }

    vec2 texel = 1.0 / sceneSize;
    vec2 currentUv = clamp(gl_FragCoord.xy / sceneSize, texel, vec2(1.0) - texel);

    vec3 surfacePosVs = (scene.viewMatrix * vec4(fragWorldPos, 1.0)).xyz;
    vec3 normalVs = normalize((scene.viewMatrix * vec4(fragWorldNormal, 0.0)).xyz);
    vec3 viewDirVs = normalize(-surfacePosVs);

    // Translucent authoring encodes IOR in specular [0..1] -> [1.0..2.5], thickness in roughness via inverse mapping.
    float ior = mix(kIorMin, kIorMax, clamp(mat.specular, 0.0, 1.0));
    float thickness = mix(kThicknessMin, kThicknessMax, clamp(1.0 - mat.roughness, 0.0, 1.0));
    float distortionStrength = clamp((ior - 1.0) / max(kIorMax - 1.0, 1e-5), 0.0, 1.0);

    vec3 orientedNormal = (dot(normalVs, viewDirVs) >= 0.0) ? normalVs : -normalVs;
    vec3 refractedDirVs = refract(-viewDirVs, orientedNormal, 1.0 / ior);
    vec2 refractedUv = currentUv;

    if (dot(refractedDirVs, refractedDirVs) > 1e-5)
    {
        vec2 projectedUv = ProjectViewPosToUv(surfacePosVs + refractedDirVs * thickness);
        if (all(greaterThanEqual(projectedUv, texel)) &&
            all(lessThanEqual(projectedUv, vec2(1.0) - texel)))
        {
            refractedUv = mix(currentUv, projectedUv, distortionStrength);
        }
    }

    vec3 sceneRefracted = texture(textures[nonuniformEXT(sceneTexIdx)], refractedUv).rgb;
    vec3 tintedRefraction = sceneRefracted * mix(vec3(1.0), albedo.rgb, 0.35);

    float NoV = clamp(dot(orientedNormal, viewDirVs), 0.0, 1.0);
    float fresnel = pow(1.0 - NoV, 5.0);
    float lightIntensity = max(scene.lightDirection.w, 0.0);
    vec3 rim = scene.lightColor.rgb * lightIntensity * fresnel * (0.02 + 0.08 * distortionStrength);

    // Preserve alpha-driven transparency for blending; refraction color remains separate.
    vec3 finalColor = tintedRefraction + rim;
    outColor = vec4(finalColor, opacity);
}
