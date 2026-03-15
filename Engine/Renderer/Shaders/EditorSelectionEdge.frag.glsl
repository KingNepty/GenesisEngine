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
layout(location = 0) out float outEdge;

void main()
{
    uint maskTexIdx = pc.transformIndex;
    vec2 texelSize = 1.0 / vec2(textureSize(textures[nonuniformEXT(maskTexIdx)], 0));
    float sampleRadius = max(scene.editorSelectionParams.x, 1.0);
    vec2 dx = vec2(texelSize.x * sampleRadius, 0.0);
    vec2 dy = vec2(0.0, texelSize.y * sampleRadius);

    float center = texture(textures[nonuniformEXT(maskTexIdx)], fragUv).r;
    float left = texture(textures[nonuniformEXT(maskTexIdx)], fragUv - dx).r;
    float right = texture(textures[nonuniformEXT(maskTexIdx)], fragUv + dx).r;
    float up = texture(textures[nonuniformEXT(maskTexIdx)], fragUv - dy).r;
    float down = texture(textures[nonuniformEXT(maskTexIdx)], fragUv + dy).r;

    float edge = abs(right - left) + abs(down - up) + abs(center - left) + abs(center - up);
    outEdge = clamp(edge, 0.0, 1.0);
}
