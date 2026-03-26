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

layout(location = 0) in vec2 fragTexCoord;
layout(location = 1) in flat uint fragMaterialIndex;
layout(location = 2) in vec3 fragWorldPos;
layout(location = 3) in vec3 fragWorldNormal;

layout(location = 0) out vec4 outAlbedoAo;
layout(location = 1) out vec4 outNormal;
layout(location = 2) out float outMetallic;
layout(location = 3) out float outRoughness;
layout(location = 4) out vec4 outEmissive;
layout(location = 5) out vec2 outMaterialMeta;

vec2 RotateUvAroundCenter(vec2 uv, float radians)
{
    float c = cos(radians);
    float s = sin(radians);
    vec2 centered = uv - vec2(0.5);
    vec2 rotated = vec2(
        centered.x * c - centered.y * s,
        centered.x * s + centered.y * c);
    return rotated + vec2(0.5);
}

vec3 SampleEmissive(GpuMaterial mat, vec2 uv)
{
    uint texIdx = mat.emissiveTextureIndex;
    if (texIdx == 0xFFFFFFFFu)
    {
        texIdx = mat.textureIndex;
    }
    vec3 emissiveTex = texture(textures[nonuniformEXT(texIdx)], uv).rgb;
    return emissiveTex * mat.emissiveColor.rgb * mat.emissiveColor.w;
}

vec2 ComputeMaterialUv(GpuMaterial mat, vec2 baseUv)
{
    vec2 uv = baseUv * mat.uvTiling + mat.uvOffset;
    float rotation = mat.uvRotationSpeed;
    if (abs(rotation) > 1e-6)
    {
        uv = RotateUvAroundCenter(uv, rotation);
    }

    if (mat.uvType == 0u)
    {
        // Hardware repeat (no fract): avoids bilinear seams at tile boundaries.
        return uv;
    }
    return clamp(uv, vec2(0.0), vec2(1.0));
}

void main()
{
    GpuMaterial mat = materials[fragMaterialIndex];

    vec2 uv = ComputeMaterialUv(mat, fragTexCoord);
    vec4 sampled = texture(textures[nonuniformEXT(mat.textureIndex)], uv);
    vec4 base = sampled * mat.baseColor;

    if (mat.alphaType == 1u && base.a < mat.alphaCutoff)
    {
        discard;
    }

    vec3 n = normalize(fragWorldNormal);
    // Pack opacity into albedo alpha for deferred composition.
    outAlbedoAo = vec4(base.rgb, clamp(base.a, 0.0, 1.0));
    outNormal = vec4(n * 0.5 + 0.5, 1.0);
    outMetallic = clamp(mat.metallic, 0.0, 1.0);
    outRoughness = clamp(mat.roughness, 0.04, 1.0);
    vec3 emissiveRgb = SampleEmissive(mat, uv);
    outEmissive = vec4(emissiveRgb, 1.0);
    outMaterialMeta = vec2(
        float(mat.alphaType) / 255.0,
        float(mat.materialType) / 255.0);
}
