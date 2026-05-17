#version 460
#extension GL_EXT_scalar_block_layout : require

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

struct GrassGridCellDispatchGPU
{
    int cellX;
    int cellZ;
    uint grassTypeIndex;
    uint seed;
};

struct GrassTypeGPU
{
    uint seed;
    uint candidatesPerAxis;
    uint densityMapTextureIndex;
    uint terrainLayerMaskCount;

    float cellSize;
    float density;
    float cullDistance;
    float jitterStrength;

    float patchScale;
    float patchThreshold;
    float minScale;
    float maxScale;
    float minHeight;

    float maxHeight;
    float minSlope;
    float maxSlope;
    float padding0;

    int terrainLayerIndices[4];
    float terrainLayerMinWeights[4];
    float terrainLayerInfluences[4];

    uint layerBlendMode;
    uint spawnMode;
    uint inclusionMaskTextureIndex;
    uint exclusionMaskTextureIndex;
};

layout(set = 0, binding = 0, scalar) readonly buffer TileDispatchBuffer
{
    GrassGridCellDispatchGPU cells[];
};

layout(set = 0, binding = 1, scalar) readonly buffer GrassTypeBuffer
{
    GrassTypeGPU typeData;
};

layout(set = 0, binding = 2, scalar) writeonly buffer InstanceBuffer
{
    mat4 models[];
};

layout(set = 0, binding = 3, scalar) buffer CounterBuffer
{
    uint instanceCount;
    uint droppedCount;
    uint rejectOutOfBoundsCount;
    uint rejectInclusionCount;
    uint rejectExclusionCount;
    uint rejectLayerCount;
    uint rejectPatchCount;
    uint rejectHeightCount;
    uint rejectSlopeCount;
    uint rejectDensityCount;
} counterData;

layout(set = 0, binding = 4, scalar) buffer IndirectBuffer
{
    uint indexCount;
    uint instanceCount;
    uint firstIndex;
    int vertexOffset;
    uint firstInstance;
} indirectData;

layout(set = 0, binding = 5) uniform sampler2D terrainHeightTexture;
layout(set = 0, binding = 6) uniform sampler2D terrainWeightTexture;
layout(set = 0, binding = 7) uniform sampler2D densityMapTexture;
layout(set = 0, binding = 8) uniform sampler2D inclusionMaskTexture;
layout(set = 0, binding = 9) uniform sampler2D exclusionMaskTexture;

layout(push_constant) uniform PushConstants
{
    mat4 terrainWorld;
    float terrainWidth;
    float terrainLength;
    float terrainMaxHeight;
    uint cellCount;
    uint maxGeneratedInstances;
    uint terrainHeightTextureIndex;
    uint terrainWeightTextureIndex;
} pc;

#define SPAWN_MODE_AUTOMATIC 0u
#define SPAWN_MODE_PAINTED_INCLUSION 1u
#define SPAWN_MODE_AUTOMATIC_WITH_EXCLUSION 2u
#define SPAWN_MODE_AUTOMATIC_WITH_INCLUSION_AND_EXCLUSION 3u

uint HashUint(uint x)
{
    x ^= x >> 16u;
    x *= 0x7FEB352Du;
    x ^= x >> 15u;
    x *= 0x846CA68Bu;
    x ^= x >> 16u;
    return x;
}

float Hash01(uint a, uint b, uint c, uint d)
{
    uint h = a;
    h = HashUint(h ^ b);
    h = HashUint(h ^ c);
    h = HashUint(h ^ d);
    return float(h) * (1.0 / 4294967295.0);
}

float SampleTerrainHeight(float u, float v)
{
    if (pc.terrainHeightTextureIndex == 0xFFFFFFFFu)
    {
        return 0.0;
    }

    float encoded = textureLod(terrainHeightTexture, vec2(u, v), 0.0).r;
    float signedHeight = encoded * 2.0 - 1.0;
    return signedHeight * pc.terrainMaxHeight;
}

vec3 SampleTerrainNormal(float u, float v)
{
    if (pc.terrainHeightTextureIndex == 0xFFFFFFFFu)
    {
        return vec3(0.0, 1.0, 0.0);
    }

    ivec2 texSize = textureSize(terrainHeightTexture, 0);
    vec2 texel = vec2(1.0) / vec2(max(texSize, ivec2(1)));

    float hL = SampleTerrainHeight(clamp(u - texel.x, 0.0, 1.0), v);
    float hR = SampleTerrainHeight(clamp(u + texel.x, 0.0, 1.0), v);
    float hD = SampleTerrainHeight(u, clamp(v - texel.y, 0.0, 1.0));
    float hU = SampleTerrainHeight(u, clamp(v + texel.y, 0.0, 1.0));

    float dX = (hR - hL) / max(pc.terrainWidth * texel.x * 2.0, 0.0001);
    float dZ = (hU - hD) / max(pc.terrainLength * texel.y * 2.0, 0.0001);

    vec3 n = normalize(vec3(-dX, 1.0, -dZ));
    if (any(notEqual(n, n)))
    {
        return vec3(0.0, 1.0, 0.0);
    }

    return n;
}

float EvaluateLayerFactor(vec4 weights)
{
    if (typeData.terrainLayerMaskCount == 0u)
    {
        return 1.0;
    }

    if (typeData.layerBlendMode == 0u)
    {
        for (uint i = 0u; i < min(typeData.terrainLayerMaskCount, 4u); ++i)
        {
            int layer = typeData.terrainLayerIndices[i];
            if (layer < 0 || layer > 3)
            {
                continue;
            }
            float w = weights[layer];
            if (w >= typeData.terrainLayerMinWeights[i])
            {
                return 1.0;
            }
        }
        return 0.0;
    }

    if (typeData.layerBlendMode == 1u)
    {
        for (uint i = 0u; i < min(typeData.terrainLayerMaskCount, 4u); ++i)
        {
            int layer = typeData.terrainLayerIndices[i];
            if (layer < 0 || layer > 3)
            {
                continue;
            }
            float w = weights[layer];
            if (w < typeData.terrainLayerMinWeights[i])
            {
                return 0.0;
            }
        }
        return 1.0;
    }

    float sum = 0.0;
    for (uint i = 0u; i < min(typeData.terrainLayerMaskCount, 4u); ++i)
    {
        int layer = typeData.terrainLayerIndices[i];
        if (layer < 0 || layer > 3)
        {
            continue;
        }
        sum += weights[layer] * typeData.terrainLayerInfluences[i];
    }
    return clamp(sum, 0.0, 1.0);
}

void main()
{
    uint cellIndex = gl_GlobalInvocationID.x;
    uint candidateIndex = gl_GlobalInvocationID.y;

    uint candidatesPerAxis = max(typeData.candidatesPerAxis, 1u);
    uint candidatesPerCell = candidatesPerAxis * candidatesPerAxis;

    if (cellIndex >= pc.cellCount || candidateIndex >= candidatesPerCell)
    {
        return;
    }

    GrassGridCellDispatchGPU cell = cells[cellIndex];
    uint seed = typeData.seed ^ cell.seed;

    uint cx = candidateIndex % candidatesPerAxis;
    uint cz = candidateIndex / candidatesPerAxis;

    vec2 baseUV = (vec2(float(cx), float(cz)) + vec2(0.5)) / float(candidatesPerAxis);
    vec2 jitter = vec2(
        Hash01(uint(cell.cellX), uint(cell.cellZ), seed, candidateIndex * 19u + 1u),
        Hash01(uint(cell.cellX), uint(cell.cellZ), seed, candidateIndex * 19u + 7u));
    jitter = (jitter * 2.0 - 1.0) * (typeData.jitterStrength / float(candidatesPerAxis));

    vec2 localCellUV = clamp(baseUV + jitter, 0.0, 1.0);
    float worldX = (float(cell.cellX) + localCellUV.x) * typeData.cellSize;
    float worldZ = (float(cell.cellZ) + localCellUV.y) * typeData.cellSize;

    if (worldX < 0.0 || worldX > pc.terrainWidth || worldZ < 0.0 || worldZ > pc.terrainLength)
    {
        atomicAdd(counterData.rejectOutOfBoundsCount, 1u);
        return;
    }

    float u = clamp(worldX / max(pc.terrainWidth, 0.0001), 0.0, 1.0);
    float v = clamp(worldZ / max(pc.terrainLength, 0.0001), 0.0, 1.0);

    float inclusionFactor = 1.0;
    if (typeData.spawnMode == SPAWN_MODE_PAINTED_INCLUSION)
    {
        if (typeData.inclusionMaskTextureIndex != 0xFFFFFFFFu)
        {
            inclusionFactor = textureLod(inclusionMaskTexture, vec2(u, v), 0.0).r;
        }
        else if (typeData.densityMapTextureIndex != 0xFFFFFFFFu)
        {
            inclusionFactor = textureLod(densityMapTexture, vec2(u, v), 0.0).r;
        }
    }
    else if (typeData.spawnMode == SPAWN_MODE_AUTOMATIC_WITH_INCLUSION_AND_EXCLUSION)
    {
        if (typeData.inclusionMaskTextureIndex != 0xFFFFFFFFu)
        {
            inclusionFactor = textureLod(inclusionMaskTexture, vec2(u, v), 0.0).r;
        }
    }
    if (inclusionFactor <= 0.0001)
    {
        atomicAdd(counterData.rejectInclusionCount, 1u);
        return;
    }

    float exclusionFactor = 1.0;
    if (typeData.spawnMode == SPAWN_MODE_AUTOMATIC_WITH_EXCLUSION
        || typeData.spawnMode == SPAWN_MODE_AUTOMATIC_WITH_INCLUSION_AND_EXCLUSION)
    {
        if (typeData.exclusionMaskTextureIndex != 0xFFFFFFFFu)
        {
            float exclusionSample = textureLod(exclusionMaskTexture, vec2(u, v), 0.0).r;
            exclusionFactor = 1.0 - exclusionSample;
        }
    }
    if (exclusionFactor <= 0.0001)
    {
        atomicAdd(counterData.rejectExclusionCount, 1u);
        return;
    }

    vec4 terrainWeights = vec4(1.0, 0.0, 0.0, 0.0);
    if (pc.terrainWeightTextureIndex != 0xFFFFFFFFu)
    {
        terrainWeights = textureLod(terrainWeightTexture, vec2(u, v), 0.0);
    }

    float layerFactor = EvaluateLayerFactor(terrainWeights);
    if (layerFactor <= 0.0001)
    {
        atomicAdd(counterData.rejectLayerCount, 1u);
        return;
    }

    float patchNoise = 1.0;
    if (typeData.patchScale > 0.0)
    {
        vec2 patchSample = floor(vec2(worldX, worldZ) * typeData.patchScale);
        patchNoise = Hash01(
            uint(int(patchSample.x)),
            uint(int(patchSample.y)),
            seed,
            candidateIndex * 7u + 5u);
    }
    float patchFactor = patchNoise > typeData.patchThreshold ? 1.0 : 0.0;
    if (patchFactor <= 0.0)
    {
        atomicAdd(counterData.rejectPatchCount, 1u);
        return;
    }

    float terrainHeight = SampleTerrainHeight(u, v);
    float heightFactor = (terrainHeight >= typeData.minHeight && terrainHeight <= typeData.maxHeight) ? 1.0 : 0.0;
    if (heightFactor <= 0.0)
    {
        atomicAdd(counterData.rejectHeightCount, 1u);
        return;
    }

    vec3 terrainNormal = SampleTerrainNormal(u, v);
    float slope = degrees(acos(clamp(dot(terrainNormal, vec3(0.0, 1.0, 0.0)), -1.0, 1.0)));
    float slopeFactor = (slope >= typeData.minSlope && slope <= typeData.maxSlope) ? 1.0 : 0.0;
    if (slopeFactor <= 0.0)
    {
        atomicAdd(counterData.rejectSlopeCount, 1u);
        return;
    }

    float finalDensity = typeData.density
        * layerFactor
        * heightFactor
        * slopeFactor
        * patchFactor
        * inclusionFactor
        * exclusionFactor;
    float densityRoll = Hash01(uint(cell.cellX), uint(cell.cellZ), seed, candidateIndex * 11u + 17u);
    if (densityRoll > finalDensity)
    {
        atomicAdd(counterData.rejectDensityCount, 1u);
        return;
    }

    float scaleRand = Hash01(uint(cell.cellX), uint(cell.cellZ), seed, candidateIndex * 13u + 3u);
    float scale = mix(typeData.minScale, typeData.maxScale, scaleRand);
    float yaw = Hash01(uint(cell.cellX), uint(cell.cellZ), seed, candidateIndex * 17u + 9u) * 6.28318530718;

    vec3 up = normalize(terrainNormal);
    vec3 tangent = normalize(abs(up.y) > 0.999 ? vec3(1.0, 0.0, 0.0) : cross(vec3(0.0, 1.0, 0.0), up));
    vec3 bitangent = normalize(cross(up, tangent));

    float c = cos(yaw);
    float s = sin(yaw);
    vec3 right = normalize(tangent * c + bitangent * s);
    vec3 forward = normalize(-tangent * s + bitangent * c);

    mat4 localModel = mat4(
        vec4(right * scale, 0.0),
        vec4(up * scale, 0.0),
        vec4(forward * scale, 0.0),
        vec4(worldX, terrainHeight, worldZ, 1.0));

    mat4 worldModel = pc.terrainWorld * localModel;

    uint outIndex = atomicAdd(counterData.instanceCount, 1u);
    if (outIndex >= pc.maxGeneratedInstances)
    {
        atomicAdd(counterData.droppedCount, 1u);
        return;
    }

    models[outIndex] = worldModel;
    atomicMax(indirectData.instanceCount, outIndex + 1u);
}
