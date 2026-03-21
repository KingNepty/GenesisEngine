#version 450

/// @brief Shadow depth-only vertex shader (Phase 15).
///
/// Reads the model (world) matrix from the transform SSBO and the cascade
/// view-projection from the scene data SSBO. The cascade index is passed
/// via the materialIndex push constant field (repurposed for shadow pass).

struct GpuTransform
{
    mat4 mvp;
    mat4 model;
    uvec4 skinning;
};

layout(set = 1, binding = 0) readonly buffer TransformBuffer
{
    GpuTransform transforms[];
};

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
} scene;

layout(push_constant) uniform PC
{
    uint transformIndex;
    uint cascadeIndex;
} pc;

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inTexCoord;
layout(location = 3) in vec4 inTangent;

void main()
{
    uint drawIndex = pc.transformIndex + gl_InstanceIndex;
    mat4 model = transforms[drawIndex].model;
    gl_Position = scene.cascadeViewProj[pc.cascadeIndex] * model * vec4(inPosition, 1.0);
}
