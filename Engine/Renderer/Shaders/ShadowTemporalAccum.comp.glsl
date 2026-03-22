#version 460

/// @file ShadowTemporalAccum.comp.glsl
/// @brief Temporal accumulation for RT shadow denoising.
///
/// Reads the current frame's noisy shadow mask and the previous frame's
/// accumulated result. Uses depth similarity to detect disocclusion and
/// reject invalid history. Blends current and history with an adaptive
/// alpha based on the number of accumulated samples.
///
/// Output: accumulated shadow value (R8_UNORM, 1.0 = lit, 0.0 = shadowed).

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

// ── Descriptor set 0 ────────────────────────────────────────────────────────

/// Binding 0: Noisy shadow mask (current frame, sampled).
layout(set = 0, binding = 0) uniform sampler2D noisyMask;

/// Binding 1: History shadow mask (previous frame accumulated, sampled).
layout(set = 0, binding = 1) uniform sampler2D historyMask;

/// Binding 2: Output accumulated shadow mask (storage image).
layout(set = 0, binding = 2, r8) uniform writeonly image2D outputMask;

/// Binding 3: Depth buffer (sampled).
layout(set = 0, binding = 3) uniform sampler2D depthTex;

// ── Push Constants ───────────────────────────────────────────────────────────

layout(push_constant) uniform PushConstants
{
    float texelSizeX;
    float texelSizeY;
    uint  width;
    uint  height;
    float temporalAlpha;      // Blend weight for current frame [0..1]
    float depthThreshold;     // Relative depth difference for rejection
    float normalThreshold;    // Min normal dot product (unused for now)
    uint  frameIndex;
    mat4  reprojection;       // prevViewProj * inverse(currViewProj)
} pc;

// ── Helpers ──────────────────────────────────────────────────────────────────

/// @brief Computes a simple local variance metric in a 3x3 neighborhood.
/// High variance → noisy region → we should accumulate more history.
float ComputeLocalVariance(vec2 uv)
{
    float sum  = 0.0;
    float sum2 = 0.0;

    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            vec2 offset = vec2(float(x) * pc.texelSizeX, float(y) * pc.texelSizeY);
            float s = textureLod(noisyMask, uv + offset, 0).r;
            sum  += s;
            sum2 += s * s;
        }
    }

    float mean     = sum / 9.0;
    float variance = (sum2 / 9.0) - mean * mean;
    return max(variance, 0.0);
}

/// @brief Simple depth-based history validation.
/// Returns an acceptance weight [0..1] (0 = reject history, 1 = accept).
float ValidateHistory(vec2 uv, float currDepth)
{
    float edgeDepthDiff = 0.0;
    for (int y = -1; y <= 1; y += 2)
    {
        for (int x = -1; x <= 1; x += 2)
        {
            vec2 offset = vec2(float(x) * pc.texelSizeX, float(y) * pc.texelSizeY);
            float neighborDepth = textureLod(depthTex, uv + offset, 0).r;
            edgeDepthDiff = max(edgeDepthDiff, abs(currDepth - neighborDepth));
        }
    }

    float currDepthDistance = max(1.0 - currDepth, 0.001);
    float edgeRelDiff = edgeDepthDiff / currDepthDistance;

    float edgeAccept = 1.0 - smoothstep(pc.depthThreshold * 0.25, pc.depthThreshold, edgeRelDiff);
    return edgeAccept;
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

    // Current noisy shadow value
    float current = textureLod(noisyMask, uv, 0).r;

    // First-frame detection: if history is uninitialized (0), use current directly
    bool isFirstFrame = (pc.frameIndex <= 1);

    // Validate history using depth
    float currDepth = textureLod(depthTex, uv, 0).r;

    // ── Reproject current pixel into previous frame's screen space ────────
    // The reprojection matrix is prevViewProj * currInvViewProj, transforming
    // current-frame NDC to previous-frame NDC so we sample the correct history.
    vec2 ndc = uv * 2.0 - 1.0;
    vec4 reproj = pc.reprojection * vec4(ndc, currDepth, 1.0);
    vec2 historyUV = (reproj.w > 0.0) ? (reproj.xy / reproj.w * 0.5 + 0.5) : uv;

    // Reject history if reprojected UV is out of bounds
    bool historyOutOfBounds = (historyUV.x < 0.0 || historyUV.x > 1.0 ||
                               historyUV.y < 0.0 || historyUV.y > 1.0);

    // Large reprojection motion (e.g., rapid zoom/FOV changes) is a strong
    // indicator that temporal history is no longer spatially coherent.
    float reprojectionMotion = length(historyUV - uv);
    bool historyHighMotion = reprojectionMotion > 0.02;

    // Additional stability gate: if depth at the reprojected location differs
    // significantly from the current pixel depth, history is likely invalid.
    float historyDepth = textureLod(depthTex, historyUV, 0).r;
    float currDepthDistance = max(1.0 - currDepth, 0.001);
    float reprojDepthDiff = abs(currDepth - historyDepth) / currDepthDistance;
    bool historyDepthMismatch = reprojDepthDiff > (pc.depthThreshold * 1.25);

    // Previous frame's accumulated value at reprojected position
    float history = isFirstFrame ? current
        : ((historyOutOfBounds || historyHighMotion || historyDepthMismatch)
            ? current
            : textureLod(historyMask, historyUV, 0).r);

    float acceptance = (isFirstFrame || historyOutOfBounds || historyHighMotion || historyDepthMismatch)
        ? 0.0
        : ValidateHistory(historyUV, currDepth);

    // Fade acceptance continuously with motion to avoid abrupt band transitions.
    float motionAcceptance = 1.0 - smoothstep(0.004, 0.02, reprojectionMotion);
    acceptance *= motionAcceptance;

    // Adaptive alpha: in noisy regions, rely more on history (lower alpha)
    // In smooth regions, accept more of the current frame
    float variance = ComputeLocalVariance(uv);
    float adaptiveAlpha = mix(pc.temporalAlpha, pc.temporalAlpha * 4.0, variance);
    // Allow full current-frame fallback (1.0) during high camera motion
    // or when temporal accumulation is effectively disabled.
    adaptiveAlpha = clamp(adaptiveAlpha, 0.02, 1.0);

    // Blend current with history
    // For rejected history (acceptance=0), use current directly
    float blendAlpha = mix(1.0, adaptiveAlpha, acceptance);
    float result = mix(history, current, blendAlpha);

    // Clamp neighborhood to reduce ghosting
    // Find min/max in 3x3 neighborhood of current frame
    float local_min = current;
    float local_max = current;
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            vec2 offset = vec2(float(x) * pc.texelSizeX, float(y) * pc.texelSizeY);
            float s = textureLod(noisyMask, uv + offset, 0).r;
            local_min = min(local_min, s);
            local_max = max(local_max, s);
        }
    }

    // Clip history to neighborhood bounds (reduces ghosting)
    result = clamp(result, local_min, local_max);

    imageStore(outputMask, ivec2(pixelCoord), vec4(result));
}
