#version 460

/// @file ShadowSpatialDenoise.comp.glsl
/// @brief Edge-preserving spatial filter for RT shadow denoising.
///
/// Implements a lightweight bilateral spatial filter (3x3 kernel)
/// with edge-stopping weights based on depth and normal similarity.

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

// ── Descriptor set 0 ────────────────────────────────────────────────────────

/// Binding 0: Input shadow mask (sampled).
layout(set = 0, binding = 0) uniform sampler2D inputMask;

/// Binding 1: Output shadow mask (storage image).
layout(set = 0, binding = 1, r8) uniform writeonly image2D outputMask;

/// Binding 2: Depth buffer (sampled, for edge-stopping).
layout(set = 0, binding = 2) uniform sampler2D depthTex;

// ── Push Constants ───────────────────────────────────────────────────────────

layout(push_constant) uniform PushConstants
{
    float texelSizeX;
    float texelSizeY;
    uint  width;
    uint  height;
    uint  stepSize;       // 1, 2, 4, 8, ...
    float spatialSigma;   // Spatial weight falloff
    float depthSigma;     // Depth edge-stopping sigma
    uint  _pad0;
} pc;

// ── Edge-Stopping Functions ──────────────────────────────────────────────────

/// @brief Depth-based edge-stopping weight.
/// Returns 0 when depth difference is large, 1 when depths are similar.
float DepthWeight(float centerDepth, float sampleDepth)
{
    float diff = abs(centerDepth - sampleDepth);
    float centerDepthDistance = max(1.0 - centerDepth, 0.001);
    float relDiff = diff / centerDepthDistance;
    float sigma = max(pc.depthSigma, 1e-4);
    if (relDiff > sigma * 2.5)
    {
        return 0.0;
    }
    return exp(-relDiff * relDiff / (2.0 * sigma * sigma));
}

// ── Main ─────────────────────────────────────────────────────────────────────

void main()
{
    uvec2 pixelCoord = gl_GlobalInvocationID.xy;

    if (pixelCoord.x >= pc.width || pixelCoord.y >= pc.height)
    {
        return;
    }

    vec2 uv = (vec2(pixelCoord) + 0.5) * vec2(pc.texelSizeX, pc.texelSizeY);

    // Center pixel values
    float centerShadow = textureLod(inputMask, uv, 0).r;
    float centerDepth  = textureLod(depthTex, uv, 0).r;
    // Sky / far plane — skip denoising
    if (centerDepth <= 0.00001)
    {
        imageStore(outputMask, ivec2(pixelCoord), vec4(1.0));
        return;
    }

    float weightSum = 0.0;
    float valueSum  = 0.0;

    // 3x3 bilateral filter with optional step size
    int step = int(pc.stepSize);

    for (int j = -1; j <= 1; ++j)
    {
        for (int i = -1; i <= 1; ++i)
        {
            vec2 offset = vec2(float(i * step), float(j * step));
            vec2 sampleUV = uv + offset * vec2(pc.texelSizeX, pc.texelSizeY);

            // Clamp to valid UV range
            sampleUV = clamp(sampleUV, vec2(0.0), vec2(1.0));

            float sampleShadow = textureLod(inputMask, sampleUV, 0).r;
            float sampleDepth  = textureLod(depthTex, sampleUV, 0).r;
            float dist2 = float(i * i + j * j);
            float sigma = max(pc.spatialSigma, 0.001);
            float kernelWeight = exp(-dist2 / (2.0 * sigma * sigma));

            // Edge-stopping weights
            float dWeight = DepthWeight(centerDepth, sampleDepth);
            float totalWeight = kernelWeight * dWeight;

            valueSum  += sampleShadow * totalWeight;
            weightSum += totalWeight;
        }
    }

    float result = (weightSum > 0.0001) ? (valueSum / weightSum) : centerShadow;

    imageStore(outputMask, ivec2(pixelCoord), vec4(result));
}
