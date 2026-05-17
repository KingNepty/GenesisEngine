#version 460
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_scalar_block_layout : require

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D textures[1024];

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
};

layout(set = 1, binding = 0, scalar) readonly buffer TileDispatchBuffer
{
    GrassGridCellDispatchGPU cells[];
};

layout(set = 1, binding = 1, scalar) readonly buffer GrassTypeBuffer
{
    GrassTypeGPU typeData;
};

layout(set = 1, binding = 2, scalar) writeonly buffer InstanceBuffer
{
    mat4 models[];
};

layout(set = 1, binding = 3, scalar) buffer CounterBuffer
{
    uint instanceCount;
    uint droppedCount;
} counterData;

layout(set = 1, binding = 4, scalar) buffer IndirectBuffer
{
    uint indexCount;
    uint instanceCount;
    uint firstIndex;
    int vertexOffset;
    uint firstInstance;
} indirectData;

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

    float encoded = textureLod(textures[nonuniformEXT(pc.terrainHeightTextureIndex)], vec2(u, v), 0.0).r;
    float signedHeight = encoded * 2.0 - 1.0;
    return signedHeight * pc.terrainMaxHeight;
}

vec3 SampleTerrainNormal(float u, float v)
{
    if (pc.terrainHeightTextureIndex == 0xFFFFFFFFu)
    {
        return vec3(0.0, 1.0, 0.0);
    }

    ivec2 texSize = textureSize(textures[nonuniformEXT(pc.terrainHeightTextureIndex)], 0);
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
        return;
    }

    float u = clamp(worldX / max(pc.terrainWidth, 0.0001), 0.0, 1.0);
    float v = clamp(worldZ / max(pc.terrainLength, 0.0001), 0.0, 1.0);

    float paintedDensity = 1.0;
    if (typeData.densityMapTextureIndex != 0xFFFFFFFFu)
    {
        paintedDensity = textureLod(textures[nonuniformEXT(typeData.densityMapTextureIndex)], vec2(u, v), 0.0).r;
    }
    if (paintedDensity <= 0.0001)
    {
        return;
    }

    vec4 terrainWeights = vec4(1.0, 0.0, 0.0, 0.0);
    if (pc.terrainWeightTextureIndex != 0xFFFFFFFFu)
    {
        terrainWeights = textureLod(textures[nonuniformEXT(pc.terrainWeightTextureIndex)], vec2(u, v), 0.0);
    }

    float layerFactor = EvaluateLayerFactor(terrainWeights);
    if (layerFactor <= 0.0001)
    {
        return;
    }

    float patchNoise = Hash01(uint(cell.cellX) * 92821u, uint(cell.cellZ) * 68917u, seed, candidateIndex * 7u + 5u);
    float patchFactor = patchNoise > typeData.patchThreshold ? 1.0 : 0.0;
    if (patchFactor <= 0.0)
    {
        return;
    }

    float terrainHeight = SampleTerrainHeight(u, v);
    if (terrainHeight < typeData.minHeight || terrainHeight > typeData.maxHeight)
    {
        return;
    }

    vec3 terrainNormal = SampleTerrainNormal(u, v);
    float slope = degrees(acos(clamp(dot(terrainNormal, vec3(0.0, 1.0, 0.0)), -1.0, 1.0)));
    if (slope < typeData.minSlope || slope > typeData.maxSlope)
    {
        return;
    }

    float finalDensity = paintedDensity * layerFactor * patchFactor * typeData.density;
    float densityRoll = Hash01(uint(cell.cellX), uint(cell.cellZ), seed, candidateIndex * 11u + 17u);
    if (densityRoll > finalDensity)
    {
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
