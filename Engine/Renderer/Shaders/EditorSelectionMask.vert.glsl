#version 450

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

layout(push_constant) uniform PC
{
    uint transformIndex;
    uint materialIndex;
} pc;

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inTexCoord;
layout(location = 3) in vec4 inTangent;

layout(location = 0) out vec2 fragTexCoord;
layout(location = 1) out flat uint fragMaterialIndex;

void main()
{
    uint drawIndex = pc.transformIndex + gl_InstanceIndex;
    mat4 mvp = transforms[drawIndex].mvp;

    gl_Position = mvp * vec4(inPosition, 1.0);
    fragTexCoord = inTexCoord;
    fragMaterialIndex = drawIndex;
}