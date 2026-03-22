#version 460

/// @file ShadowUpscale.comp.glsl
/// @brief Bilateral upscale for half-resolution RT shadow masks.
///
/// When RT shadows are rendered at half resolution, this shader upscales
/// the denoised shadow mask to full resolution using depth-guided bilateral
/// interpolation. This avoids blocky artifacts at depth edges while keeping
/// the smooth appearance of the denoised shadows.
///
/// Only dispatched when resolutionScale < 1.0 (e.g., 0.5 = half-res).

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

// ── Descriptor set 0 ────────────────────────────────────────────────────────

/// Binding 0: Low-resolution denoised shadow mask (sampled, linear).
layout(set = 0, binding = 0) uniform sampler2D lowResMask;

/// Binding 1: High-resolution output (storage image).
layout(set = 0, binding = 1, r8) uniform writeonly image2D hiResMask;

/// Binding 2: Full-resolution depth buffer (sampled, nearest).
layout(set = 0, binding = 2) uniform sampler2D depthTexHiRes;

/// Binding 3: Low-resolution depth buffer (sampled, nearest).
layout(set = 0, binding = 3) uniform sampler2D depthTexLoRes;

// ── Push Constants ───────────────────────────────────────────────────────────

layout(push_constant) uniform PushConstants
{
    float texelSizeXHi;    // 1.0 / fullWidth
    float texelSizeYHi;    // 1.0 / fullHeight
    float texelSizeXLo;    // 1.0 / halfWidth
    float texelSizeYLo;    // 1.0 / halfHeight
    uint  fullWidth;
    uint  fullHeight;
    uint  halfWidth;
    uint  halfHeight;
    float depthSigma;      // Depth edge-stopping weight
    uint  _pad0;
    uint  _pad1;
    uint  _pad2;
} pc;

// ── Bilateral Upscale ────────────────────────────────────────────────────────

/// @brief Depth-guided bilateral upscale from low-res to hi-res.
///
/// Samples a 2x2 neighborhood in the low-res buffer and weights each
/// sample by depth similarity to the hi-res pixel. This preserves
/// shadow edges at geometry boundaries.

void main()
{
    uvec2 hiResCoord = gl_GlobalInvocationID.xy;

    if (hiResCoord.x >= pc.fullWidth || hiResCoord.y >= pc.fullHeight)
    {
        return;
    }

    vec2 hiResUV = (vec2(hiResCoord) + 0.5) * vec2(pc.texelSizeXHi, pc.texelSizeYHi);

    // Full-resolution depth at this pixel
    float hiResDepth = textureLod(depthTexHiRes, hiResUV, 0).r;

    // Sky pixels — always lit
    if (hiResDepth <= 0.00001)
    {
        imageStore(hiResMask, ivec2(hiResCoord), vec4(1.0));
        return;
    }

    // Map hi-res UV to low-res texel center
    vec2 loResCoord = hiResUV * vec2(float(pc.halfWidth), float(pc.halfHeight)) - 0.5;
    vec2 baseCoord = floor(loResCoord);
    vec2 frac_coord = loResCoord - baseCoord;

    // Sample 2x2 low-res neighborhood
    float weightSum = 0.0;
    float valueSum  = 0.0;
    float bestDepthWeight = -1.0;
    float bestShadow = 1.0;
    float hiResDepthDistance = max(1.0 - hiResDepth, 0.001);
    float depthSigma = max(pc.depthSigma, 1e-4);

    for (int dy = 0; dy <= 1; ++dy)
    {
        for (int dx = 0; dx <= 1; ++dx)
        {
            vec2 sampleCoord = baseCoord + vec2(float(dx), float(dy));
            vec2 sampleUV = (sampleCoord + 0.5) * vec2(pc.texelSizeXLo, pc.texelSizeYLo);
            sampleUV = clamp(sampleUV, vec2(0.0), vec2(1.0));

            float sampleShadow = textureLod(lowResMask, sampleUV, 0).r;
            float sampleDepth  = textureLod(depthTexLoRes, sampleUV, 0).r;

            // Bilinear weight
            float bilinearW = 1.0;
            bilinearW *= (dx == 0) ? (1.0 - frac_coord.x) : frac_coord.x;
            bilinearW *= (dy == 0) ? (1.0 - frac_coord.y) : frac_coord.y;

            // Depth-based weight (close depths = high weight)
            float depthDiff = abs(hiResDepth - sampleDepth);
            float relDiff = depthDiff / hiResDepthDistance;
            float depthW = (relDiff > depthSigma * 2.25)
                ? 0.0
                : exp(-relDiff * relDiff / (2.0 * depthSigma * depthSigma));

            if (depthW > bestDepthWeight)
            {
                bestDepthWeight = depthW;
                bestShadow = sampleShadow;
            }

            float totalW = bilinearW * depthW;
            valueSum  += sampleShadow * totalW;
            weightSum += totalW;
        }
    }

    float result = (weightSum > 0.0001) ? (valueSum / weightSum) : bestShadow;

    imageStore(hiResMask, ivec2(hiResCoord), vec4(result));
}
