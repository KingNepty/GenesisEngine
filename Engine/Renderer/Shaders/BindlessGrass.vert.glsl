#version 450

/// @brief Grass-specific bindless vertex shader (main + GBuffer passes).
///
/// Reads the per-instance model matrix from a dedicated instance vertex buffer
/// (vertex binding 1, VK_VERTEX_INPUT_RATE_INSTANCE) rather than the shared
/// transform SSBO.  One SSBO entry is written per render batch (not per instance),
/// so the kMaxSceneDrawsPerFrame limit is never exhausted by dense grass fields.
///
/// Batch SSBO layout (GpuTransform at transforms[pc.transformIndex]):
///   .mvp            — view-projection matrix (repurposed for grass batch)
///   .model          — unused (identity)
///   .windTime/Speed/GlobalStrength/Direction/Enabled — per-batch wind globals
///   .windPhase/windStrength/windDirOffset — unused (computed per-instance in shader)
///
/// Per-instance variation is derived from the stable world-space instance
/// transform, so visible-set sorting changes cannot scramble wind phase.

#include "Shared/GpuTransform.glslinc"
#include "Shared/GpuMaterial.glslinc"
#include "Shared/GpuDrawParameters.glslinc"

// ── Push constants ────────────────────────────────────────────────────────────

layout(push_constant) uniform PC
{
    uint transformIndex;  ///< Index of the batch entry in the transforms/drawParams SSBOs.
    uint materialIndex;   ///< Same as transformIndex for grass (materials[batchIndex]).
} pc;

// ── Vertex inputs — binding 0 (per-vertex mesh data) ─────────────────────────

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inTexCoord;
layout(location = 3) in vec4 inTangent;

// ── Vertex inputs — binding 1 (per-instance model matrix, stride = 64) ───────

layout(location = 4) in vec4 inInstModel0;  ///< Column 0 of the world model matrix.
layout(location = 5) in vec4 inInstModel1;  ///< Column 1 of the world model matrix.
layout(location = 6) in vec4 inInstModel2;  ///< Column 2 of the world model matrix.
layout(location = 7) in vec4 inInstModel3;  ///< Column 3 of the world model matrix.

// ── Fragment stage outputs ────────────────────────────────────────────────────

layout(location = 0) out vec2      fragTexCoord;
layout(location = 1) out flat uint fragMaterialIndex;
layout(location = 2) out vec3      fragWorldPos;
layout(location = 3) out vec3      fragWorldNormal;
layout(location = 4) out flat uint fragSelectionIndex;
layout(location = 5) out flat uint fragDrawIndex;
layout(location = 6) out vec4      fragWorldTangent;

// ── Wind distribution types ───────────────────────────────────────────────────

const uint kWindDistributionVertexColor = 0u;
const uint kWindDistributionUniform     = 1u;
const uint kWindDistributionGradient    = 2u;
const uint kWindDistributionRandom      = 3u;

// ── Per-instance wind variation (integer hash of gl_InstanceIndex) ────────────

uint HashUint(uint x)
{
    x ^= x >> 16u;
    x *= 0x7FEB352Du;
    x ^= x >> 15u;
    x *= 0x846CA68Bu;
    x ^= x >> 16u;
    return x;
}

uint BuildStableInstanceSeed(mat4 model)
{
    uvec3 posBits = floatBitsToUint(model[3].xyz);
    uint seed = HashUint(posBits.x ^ 0x13579BDFu);
    seed ^= HashUint(posBits.y ^ 0x2468ACE1u);
    seed ^= HashUint(posBits.z ^ 0xA5A5A5A5u);
    return HashUint(seed);
}

void ComputeInstanceWindVariation(
    mat4 model,
    out float windPhase,
    out float windStrength,
    out float windDirOffset)
{
    uint seed = BuildStableInstanceSeed(model);

    uint hA = (seed ^ 0x13579BDFu) * 1664525u + 1013904223u;
    uint hB = (seed ^ 0x2468ACE1u) * 1664525u + 1013904223u;
    uint hC = (seed ^ 0xA5A5A5A5u) * 1664525u + 1013904223u;

    // Map to the same ranges as HashToRange on the CPU side.
    windPhase     = float(hA & 0xFFFFu) * (100.0 / 65535.0);          // [0, 100]
    windStrength  = 0.8 + float(hB & 0xFFFFu) * (0.4  / 65535.0);    // [0.8, 1.2]
    windDirOffset = -0.35 + float(hC & 0xFFFFu) * (0.7  / 65535.0);  // [-0.35, 0.35]
}

// ── Wind displacement ─────────────────────────────────────────────────────────

vec3 ApplyWindToLocalPosition(vec3 localPos, mat4 model, float vertexWindMask)
{
    uint batchIndex = pc.transformIndex;
    GpuTransform tr = transforms[batchIndex];
    GpuMaterial mat = materials[drawParams[batchIndex].materialIndex];

    if (tr.windEnabled < 0.5 || mat.windEnabled == 0u)
    {
        return localPos;
    }

    float instanceWindPhase, instanceWindStrength, instanceWindDirOffset;
    ComputeInstanceWindVariation(model, instanceWindPhase, instanceWindStrength, instanceWindDirOffset);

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

    float angle = instanceWindDirOffset;
    float c = cos(angle);
    float s = sin(angle);
    vec2 dirRot = vec2(dir.x * c - dir.y * s, dir.x * s + dir.y * c);

    mat3 model3    = mat3(model);
    mat3 invModel3 = transpose(model3);
    vec3 localDir3 = normalize(invModel3 * vec3(dirRot.x, 0.0, dirRot.y));
    vec2 localDir  = normalize(localDir3.xz);

    float phase = tr.windTime * tr.windSpeed * max(mat.windFrequency, 0.0) + instanceWindPhase;
    float windWave = sin(phase + localPos.x * 0.12 + localPos.z * 0.08);
    float gustScale = 1.0;
    if (tr.windPhase >= 0.0)
    {
        float wave2 = sin(phase * 1.35 + localPos.z * 0.20 + localPos.x * 0.05);
        windWave = windWave * 0.75 + wave2 * 0.25;
        float gust = sin(phase * 0.35 + instanceWindDirOffset * 3.0);
        gustScale = 1.0 + (gust * 0.5 + 0.5) * max(mat.windGustStrength, 0.0);
    }

    float heightFactor = smoothstep(0.0, 1.0, max(localPos.y, 0.0));
    float vertexMask   = clamp(vertexWindMask, 0.0, 1.0);

    // Per-instance random mask (separate hash to avoid correlation with wind phase).
    uint rSeed = BuildStableInstanceSeed(model) ^ 0x3C6EF372u;
    float randomMask = float(rSeed & 0xFFFFu) * (1.0 / 65535.0);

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
    float bendMask  = pow(maskSource, mix(1.0, 4.0, stiffness));

    float displacement = windWave
        * tr.windGlobalStrength
        * instanceWindStrength
        * max(mat.windAmplitude, 0.0)
        * gustScale
        * bendMask;

    localPos.xz += localDir * displacement;
    return localPos;
}

// ── Main ──────────────────────────────────────────────────────────────────────

void main()
{
    mat4 model    = mat4(inInstModel0, inInstModel1, inInstModel2, inInstModel3);
    mat4 viewProj = transforms[pc.transformIndex].mvp; // viewProj stored here for grass batches

    vec3 localPos = ApplyWindToLocalPosition(inPosition, model, inTangent.w);
    vec4 worldPos = model * vec4(localPos, 1.0);

    GpuDrawParameters drawParamsData = drawParams[pc.transformIndex];

    gl_Position        = viewProj * worldPos;
    fragTexCoord       = inTexCoord;
    fragMaterialIndex  = drawParamsData.materialIndex;
    fragWorldPos       = worldPos.xyz;
    fragWorldNormal    = normalize(mat3(model) * inNormal);
    fragSelectionIndex = drawParamsData.selectionIndex;
    fragDrawIndex      = pc.transformIndex;
    fragWorldTangent   = vec4(normalize(mat3(model) * inTangent.xyz), inTangent.w);
}
