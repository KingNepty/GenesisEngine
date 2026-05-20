#version 460
#extension GL_EXT_scalar_block_layout : require

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

struct ProceduralGrassChunkDispatchGPU
{
    int chunkX;
    int chunkZ;
    uint grassTypeIndex;
    uint lodIndex;
    uint cellsPerChunk;
    uint candidatesPerAxis;
    float densityMultiplier;
    float jitterMultiplier;
    float minScale;
    float maxScale;
    uint maxInstancesForChunk;
    uint chunkInstanceBaseOffset;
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
    float surfaceOffset;

    int terrainLayerIndices[4];
    float terrainLayerMinWeights[4];
    float terrainLayerInfluences[4];
    uint terrainLayerModes[4];

    uint layerBlendMode;
    uint spawnMode;
    uint inclusionMaskTextureIndex;
    uint exclusionMaskTextureIndex;
    uint alignToSurface;
    uint randomYaw;
    float cellRandomOffsetStrength;
    float cellRotationRangeDegrees;
    float densityVariationScale;
    float densityVariationStrength;
};

struct ProceduralGrassChunkCounterGPU
{
    uint acceptedCount;
    uint droppedCount;
};

struct DrawIndexedIndirectCommand
{
    uint indexCount;
    uint instanceCount;
    uint firstIndex;
    int vertexOffset;
    uint firstInstance;
};

layout(set = 0, binding = 0, scalar) readonly buffer ChunkDispatchBuffer
{
    ProceduralGrassChunkDispatchGPU chunks[];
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
    uint candidateCount;
    uint acceptedInstanceCount;
    uint generatedInstanceCount;
    uint droppedCount;
    uint bufferOverflowFlag;
    uint counterOverflowFlag;
    uint rejectOutOfBoundsCount;
    uint rejectInclusionCount;
    uint rejectExclusionCount;
    uint rejectLayerCount;
    uint rejectPatchCount;
    uint rejectHeightCount;
    uint rejectSlopeCount;
    uint rejectDensityCount;
    uint chunkCount;
    ProceduralGrassChunkCounterGPU chunkCounters[];
} counterData;

layout(set = 0, binding = 4, scalar) buffer IndirectBuffer
{
    DrawIndexedIndirectCommand commands[];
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
    uint chunkCount;
    uint maxGeneratedInstances;
    uint terrainHeightTextureIndex;
    uint terrainWeightTextureIndex;
    float cameraLocalX;
    float cameraLocalZ;
    float fadeDistance;
    float lodStartDistance;
    float lodEndDistance;
    float padding0;
    float padding1;
} pc;

#define SPAWN_MODE_AUTOMATIC 0u
#define SPAWN_MODE_PAINTED_INCLUSION 1u
#define SPAWN_MODE_AUTOMATIC_WITH_EXCLUSION 2u
#define SPAWN_MODE_AUTOMATIC_WITH_INCLUSION_AND_EXCLUSION 3u
#define LAYER_MASK_INCLUDE 0u
#define LAYER_MASK_EXCLUDE 1u

uint HashUint(uint x)
{
    x ^= x >> 16u;
    x *= 0x7FEB352Du;
    x ^= x >> 15u;
    x *= 0x846CA68Bu;
    x ^= x >> 16u;
    return x;
}

float Random01(uint seed)
{
    return float(HashUint(seed)) * (1.0 / 4294967295.0);
}

vec2 Random2(uint seedA, uint seedB)
{
    return vec2(Random01(seedA), Random01(seedB));
}

uint BuildCellSeed(
    int chunkX,
    int chunkZ,
    int cellX,
    int cellZ,
    uint grassSeed,
    uint stream)
{
    uint seed = HashUint(grassSeed);
    seed ^= HashUint(uint(chunkX));
    seed ^= HashUint(uint(chunkZ) * 1664525u);
    seed ^= HashUint(uint(cellX) * 1013904223u);
    seed ^= HashUint(uint(cellZ) * 2246822519u);
    seed ^= HashUint(stream * 3266489917u);
    return HashUint(seed);
}

uint BuildCandidateSeed(
    int chunkX,
    int chunkZ,
    int cellX,
    int cellZ,
    uint grassSeed,
    uint candidateIndex,
    uint stream)
{
    uint seed = BuildCellSeed(chunkX, chunkZ, cellX, cellZ, grassSeed, stream);
    seed ^= HashUint(candidateIndex * 668265263u);
    return HashUint(seed);
}

float DecodeTerrainHeight(float encoded)
{
    return clamp(encoded, -1.0, 1.0) * pc.terrainMaxHeight;
}

void SampleTerrainSurface(float u, float v, out float outHeight, out vec3 outNormal)
{
    outHeight = 0.0;
    outNormal = vec3(0.0, 1.0, 0.0);

    if (pc.terrainHeightTextureIndex == 0xFFFFFFFFu)
    {
        return;
    }

    ivec2 texSize = textureSize(terrainHeightTexture, 0);
    ivec2 maxCoord = max(texSize - ivec2(1), ivec2(0));

    vec2 clampedUv = clamp(vec2(u, v), vec2(0.0), vec2(1.0));
    vec2 coord = clampedUv * vec2(maxCoord);
    ivec2 c0 = ivec2(floor(coord));
    ivec2 c1 = min(c0 + ivec2(1), maxCoord);
    vec2 fracPart = coord - vec2(c0);

    float h00 = DecodeTerrainHeight(texelFetch(terrainHeightTexture, ivec2(c0.x, c0.y), 0).r);
    float h10 = DecodeTerrainHeight(texelFetch(terrainHeightTexture, ivec2(c1.x, c0.y), 0).r);
    float h01 = DecodeTerrainHeight(texelFetch(terrainHeightTexture, ivec2(c0.x, c1.y), 0).r);
    float h11 = DecodeTerrainHeight(texelFetch(terrainHeightTexture, ivec2(c1.x, c1.y), 0).r);

    float tx = fracPart.x;
    float tz = fracPart.y;
    float cellSizeX = pc.terrainWidth / max(float(maxCoord.x), 1.0);
    float cellSizeZ = pc.terrainLength / max(float(maxCoord.y), 1.0);

    vec3 edgeA;
    vec3 edgeB;
    if ((tx + tz) <= 1.0)
    {
        outHeight = h00 + (h10 - h00) * tx + (h01 - h00) * tz;
        edgeA = vec3(0.0, h01 - h00, cellSizeZ);
        edgeB = vec3(cellSizeX, h10 - h00, 0.0);
    }
    else
    {
        float sx = 1.0 - tx;
        float sz = 1.0 - tz;
        outHeight = h11 + (h01 - h11) * sx + (h10 - h11) * sz;
        edgeA = vec3(-cellSizeX, h01 - h10, cellSizeZ);
        edgeB = vec3(0.0, h11 - h10, cellSizeZ);
    }

    vec3 n = normalize(cross(edgeA, edgeB));
    if (any(notEqual(n, n)) || length(n) < 0.0001)
    {
        outNormal = vec3(0.0, 1.0, 0.0);
        return;
    }
    outNormal = n;
}

float EvaluateLayerFactor(vec4 weights)
{
    if (typeData.terrainLayerMaskCount == 0u)
    {
        return 1.0;
    }

    uint includeCount = 0u;
    for (uint i = 0u; i < min(typeData.terrainLayerMaskCount, 4u); ++i)
    {
        int layer = typeData.terrainLayerIndices[i];
        if (layer < 0 || layer > 3)
        {
            continue;
        }

        if (typeData.terrainLayerModes[i] == LAYER_MASK_EXCLUDE)
        {
            if (weights[layer] >= typeData.terrainLayerMinWeights[i])
            {
                return 0.0;
            }
            continue;
        }

        ++includeCount;
    }

    if (includeCount == 0u)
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
            if (typeData.terrainLayerModes[i] != LAYER_MASK_INCLUDE)
            {
                continue;
            }
            if (weights[layer] >= typeData.terrainLayerMinWeights[i])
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
            if (typeData.terrainLayerModes[i] != LAYER_MASK_INCLUDE)
            {
                continue;
            }
            if (weights[layer] < typeData.terrainLayerMinWeights[i])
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
        if (typeData.terrainLayerModes[i] != LAYER_MASK_INCLUDE)
        {
            continue;
        }
        sum += weights[layer] * typeData.terrainLayerInfluences[i];
    }
    return clamp(sum, 0.0, 1.0);
}

void main()
{
    uint chunkIndex = gl_GlobalInvocationID.x;
    uint candidateIndex = gl_GlobalInvocationID.y;

    if (chunkIndex >= pc.chunkCount)
    {
        return;
    }

    ProceduralGrassChunkDispatchGPU chunk = chunks[chunkIndex];
    uint cellsPerChunk = max(chunk.cellsPerChunk, 1u);
    uint candidatesPerAxis = max(chunk.candidatesPerAxis, 1u);
    uint candidatesPerCell = candidatesPerAxis * candidatesPerAxis;
    uint cellsPerChunkSquared = cellsPerChunk * cellsPerChunk;
    uint candidatesPerChunk = cellsPerChunkSquared * candidatesPerCell;

    if (candidateIndex >= candidatesPerChunk)
    {
        return;
    }

    atomicAdd(counterData.candidateCount, 1u);

    uint localCellIndex = candidateIndex / candidatesPerCell;
    uint localCandidateIndex = candidateIndex % candidatesPerCell;
    uint localCellX = localCellIndex % cellsPerChunk;
    uint localCellZ = localCellIndex / cellsPerChunk;

    int cellX = chunk.chunkX * int(cellsPerChunk) + int(localCellX);
    int cellZ = chunk.chunkZ * int(cellsPerChunk) + int(localCellZ);

    uint cx = localCandidateIndex % candidatesPerAxis;
    uint cz = localCandidateIndex / candidatesPerAxis;

    vec2 baseUV =
        (vec2(float(cx), float(cz)) + vec2(0.5))
        / float(candidatesPerAxis);

    // Debug lattice mode: keep lattice structure but randomize each candidate independently.
    vec2 candidateOffset =
        (Random2(
            BuildCandidateSeed(chunk.chunkX, chunk.chunkZ, cellX, cellZ, typeData.seed, localCandidateIndex, 6u),
            BuildCandidateSeed(chunk.chunkX, chunk.chunkZ, cellX, cellZ, typeData.seed, localCandidateIndex, 7u)) * 2.0 - 1.0)
        * typeData.cellRandomOffsetStrength
        / float(candidatesPerAxis);

    vec2 candidateUV = baseUV + candidateOffset;
    candidateUV = clamp(candidateUV, vec2(0.0), vec2(1.0));

    float worldX = (float(cellX) + candidateUV.x) * typeData.cellSize;
    float worldZ = (float(cellZ) + candidateUV.y) * typeData.cellSize;

    if (worldX < 0.0 || worldX > pc.terrainWidth || worldZ < 0.0 || worldZ > pc.terrainLength)
    {
        atomicAdd(counterData.rejectOutOfBoundsCount, 1u);
        return;
    }

    float cullDistance = max(typeData.cullDistance, 0.0);
    vec2 cameraDelta = vec2(worldX - pc.cameraLocalX, worldZ - pc.cameraLocalZ);
    float cameraDistance = length(cameraDelta);
    if (cameraDistance > cullDistance)
    {
        atomicAdd(counterData.rejectDensityCount, 1u);
        return;
    }

    float lodStartDistance = max(pc.lodStartDistance, 0.0);
    float lodEndDistance = max(pc.lodEndDistance, lodStartDistance);
    if (cameraDistance < lodStartDistance || cameraDistance >= lodEndDistance)
    {
        atomicAdd(counterData.rejectDensityCount, 1u);
        return;
    }

    float radialFade = 1.0;
    float fadeDistance = max(pc.fadeDistance, 0.0);
    if (fadeDistance > 0.0001 && cullDistance > 0.0001)
    {
        float fadeStart = max(cullDistance - fadeDistance, 0.0);
        radialFade = 1.0 - smoothstep(fadeStart, cullDistance, cameraDistance);
    }

    float u = clamp(worldX / max(pc.terrainWidth, 0.0001), 0.0, 1.0);
    float v = clamp(worldZ / max(pc.terrainLength, 0.0001), 0.0, 1.0);

    float terrainHeight = 0.0;
    vec3 terrainNormal = vec3(0.0, 1.0, 0.0);
    SampleTerrainSurface(u, v, terrainHeight, terrainNormal);
    if (terrainHeight < typeData.minHeight || terrainHeight > typeData.maxHeight)
    {
        atomicAdd(counterData.rejectHeightCount, 1u);
        return;
    }

    float slope = degrees(acos(clamp(dot(terrainNormal, vec3(0.0, 1.0, 0.0)), -1.0, 1.0)));
    if (slope < typeData.minSlope || slope > typeData.maxSlope)
    {
        atomicAdd(counterData.rejectSlopeCount, 1u);
        return;
    }

    float layerFactor = 1.0;
    if (typeData.terrainLayerMaskCount > 0u)
    {
        if (pc.terrainWeightTextureIndex == 0xFFFFFFFFu)
        {
            atomicAdd(counterData.rejectLayerCount, 1u);
            return;
        }

        vec4 terrainWeights = texture(terrainWeightTexture, vec2(u, v));
        layerFactor = EvaluateLayerFactor(terrainWeights);
        if (layerFactor <= 0.0001)
        {
            atomicAdd(counterData.rejectLayerCount, 1u);
            return;
        }
    }

    float finalDensity = min(typeData.density, 1.0) * chunk.densityMultiplier * layerFactor * radialFade;
    finalDensity = clamp(finalDensity, 0.0, 1.0);
    float densityRoll = Random01(
        BuildCandidateSeed(chunk.chunkX, chunk.chunkZ, cellX, cellZ, typeData.seed, localCandidateIndex, 3u));
    if (densityRoll > finalDensity)
    {
        atomicAdd(counterData.rejectDensityCount, 1u);
        return;
    }

    float minScale = max(chunk.minScale, 0.0);
    float maxScale = max(chunk.maxScale, minScale);
    if (maxScale <= 0.0001)
    {
        minScale = max(typeData.minScale, 0.0);
        maxScale = max(typeData.maxScale, minScale);
    }
    float scaleRoll = Random01(
        BuildCandidateSeed(chunk.chunkX, chunk.chunkZ, cellX, cellZ, typeData.seed, localCandidateIndex, 8u));
    float scale = mix(minScale, maxScale, scaleRoll);
    float yaw = 0.0;
    if (typeData.randomYaw != 0u)
    {
        yaw = Random01(
            BuildCandidateSeed(chunk.chunkX, chunk.chunkZ, cellX, cellZ, typeData.seed, localCandidateIndex, 5u))
            * 6.28318530718;
    }

    vec3 up = (typeData.alignToSurface != 0u) ? normalize(terrainNormal) : vec3(0.0, 1.0, 0.0);
    vec3 tangent = normalize(abs(up.y) > 0.999 ? vec3(1.0, 0.0, 0.0) : cross(vec3(0.0, 1.0, 0.0), up));
    vec3 bitangent = normalize(cross(up, tangent));

    float yawCos = cos(yaw);
    float yawSin = sin(yaw);
    vec3 right = normalize(tangent * yawCos + bitangent * yawSin);
    vec3 forward = normalize(-tangent * yawSin + bitangent * yawCos);

    vec3 surfaceOffset = terrainNormal * max(typeData.surfaceOffset, 0.0);

    mat4 localModel = mat4(
        vec4(right * scale, 0.0),
        vec4(up * scale, 0.0),
        vec4(forward * scale, 0.0),
        vec4(worldX + surfaceOffset.x, terrainHeight + surfaceOffset.y, worldZ + surfaceOffset.z, 1.0));

    uint localIndex = atomicAdd(counterData.chunkCounters[chunkIndex].acceptedCount, 1u);
    if (localIndex >= chunk.maxInstancesForChunk)
    {
        atomicAdd(counterData.chunkCounters[chunkIndex].droppedCount, 1u);
        atomicAdd(counterData.droppedCount, 1u);
        return;
    }

    uint globalInstanceIndex = chunk.chunkInstanceBaseOffset + localIndex;
    if (globalInstanceIndex >= pc.maxGeneratedInstances)
    {
        atomicExchange(counterData.bufferOverflowFlag, 1u);
        atomicExchange(counterData.counterOverflowFlag, 1u);
        atomicAdd(counterData.chunkCounters[chunkIndex].droppedCount, 1u);
        atomicAdd(counterData.droppedCount, 1u);
        return;
    }

    models[globalInstanceIndex] = pc.terrainWorld * localModel;
    atomicAdd(counterData.acceptedInstanceCount, 1u);
    atomicAdd(counterData.generatedInstanceCount, 1u);
    atomicMax(indirectData.commands[chunkIndex].instanceCount, localIndex + 1u);
}
