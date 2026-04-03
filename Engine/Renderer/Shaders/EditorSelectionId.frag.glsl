#version 460
#extension GL_EXT_nonuniform_qualifier : require

layout(set = 0, binding = 0) uniform sampler2D textures[1024];

struct GpuMaterial
{
    uint textureIndex;
    uint materialType;
    uint alphaType;
    uint pad0;
    vec4 baseColor;
    float roughness;
    float specular;
    float metallic;
    float alphaCutoff;
    uint uvType;
    uint pad1;
    vec2 uvTiling;
    vec2 uvOffset;
    vec2 uvScrollSpeed;
    float uvRotationSpeed;
    float windAmplitude;
    float windFrequency;
    float windStiffness;
    vec4 emissiveColor;
    uint emissiveTextureIndex;
    uint windEnabled;
    uint windDistributionType;
    float windGustStrength;
};

layout(set = 1, binding = 1) readonly buffer MaterialBuffer
{
    GpuMaterial materials[];
};

struct GpuSelectionMetadata
{
    uint objectId;
    uint flags;
    uint pad0;
    uint pad1;
};

layout(set = 1, binding = 4) readonly buffer SelectionBuffer
{
    GpuSelectionMetadata selectionMeta[];
};

layout(push_constant) uniform PC
{
    uint transformIndex;
    uint materialIndex;
} pc;

layout(location = 0) in vec2 fragTexCoord;
layout(location = 1) in flat uint fragMaterialIndex;
layout(location = 2) in vec3 fragWorldPos;
layout(location = 3) in vec3 fragWorldNormal;
layout(location = 4) in flat uint fragSelectionIndex;

layout(location = 0) out vec4 outColor;

vec4 EncodeUint(uint value)
{
    return vec4(
        float(value & 0xFFu),
        float((value >> 8u) & 0xFFu),
        float((value >> 16u) & 0xFFu),
        float((value >> 24u) & 0xFFu)) / 255.0;
}

void main()
{
    GpuMaterial mat = materials[fragMaterialIndex];
    vec4 texColor = texture(textures[nonuniformEXT(mat.textureIndex)], fragTexCoord);
    vec4 albedo = texColor * mat.baseColor;
    if (mat.alphaType == 1u && albedo.a < mat.alphaCutoff)
    {
        discard;
    }

    outColor = EncodeUint(selectionMeta[fragSelectionIndex].objectId);
}
