#version 460
#extension GL_EXT_nonuniform_qualifier : require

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
    vec4 pointPosRadius[32];
    vec4 pointColorIntensity[32];
    vec4 spotPosRange[32];
    vec4 spotDirCosOuter[32];
    vec4 spotColorIntensity[32];
    vec4 spotConeParams[32];
    uvec4 tileConfig;
    uint tilePointMasks[160 * 90];
    uint tileSpotMasks[160 * 90];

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
    float a = scene.projMatrix[2][2];
    float b = scene.projMatrix[3][2];
    float viewZ = b / (-depth - a);
    return max(0.0, -viewZ);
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

    vec2 uv = gl_FragCoord.xy / depthSize;
    uv = clamp(uv, vec2(0.001), vec2(0.999));

    float depth = texture(textures[nonuniformEXT(depthTexIdx)], uv).r;
    if (depth <= 0.00001)
    {
        outColor = vec4(1.0);
        return;
    }

    float linearDepth = LinearizeDepth(depth);
    float vis = 1.0 - exp(-linearDepth * 0.08);
    vis = clamp(vis, 0.0, 1.0);
    outColor = vec4(vis, vis, vis, 1.0);
}
