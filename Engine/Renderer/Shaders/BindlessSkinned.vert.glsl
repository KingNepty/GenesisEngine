#version 450

/// @brief Skinned bindless vertex shader.
/// @details Applies GPU skinning from per-vertex 4-bone influences and a per-frame bone palette SSBO.

struct GpuTransform
{
    mat4 mvp;
    mat4 model;
    uvec4 skinning; // x=palette offset, y=bone count, z=enabled
    float windPhase;
    float windStrength;
    float windDirOffset;
    float windPad0;
    float windTime;
    float windSpeed;
    float windGlobalStrength;
    float windEnabled;
    vec2 windDirection;
    vec2 windPad1;
};

layout(set = 1, binding = 0) readonly buffer TransformBuffer
{
    GpuTransform transforms[];
};

layout(set = 1, binding = 6) readonly buffer BonePaletteBuffer
{
    mat4 boneMatrices[];
};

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

struct GpuDrawParameters
{
    uint materialIndex;
    uint selectionIndex;
    uint pad0;
    uint pad1;
};

layout(set = 1, binding = 7) readonly buffer DrawParameterBuffer
{
    GpuDrawParameters drawParams[];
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
layout(location = 4) out flat uint fragSelectionIndex;

const uint kWindDistributionVertexColor = 0u;
const uint kWindDistributionUniform = 1u;
const uint kWindDistributionGradient = 2u;
const uint kWindDistributionRandom = 3u;

float ComputeWindRandomMask(vec3 localPos, uint drawIndex)
{
    vec3 seed = localPos + vec3(float(drawIndex) * 0.173, float(drawIndex) * 0.317, float(drawIndex) * 0.071);
    return fract(sin(dot(seed, vec3(12.9898, 78.233, 37.719))) * 43758.5453);
}

vec3 ApplyWindToLocalPosition(uint drawIndex, vec3 localPos, mat4 model, float vertexWindMask)
{
    GpuTransform tr = transforms[drawIndex];
    GpuMaterial mat = materials[drawParams[drawIndex].materialIndex];

    if (tr.windEnabled < 0.5 || mat.windEnabled == 0u)
    {
        return localPos;
    }

    vec2 dir = tr.windDirection;
    float dirLenSq = dot(dir, dir);
    if (dirLenSq < 1e-6)
    {
        dir = vec2(1.0, 0.0);
    }
    else
    {
        dir *= inversesqrt(dirLenSq);
    }

    float angle = tr.windDirOffset;
    float c = cos(angle);
    float s = sin(angle);
    vec2 dirRot = vec2(dir.x * c - dir.y * s, dir.x * s + dir.y * c);

    mat3 model3 = mat3(model);
    mat3 invModel3 = transpose(model3);
    vec3 localDir3 = normalize(invModel3 * vec3(dirRot.x, 0.0, dirRot.y));
    vec2 localDir = normalize(localDir3.xz);

    float phase = tr.windTime * tr.windSpeed * max(mat.windFrequency, 0.0) + tr.windPhase;
    float wave1 = sin(phase + localPos.x * 0.30);
    float wave2 = sin(phase * 1.70 + localPos.z * 0.50);
    float windWave = wave1 * 0.7 + wave2 * 0.3;

    float gust = sin(tr.windTime * 0.27 + float(drawIndex) * 0.13);
    float gustScale = 1.0 + (gust * 0.5 + 0.5) * max(mat.windGustStrength, 0.0);

    float heightFactor = smoothstep(0.0, 1.0, max(localPos.y, 0.0));
    float vertexMask = clamp(vertexWindMask, 0.0, 1.0);
    float randomMask = ComputeWindRandomMask(localPos, drawIndex);
    float maskSource = vertexMask;
    if (mat.windDistributionType == kWindDistributionUniform)
    {
        maskSource = 1.0;
    }
    else if (mat.windDistributionType == kWindDistributionGradient)
    {
        maskSource = heightFactor;
    }
    else if (mat.windDistributionType == kWindDistributionRandom)
    {
        maskSource = randomMask;
    }
    else if (mat.windDistributionType != kWindDistributionVertexColor)
    {
        maskSource = vertexMask;
    }
    float stiffness = clamp(mat.windStiffness, 0.0, 1.0);
    float bendMask = pow(maskSource, mix(1.0, 4.0, stiffness));

    float displacement = windWave
        * tr.windGlobalStrength
        * tr.windStrength
        * max(mat.windAmplitude, 0.0)
        * gustScale
        * bendMask;

    localPos.xz += localDir * displacement;
    return localPos;
}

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

    skinnedPos.xyz = ApplyWindToLocalPosition(drawIndex, skinnedPos.xyz, model, inTangent.w);

    vec4 worldPos = model * skinnedPos;
    GpuDrawParameters drawParamsData = drawParams[drawIndex];

    gl_Position       = mvp * skinnedPos;
    fragTexCoord      = inTexCoord;
    fragMaterialIndex = drawParamsData.materialIndex;
    fragWorldPos      = worldPos.xyz;
    fragWorldNormal   = normalize(mat3(model) * skinnedNormal);
    fragSelectionIndex = drawParamsData.selectionIndex;
}
