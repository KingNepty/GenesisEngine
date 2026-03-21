#version 450

/// @brief Skinned bindless vertex shader.
/// @details Applies GPU skinning from per-vertex 4-bone influences and a per-frame bone palette SSBO.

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

layout(set = 1, binding = 6) readonly buffer BonePaletteBuffer
{
    mat4 boneMatrices[];
};

layout(push_constant) uniform PC
{
    uint transformIndex;
    uint materialIndex;
} pc;

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inTexCoord;
layout(location = 3) in vec4 inTangent;
layout(location = 4) in uvec4 inBoneIndices;
layout(location = 5) in vec4 inBoneWeights;

layout(location = 0) out vec2      fragTexCoord;
layout(location = 1) out flat uint fragMaterialIndex;
layout(location = 2) out vec3      fragWorldPos;
layout(location = 3) out vec3      fragWorldNormal;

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
    mat4 mvp = transformData.mvp;
    mat4 model = transformData.model;

    vec4 skinnedPos = vec4(inPosition, 1.0);
    vec3 skinnedNormal = inNormal;

    if (transformData.skinning.z != 0u && transformData.skinning.y > 0u)
    {
        mat4 skin = BuildSkinMatrix(
            transformData.skinning.x,
            transformData.skinning.y,
            inBoneIndices,
            inBoneWeights);
        skinnedPos = skin * vec4(inPosition, 1.0);
        skinnedNormal = normalize(mat3(skin) * inNormal);
    }

    vec4 worldPos = model * skinnedPos;

    gl_Position       = mvp * skinnedPos;
    fragTexCoord      = inTexCoord;
    fragMaterialIndex = drawIndex;
    fragWorldPos      = worldPos.xyz;
    fragWorldNormal   = normalize(mat3(model) * skinnedNormal);
}
