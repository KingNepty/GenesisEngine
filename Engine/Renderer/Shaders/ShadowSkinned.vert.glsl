#version 450

/// @brief Skinned shadow depth vertex shader.

struct GpuTransform
{
    mat4 mvp;
    mat4 model;
    uvec4 skinning; // x=palette offset, y=bone count, z=enabled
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

layout(set = 1, binding = 6) readonly buffer BonePaletteBuffer
{
    mat4 boneMatrices[];
};

layout(push_constant) uniform PC
{
    uint transformIndex;
    uint cascadeIndex;
} pc;

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inTexCoord;
layout(location = 3) in vec4 inTangent;
layout(location = 4) in uvec4 inBoneIndices;
layout(location = 5) in vec4 inBoneWeights;

mat4 BuildSkinMatrix(uint paletteOffset, uint boneCount, uvec4 indices, vec4 weights)
{
    mat4 skin = mat4(0.0);
    float sumW = 0.0;

    for (int i = 0; i < 4; ++i)
    {
        float w = weights[i];
        if (w <= 0.0)
        {
            continue;
        }

        uint boneIndex = indices[i];
        if (boneIndex >= boneCount)
        {
            continue;
        }

        skin += boneMatrices[paletteOffset + boneIndex] * w;
        sumW += w;
    }

    if (sumW <= 0.0)
    {
        return mat4(1.0);
    }

    return skin * (1.0 / sumW);
}

void main()
{
    uint drawIndex = pc.transformIndex + gl_InstanceIndex;
    GpuTransform transformData = transforms[drawIndex];

    vec4 skinnedPos = vec4(inPosition, 1.0);
    if (transformData.skinning.z != 0u && transformData.skinning.y > 0u)
    {
        mat4 skin = BuildSkinMatrix(
            transformData.skinning.x,
            transformData.skinning.y,
            inBoneIndices,
            inBoneWeights);
        skinnedPos = skin * vec4(inPosition, 1.0);
    }

    gl_Position = scene.cascadeViewProj[pc.cascadeIndex] * transformData.model * skinnedPos;
}
