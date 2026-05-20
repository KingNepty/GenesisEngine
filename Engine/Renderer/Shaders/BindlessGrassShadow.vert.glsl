#version 450

/// @brief Grass-specific shadow vertex shader (depth pass for all cascades).
///
/// Mirrors BindlessGrass.vert.glsl: reads per-instance model matrix from
/// vertex binding 1 (instance rate, stride=64) and per-batch wind globals
/// from the transform SSBO at index pc.transformIndex.  Uses
/// scene.cascadeViewProj[pc.cascadeIndex] for the shadow view-projection,
/// matching the behaviour of the standard Shadow.vert.glsl.
///
/// Push constant layout (matches BindlessPushConstants fields 0 and 1):
///   field 0: transformIndex — batch SSBO index
///   field 1: cascadeIndex   — shadow cascade (0..3)

#include "Shared/GpuTransform.glslinc"
#include "Shared/GpuMaterial.glslinc"
#include "Shared/GpuDrawParameters.glslinc"

// ── Scene data block (same binding as Shadow.vert.glsl) ──────────────────────

layout(set = 1, binding = 2) readonly buffer SceneDataBuffer
{
    mat4 viewMatrix;
    mat4 projMatrix;
    mat4 viewProjMatrix;
    vec4 cameraPosition;
    vec4 lightDirection;
    vec4 lightColor;
    vec4 skylightColorIntensity;
    mat4 cascadeViewProj[4];
    vec4 cascadeSplits;
    vec4 shadowParams;
    vec4 shadowCascadeCount;
} scene;

// ── Push constants ────────────────────────────────────────────────────────────

layout(push_constant) uniform PC
{
    uint transformIndex;  ///< Batch entry index in the transforms SSBO.
    uint cascadeIndex;    ///< Shadow cascade index (0..3).
} pc;

// ── Vertex inputs — binding 0 (per-vertex mesh data) ─────────────────────────

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inTexCoord;
layout(location = 3) in vec4 inTangent;

// ── Vertex inputs — binding 1 (per-instance model matrix, stride = 64) ───────

layout(location = 4) in vec4 inInstModel0;
layout(location = 5) in vec4 inInstModel1;
layout(location = 6) in vec4 inInstModel2;
layout(location = 7) in vec4 inInstModel3;

// ── Wind constants ────────────────────────────────────────────────────────────

const uint kWindDistributionVertexColor = 0u;
const uint kWindDistributionUniform     = 1u;
const uint kWindDistributionGradient    = 2u;
const uint kWindDistributionRandom      = 3u;

// ── Per-instance wind variation ───────────────────────────────────────────────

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

    windPhase     = float(hA & 0xFFFFu) * (100.0 / 65535.0);
    windStrength  = 0.8 + float(hB & 0xFFFFu) * (0.4  / 65535.0);
    windDirOffset = -0.35 + float(hC & 0xFFFFu) * (0.7  / 65535.0);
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
    vec3 localPos = ApplyWindToLocalPosition(inPosition, model, inTangent.w);
    gl_Position   = scene.cascadeViewProj[pc.cascadeIndex] * model * vec4(localPos, 1.0);
}
