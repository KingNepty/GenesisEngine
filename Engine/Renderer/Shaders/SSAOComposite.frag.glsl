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

void main()
{
    uint aoTexIdx = pc.transformIndex;
    uint depthTexIdx = pc.materialIndex;
    vec2 aoSize = vec2(textureSize(textures[nonuniformEXT(aoTexIdx)], 0));
    vec2 fullSize = vec2(textureSize(textures[nonuniformEXT(depthTexIdx)], 0));
    if (aoSize.x <= 0.0 || aoSize.y <= 0.0 || fullSize.x <= 0.0 || fullSize.y <= 0.0)
    {
        outColor = vec4(1.0);
        return;
    }

    vec2 uv = gl_FragCoord.xy / fullSize;
    float ao = texture(textures[nonuniformEXT(aoTexIdx)], uv).r;
    ao = clamp(ao, 0.0, 1.0);

    // Full-frame AO darkening should stay conservative; this pass is applied on
    // top of already lit color, so aggressive alpha quickly crushes highlights.
    float intensity = clamp(scene.ssaoParams.w, 0.0, 4.0);
    float effectiveIntensity = clamp(intensity * 0.35, 0.0, 1.0);
    float perceptualAo = pow(ao, 0.85);
    float alpha = clamp((1.0 - perceptualAo) * effectiveIntensity, 0.0, 0.65);
    outColor = vec4(0.0, 0.0, 0.0, alpha);
}
