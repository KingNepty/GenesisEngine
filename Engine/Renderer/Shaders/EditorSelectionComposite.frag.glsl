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
} scene;

layout(push_constant) uniform PC
{
    uint transformIndex;
    uint materialIndex;
} pc;

layout(location = 0) in vec2 fragUv;
layout(location = 0) out vec4 outColor;

void main()
{
    uint edgeTexIdx = pc.transformIndex;
    float edge = texture(textures[nonuniformEXT(edgeTexIdx)], fragUv).r;
    outColor = vec4(scene.editorSelectionColor.rgb, edge * scene.editorSelectionColor.a);
}
