#version 450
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
};

layout(set = 1, binding = 1) readonly buffer MaterialBuffer
{
    GpuMaterial materials[];
};

layout(location = 0) in vec2 fragTexCoord;
layout(location = 1) in flat uint fragMaterialIndex;
layout(location = 2) in vec3 fragWorldPos;
layout(location = 3) in vec3 fragWorldNormal;

layout(location = 0) out vec4 outAlbedoAo;
layout(location = 1) out vec4 outNormal;
layout(location = 2) out float outMetallic;
layout(location = 3) out float outRoughness;
layout(location = 4) out vec4 outEmissive;

void main()
{
    GpuMaterial mat = materials[fragMaterialIndex];

    vec4 sampled = texture(textures[nonuniformEXT(mat.textureIndex)], fragTexCoord);
    vec4 base = sampled * mat.baseColor;

    if (mat.alphaType == 1u && base.a < mat.alphaCutoff)
    {
        discard;
    }

    vec3 n = normalize(fragWorldNormal);
    outAlbedoAo = vec4(base.rgb, 1.0);
    outNormal = vec4(n * 0.5 + 0.5, 1.0);
    outMetallic = clamp(mat.metallic, 0.0, 1.0);
    outRoughness = clamp(mat.roughness, 0.04, 1.0);
    outEmissive = vec4(0.0, 0.0, 0.0, 1.0);
}
