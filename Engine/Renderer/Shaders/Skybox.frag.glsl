#version 460
#extension GL_EXT_nonuniform_qualifier : require

#define MAX_POINT_LIGHTS 32
#define MAX_SPOT_LIGHTS 32
#define TILE_MAX_X 160
#define TILE_MAX_Y 90
#define TILE_MAX_COUNT (TILE_MAX_X * TILE_MAX_Y)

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
} scene;

layout(push_constant) uniform PC
{
    uint transformIndex;
    uint materialIndex;
} pc;

layout(location = 0) in vec2 fragUv;
layout(location = 0) out vec4 outColor;

const uint SKYBOX_MODE_GRADIENT = 0u;
const uint SKYBOX_MODE_CUBEMAP = 1u;
const uint INVALID_TEX_INDEX = 0xFFFFFFFFu;

vec3 ComputeWorldRayDir(vec2 uv)
{
    vec2 ndc = uv * 2.0 - 1.0;
    vec4 clip = vec4(ndc, 1.0, 1.0);
    vec4 view = inverse(scene.projMatrix) * clip;
    view /= max(abs(view.w), 1e-6);

    vec3 viewDir = normalize(view.xyz);
    mat3 invViewRot = transpose(mat3(scene.viewMatrix));
    return normalize(invViewRot * viewDir);
}

vec3 EvaluateGradient(vec3 dir)
{
    float upT = clamp(dir.y * 0.5 + 0.5, 0.0, 1.0);
    float exponent = max(scene.skyboxParams.y, 0.001);
    float shaped = pow(upT, exponent);

    vec3 horizonBlend = mix(scene.skyboxGradientBottom.rgb, scene.skyboxGradientHorizon.rgb, smoothstep(0.0, 0.5, shaped));
    vec3 sky = mix(horizonBlend, scene.skyboxGradientTop.rgb, smoothstep(0.45, 1.0, shaped));
    return sky;
}

void CubemapDirectionToFaceUv(vec3 dir, out uint face, out vec2 uv)
{
    vec3 a = abs(dir);
    if (a.x >= a.y && a.x >= a.z)
    {
        if (dir.x >= 0.0)
        {
            face = 0u; // +X
            uv = vec2(-dir.z, -dir.y) / a.x;
        }
        else
        {
            face = 1u; // -X
            uv = vec2(dir.z, -dir.y) / a.x;
        }
    }
    else if (a.y >= a.x && a.y >= a.z)
    {
        if (dir.y >= 0.0)
        {
            face = 2u; // +Y
            uv = vec2(dir.x, dir.z) / a.y;
        }
        else
        {
            face = 3u; // -Y
            uv = vec2(dir.x, -dir.z) / a.y;
        }
    }
    else
    {
        if (dir.z >= 0.0)
        {
            face = 4u; // +Z
            uv = vec2(dir.x, -dir.y) / a.z;
        }
        else
        {
            face = 5u; // -Z
            uv = vec2(-dir.x, -dir.y) / a.z;
        }
    }

    uv = uv * 0.5 + 0.5;
}

uint GetCubemapFaceTextureIndex(uint face)
{
    if (face < 4u)
    {
        return scene.skyboxCubemapFacesA[face];
    }

    if (face == 4u)
    {
        return scene.skyboxCubemapFacesB.x;
    }

    if (face == 5u)
    {
        return scene.skyboxCubemapFacesB.y;
    }

    return INVALID_TEX_INDEX;
}

vec3 EvaluateCubemap(vec3 dir)
{
    uint face = 0u;
    vec2 uv = vec2(0.5);
    CubemapDirectionToFaceUv(dir, face, uv);

    uint texIndex = GetCubemapFaceTextureIndex(face);
    if (texIndex == INVALID_TEX_INDEX)
    {
        return EvaluateGradient(dir);
    }

    vec3 color = texture(textures[nonuniformEXT(texIndex)], uv).rgb;
    color *= scene.skyboxCubemapTintAmbient.rgb;
    color *= scene.skyboxParams.z;
    return color;
}

void main()
{
    vec3 rayDir = ComputeWorldRayDir(fragUv);
    uint mode = uint(scene.skyboxParams.x + 0.5);

    vec3 color = EvaluateGradient(rayDir);
    if (mode == SKYBOX_MODE_CUBEMAP)
    {
        color = EvaluateCubemap(rayDir);
    }

    outColor = vec4(color, 1.0);
}
