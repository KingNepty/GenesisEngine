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
    vec4 postProcessParamsA;
    vec4 postProcessParamsB;
    vec4 postProcessParamsC;
    vec4 postProcessParamsD;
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

layout(location = 0) in vec2 fragUv;
layout(location = 0) out vec4 outColor;

void main()
{
    uint sceneTexIdx = pc.transformIndex;
    uint bloomTexIdx = pc.materialIndex;
    float bloomIntensity = max(uintBitsToFloat(pc.auxIndex0), 0.0);

    vec3 sceneColor = texture(textures[nonuniformEXT(sceneTexIdx)], fragUv).rgb;
    vec3 bloomColor = vec3(0.0);
    if (bloomTexIdx != 0xFFFFFFFFu)
    {
        bloomColor = texture(textures[nonuniformEXT(bloomTexIdx)], fragUv).rgb;
    }

    // HDR combine before tone mapping.
    vec3 finalColor = sceneColor + bloomColor * bloomIntensity;

    if (scene.postProcessParamsB.x > 0.5)
    {
        // Reinhard tonemap.
        finalColor = finalColor / (finalColor + vec3(1.0));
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

    outColor = vec4(clamp(finalColor, vec3(0.0), vec3(1.0)), 1.0);
}
