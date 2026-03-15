#version 460
#extension GL_EXT_ray_query : require
#extension GL_NV_compute_shader_derivatives : require

/// @file RTShadow.comp.glsl
/// @brief Ray-traced shadow compute shader.
///
/// Dispatched per-pixel (8x8 workgroups). Reconstructs world position from
/// the depth buffer, then fires a shadow ray toward the light direction
/// using VK_KHR_ray_query against the scene TLAS.
///
/// Output: R8_UNORM shadow mask (1.0 = lit, 0.0 = shadowed).

// ── Workgroup size ───────────────────────────────────────────────────────────

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

// Debug modes (single-channel R8 output):
// 0 = normal RT shadow
// 1 = visualize rayDirection.y (remapped 0..1)
// 2 = visualize lightDir.y (remapped 0..1)
// 3 = visualize ray origin bias magnitude (scaled)

// ── Descriptor set 0 ────────────────────────────────────────────────────────

/// Binding 0: Top-Level Acceleration Structure (scene TLAS).
layout(set = 0, binding = 0) uniform accelerationStructureEXT topLevelAS;

/// Binding 1: Shadow mask output/history (R8_UNORM, 1.0 = lit).
layout(set = 0, binding = 1, r8) uniform image2D shadowMask;

/// Binding 2: Depth buffer (sampled, nearest).
layout(set = 0, binding = 2) uniform sampler2D depthTex;

// ── Push Constants ───────────────────────────────────────────────────────────

layout(push_constant) uniform PushConstants
{
    float lightDirX;
    float lightDirY;
    float lightDirZ;
    float shadowBias;       // tMin offset along ray

    float normalBias;       // Extra scalar bias (legacy tuning)
    float maxRayDistance;   // tMax for shadow ray
    uint  frameIndex;       // For jitter / checkerboard
    uint  debugMode;

    float texelSizeX;       // 1.0 / shadowWidth
    float texelSizeY;       // 1.0 / shadowHeight
    uint  shadowWidth;
    uint  shadowHeight;

    uint  cullingFlags;             // RTShadowCullingFlags bitmask
    float smallObjectScreenRadiusPx;
    float shadowLodDepthThreshold;
    float reserved0;

    mat4  invViewProj;      // Inverse view-projection (column-major)
} pc;

const uint kCullBackface       = (1u << 0u);
const uint kCullShadowLod      = (1u << 1u);
const uint kCullSkipFullyLit   = (1u << 2u);
const uint kCullShadowDistance = (1u << 3u);
const uint kCullCheckerboard   = (1u << 4u);

// ── World Position Reconstruction ────────────────────────────────────────────

/// @brief Reconstructs world-space position from depth buffer value + UV.
vec3 ReconstructWorldPos(vec2 uv, float depth)
{
    // Convert UV [0,1] to NDC [-1,1].
    // The projection matrix already includes the Vulkan Y-flip (p[1][1] *= -1),
    // so invViewProj accounts for it. No additional Y negation needed.
    vec2 ndc = uv * 2.0 - 1.0;

    vec4 clipPos = vec4(ndc, depth, 1.0);
    vec4 worldPos = pc.invViewProj * clipPos;
    return worldPos.xyz / worldPos.w;
}

/// @brief Reconstructs a geometric receiver normal from neighboring depth taps.
vec3 ReconstructReceiverNormal(vec2 uv, vec3 worldPos, float centerDepth, vec3 lightDir)
{
    vec2 texel = vec2(pc.texelSizeX, pc.texelSizeY);

    vec2 uvR = clamp(uv + vec2(texel.x, 0.0), vec2(0.0), vec2(1.0));
    vec2 uvL = clamp(uv - vec2(texel.x, 0.0), vec2(0.0), vec2(1.0));
    vec2 uvU = clamp(uv + vec2(0.0, texel.y), vec2(0.0), vec2(1.0));
    vec2 uvD = clamp(uv - vec2(0.0, texel.y), vec2(0.0), vec2(1.0));

    float dR = textureLod(depthTex, uvR, 0).r;
    float dL = textureLod(depthTex, uvL, 0).r;
    float dU = textureLod(depthTex, uvU, 0).r;
    float dD = textureLod(depthTex, uvD, 0).r;

    vec3 pR = (dR < 1.0) ? ReconstructWorldPos(uvR, dR) : worldPos;
    vec3 pL = (dL < 1.0) ? ReconstructWorldPos(uvL, dL) : worldPos;
    vec3 pU = (dU < 1.0) ? ReconstructWorldPos(uvU, dU) : worldPos;
    vec3 pD = (dD < 1.0) ? ReconstructWorldPos(uvD, dD) : worldPos;

    // Avoid crossing geometric discontinuities by selecting the closer-depth
    // neighbor per axis, which stabilizes normal reconstruction on triangle edges.
    float diffR = abs(dR - centerDepth);
    float diffL = abs(dL - centerDepth);
    float diffU = abs(dU - centerDepth);
    float diffD = abs(dD - centerDepth);

    vec3 dx = (diffR <= diffL) ? (pR - worldPos) : (worldPos - pL);
    vec3 dy = (diffU <= diffD) ? (pU - worldPos) : (worldPos - pD);

    float maxDepthDiff = max(max(diffR, diffL), max(diffU, diffD));
    float relativeDepthDiff = maxDepthDiff / max(centerDepth, 0.1);
    if (relativeDepthDiff > 0.25)
    {
        // At depth discontinuities, blend edge direction with light direction
        // to avoid abrupt bias flips on distant/large geometry silhouettes.
        vec3 edgeDir = (max(diffR, diffL) >= max(diffU, diffD)) ? dx : dy;
        float edgeLen2 = dot(edgeDir, edgeDir);
        if (edgeLen2 > 1e-12)
        {
            return normalize(normalize(edgeDir) + lightDir);
        }
        return lightDir;
    }

    vec3 n = cross(dx, dy);
    float nLen2 = dot(n, n);
    if (nLen2 <= 1e-12)
    {
        return lightDir;
    }

    return normalize(n);
}

// ── Checkerboard Pattern ─────────────────────────────────────────────────────

/// @brief Returns true if this pixel should be traced this frame (checkerboard).
/// When checkerboard is disabled (default), always returns true via the
/// frameIndex — pass 0xFFFFFFFF to disable checkerboard.
bool ShouldTrace(uvec2 pixel, uint frame)
{
    // Alternate pixels each frame: even frames trace (x+y)%2==0, odd the other
    return ((pixel.x + pixel.y + frame) & 1u) == 0u;
}

// ── GLSL saturate polyfill ───────────────────────────────────────────────────

float saturate(float x)
{
    return clamp(x, 0.0, 1.0);
}

// ── Main ─────────────────────────────────────────────────────────────────────

void main()
{
    uvec2 pixelCoord = gl_GlobalInvocationID.xy;

    // Bounds check
    if (pixelCoord.x >= pc.shadowWidth || pixelCoord.y >= pc.shadowHeight)
    {
        return;
    }

    // Checkerboard tracing: skip half of pixels and preserve their previous
    // frame values in the shadow mask image for temporal reuse.
    const float previousShadow = imageLoad(shadowMask, ivec2(pixelCoord)).r;

    if ((pc.cullingFlags & kCullCheckerboard) != 0u && !ShouldTrace(pixelCoord, pc.frameIndex))
    {
        if (pc.frameIndex <= 1u)
        {
            imageStore(shadowMask, ivec2(pixelCoord), vec4(1.0));
        }
        return;
    }

    // Sample depth
    vec2 uv = (vec2(pixelCoord) + 0.5) * vec2(pc.texelSizeX, pc.texelSizeY);
    float depth = textureLod(depthTex, uv, 0).r;

    // Sky / far plane — write fully lit
    if (depth >= 1.0)
    {
        imageStore(shadowMask, ivec2(pixelCoord), vec4(1.0));
        return;
    }

    if ((pc.cullingFlags & kCullCheckerboard) != 0u &&
        (pc.cullingFlags & kCullShadowLod) != 0u &&
        depth >= clamp(pc.shadowLodDepthThreshold, 0.0, 1.0) &&
        (((pixelCoord.x ^ pixelCoord.y ^ pc.frameIndex) & 1u) != 0u))
    {
        if (pc.frameIndex <= 1u)
        {
            imageStore(shadowMask, ivec2(pixelCoord), vec4(1.0));
        }
        return;
    }

    if ((pc.cullingFlags & kCullCheckerboard) != 0u &&
        (pc.cullingFlags & kCullSkipFullyLit) != 0u &&
        previousShadow > 0.995 &&
        (((pixelCoord.x + pixelCoord.y + pc.frameIndex) & 3u) != 0u))
    {
        return;
    }

    // Reconstruct world position
    vec3 worldPos = ReconstructWorldPos(uv, depth);

    // Light direction (toward the light, for ray origin → light)
    vec3 rawLightDir = vec3(pc.lightDirX, pc.lightDirY, pc.lightDirZ);
    vec3 lightDir = (length(rawLightDir) > 0.0001)
        ? -normalize(rawLightDir)
        : vec3(0.0, 1.0, 0.0);

    // Reconstruct receiver slope and apply a robust normal+light ray bias.
    // This suppresses self-intersection acne on flat/low-poly surfaces while
    // keeping contact shadows stable across camera movement.
    vec3 receiverNormal = ReconstructReceiverNormal(uv, worldPos, depth, lightDir);
    if (dot(receiverNormal, lightDir) < 0.0)
    {
        receiverNormal = -receiverNormal;
    }

    float baseBias = max(pc.shadowBias, 0.0001);
    float slope = 1.0 - abs(dot(receiverNormal, lightDir));
    float farDepthScale = 1.0 + 3.0 * depth * depth;
    float normalBias = max(pc.normalBias, 0.0) * (0.25 + 1.75 * slope);
    float bias = max((baseBias * (1.0 + 1.5 * slope) + normalBias) * farDepthScale, 0.0001);

    vec3 rayOrigin = worldPos + receiverNormal * bias + lightDir * (0.35 * baseBias);
    vec3 rayDirection = lightDir;

    // ── Fire shadow ray ──────────────────────────────────────────────────
    float tMin = max(0.001, bias);
    float tMax = pc.maxRayDistance;

    rayQueryEXT rayQuery;
    rayQueryInitializeEXT(
        rayQuery,
        topLevelAS,
        gl_RayFlagsTerminateOnFirstHitEXT |
        gl_RayFlagsOpaqueEXT |
        gl_RayFlagsSkipClosestHitShaderEXT |
        (((pc.cullingFlags & kCullBackface) != 0u)
            ? gl_RayFlagsCullBackFacingTrianglesEXT
            : 0u),
        0xFF,       // Cull mask: all geometry
        rayOrigin,
        tMin,
        rayDirection,
        tMax);

    // Traverse — early termination on first hit (shadow = binary test)
    while (rayQueryProceedEXT(rayQuery))
    {
        // For opaque-only geometry, the query terminates on first hit automatically
    }

    float shadow = 1.0; // Lit by default

    if (rayQueryGetIntersectionTypeEXT(rayQuery, true) != gl_RayQueryCommittedIntersectionNoneEXT)
    {
        shadow = 0.0; // Hit: in shadow
    }

    if (pc.debugMode == 1u)
    {
        shadow = saturate(0.5 * rayDirection.y + 0.5);
    }
    else if (pc.debugMode == 2u)
    {
        shadow = saturate(0.5 * lightDir.y + 0.5);
    }
    else if (pc.debugMode == 3u)
    {
        shadow = saturate(bias * 256.0);
    }

    imageStore(shadowMask, ivec2(pixelCoord), vec4(shadow));
}
