#version 450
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

    uvec4 iblDiffuseFacesA;
    uvec4 iblDiffuseFacesB;
    uvec4 iblSpecularFacesA;
    uvec4 iblSpecularFacesB;
    vec4 iblTintIntensity;
    uvec4 iblParams;
    vec4 ssaoParams;

    uvec4 deferredGBufferA;
    uvec4 deferredGBufferB;
} scene;

layout(push_constant) uniform PC
{
    uint transformIndex;
    uint materialIndex;
} pc;

layout(location = 0) out vec4 outColor;

float LinearizeDepth(float depth)
{
    // Vulkan ZO projection: recover view-space z from the projection matrix.
    float a = scene.projMatrix[2][2];
    float b = scene.projMatrix[3][2];
    float viewZ = b / (-depth - a);
    return max(0.0, -viewZ);
}

float Hash12(vec2 p)
{
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

void main()
{
    uint depthTexIdx = pc.transformIndex;
    vec2 depthSize = vec2(textureSize(textures[nonuniformEXT(depthTexIdx)], 0));
    if (depthSize.x <= 0.0 || depthSize.y <= 0.0)
    {
        outColor = vec4(1.0);
        return;
    }

    // AO runs at half resolution, so remap AO pixel-space to full-resolution depth UVs.
    vec2 uv = (gl_FragCoord.xy * 2.0) / depthSize;
    uv = clamp(uv, vec2(0.001), vec2(0.999));
    float centerDepth = texture(textures[nonuniformEXT(depthTexIdx)], uv).r;
    if (centerDepth <= 0.0001)
    {
        outColor = vec4(1.0);
        return;
    }
    float centerLinearDepth = LinearizeDepth(centerDepth);

    float enabled = scene.ssaoParams.x;
    float radius = scene.ssaoParams.y;
    float bias = scene.ssaoParams.z;
    if (enabled < 0.5)
    {
        outColor = vec4(1.0);
        return;
    }

    const int sampleCount = 8;
    float pxRadius = mix(3.0, 20.0, clamp(radius / 5.0, 0.0, 1.0));
    float radiusDepth = max(0.02, radius * 0.35);
    float depthBias = max(0.0005, bias);
    vec2 texel = 1.0 / depthSize;

    float randomAngle = Hash12(gl_FragCoord.xy) * 6.2831853;
    float c = cos(randomAngle);
    float s = sin(randomAngle);
    mat2 rot = mat2(c, -s, s, c);

    vec2 kernel[sampleCount] = vec2[](
        vec2(1.0, 0.0),
        vec2(-1.0, 0.0),
        vec2(0.0, 1.0),
        vec2(0.0, -1.0),
        vec2(0.707, 0.707),
        vec2(-0.707, 0.707),
        vec2(0.707, -0.707),
        vec2(-0.707, -0.707)
    );

    float occlusion = 0.0;
    for (int i = 0; i < sampleCount; ++i)
    {
        vec2 dir = rot * kernel[i];
        float scale = 0.45 + (float(i) / float(sampleCount - 1)) * 0.55;
        vec2 sampleUv = uv + dir * (pxRadius * scale) * texel;
        float sampleDepth = texture(textures[nonuniformEXT(depthTexIdx)], clamp(sampleUv, vec2(0.001), vec2(0.999))).r;
        float sampleLinearDepth = LinearizeDepth(sampleDepth);
        float depthDelta = centerLinearDepth - sampleLinearDepth;

        float occ = smoothstep(depthBias, depthBias + radiusDepth, depthDelta);
        float rangeWeight = 1.0 - smoothstep(radiusDepth, radiusDepth * 2.0, abs(depthDelta));
        occlusion += occ * rangeWeight;
    }

    float ao = 1.0 - (occlusion / float(sampleCount));
    ao = clamp(ao, 0.0, 1.0);
    outColor = vec4(ao, ao, ao, 1.0);
}
