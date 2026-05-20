#version 460
#extension GL_EXT_ray_query : require
#extension GL_NV_compute_shader_derivatives : require
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_buffer_reference2 : require
#extension GL_EXT_buffer_reference_uvec2 : require
#extension GL_EXT_scalar_block_layout : require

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

/// Binding 0: Bindless texture array (shared with renderer bindless set).
layout(set = 0, binding = 0) uniform sampler2D textures[1024];

/// Binding 0 (set 1): Top-Level Acceleration Structure (scene TLAS).
layout(set = 1, binding = 0) uniform accelerationStructureEXT topLevelAS;

/// Binding 1: Shadow mask output/history (R8_UNORM, 1.0 = lit).
layout(set = 1, binding = 1, r8) uniform image2D shadowMask;

/// Binding 2: Depth buffer (sampled, nearest).
layout(set = 1, binding = 2) uniform sampler2D depthTex;

struct RTShadowDrawMetadata
{
    uvec2    vertexAddress;
    uvec2    indexAddress;
    uint     vertexStride;
    uint     indexOffset;
    uint     alphaType;
    float    alphaCutoff;
    uint     albedoTextureIndex;
    uint     uvOffsetBytes;
    float    baseColorAlpha;
    uint     tangentOffsetBytes;
    uint     windEnabled;
    uint     materialWindEnabled;
    uint     windDistributionType;
    float    windAmplitude;
    float    windFrequency;
    float    windStiffness;
    float    windGustStrength;
    float    windPhase;
    float    windStrength;
    float    windDirOffset;
    float    windTime;
    float    windSpeed;
    float    windGlobalStrength;
    vec2     windDirection;
    float    reserved0;
};

layout(set = 1, binding = 3, scalar) readonly buffer DrawMetadataBuffer
{
    RTShadowDrawMetadata drawMeta[];
};

layout(buffer_reference, scalar) readonly buffer IndexBufferRef
{
    uint indices[];
};

layout(buffer_reference, scalar) readonly buffer VertexBufferRef
{
    float vertices[];
};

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
    uint  drawMetadataCount;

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

    vec3 pR = (dR > 0.00001) ? ReconstructWorldPos(uvR, dR) : worldPos;
    vec3 pL = (dL > 0.00001) ? ReconstructWorldPos(uvL, dL) : worldPos;
    vec3 pU = (dU > 0.00001) ? ReconstructWorldPos(uvU, dU) : worldPos;
    vec3 pD = (dD > 0.00001) ? ReconstructWorldPos(uvD, dD) : worldPos;

    // Avoid crossing geometric discontinuities by selecting the closer-depth
    // neighbor per axis, which stabilizes normal reconstruction on triangle edges.
    float diffR = abs(dR - centerDepth);
    float diffL = abs(dL - centerDepth);
    float diffU = abs(dU - centerDepth);
    float diffD = abs(dD - centerDepth);

    vec3 dx = (diffR <= diffL) ? (pR - worldPos) : (worldPos - pL);
    vec3 dy = (diffU <= diffD) ? (pU - worldPos) : (worldPos - pD);

    float maxDepthDiff = max(max(diffR, diffL), max(diffU, diffD));
    float centerDepthDistance = max(1.0 - centerDepth, 0.1);
    float relativeDepthDiff = maxDepthDiff / centerDepthDistance;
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

const uint kWindDistributionVertexColor = 0u;
const uint kWindDistributionUniform = 1u;
const uint kWindDistributionGradient = 2u;
const uint kWindDistributionRandom = 3u;

float ComputeWindRandomMask(vec3 localPos, uint drawIndex)
{
    vec3 seed = localPos + vec3(float(drawIndex) * 0.173, float(drawIndex) * 0.317, float(drawIndex) * 0.071);
    return fract(sin(dot(seed, vec3(12.9898, 78.233, 37.719))) * 43758.5453);
}

vec3 ApplyWindToLocalPosition(uint drawIndex, RTShadowDrawMetadata meta, vec3 localPos, mat3 model3, float vertexWindMask)
{
    if (meta.windEnabled == 0u || meta.materialWindEnabled == 0u)
    {
        return localPos;
    }

    if (abs(meta.windGlobalStrength) <= 1e-6 || meta.windAmplitude <= 1e-6)
    {
        return localPos;
    }

    vec2 dir = meta.windDirection;
    float dirLenSq = dot(dir, dir);
    if (dirLenSq < 1e-6)
    {
        dir = vec2(1.0, 0.0);
    }
    else
    {
        dir *= inversesqrt(dirLenSq);
    }

    float angle = meta.windDirOffset;
    float c = cos(angle);
    float s = sin(angle);
    vec2 dirRot = vec2(dir.x * c - dir.y * s, dir.x * s + dir.y * c);

    mat3 invModel3 = transpose(model3);
    vec3 localDir3 = normalize(invModel3 * vec3(dirRot.x, 0.0, dirRot.y));
    vec2 localDir = localDir3.xz;
    float localDirLenSq = dot(localDir, localDir);
    if (localDirLenSq < 1e-6)
    {
        localDir = vec2(1.0, 0.0);
    }
    else
    {
        localDir *= inversesqrt(localDirLenSq);
    }

    float phase = meta.windTime * meta.windSpeed * max(meta.windFrequency, 0.0) + meta.windPhase;
    float wave1 = sin(phase + localPos.x * 0.30);
    float wave2 = sin(phase * 1.70 + localPos.z * 0.50);
    float windWave = wave1 * 0.7 + wave2 * 0.3;

    float gust = sin(meta.windTime * 0.27 + float(drawIndex) * 0.13);
    float gustScale = 1.0 + (gust * 0.5 + 0.5) * max(meta.windGustStrength, 0.0);

    float heightFactor = smoothstep(0.0, 1.0, max(localPos.y, 0.0));
    float vertexMask = clamp(vertexWindMask, 0.0, 1.0);
    float randomMask = ComputeWindRandomMask(localPos, drawIndex);

    float maskSource = vertexMask;
    if (meta.windDistributionType == kWindDistributionUniform)
    {
        maskSource = 1.0;
    }
    else if (meta.windDistributionType == kWindDistributionGradient)
    {
        maskSource = heightFactor;
    }
    else if (meta.windDistributionType == kWindDistributionRandom)
    {
        maskSource = randomMask;
    }
    else if (meta.windDistributionType != kWindDistributionVertexColor)
    {
        maskSource = vertexMask;
    }

    float stiffness = clamp(meta.windStiffness, 0.0, 1.0);
    float bendMask = pow(maskSource, mix(1.0, 4.0, stiffness));

    float displacement = windWave
        * meta.windGlobalStrength
        * meta.windStrength
        * max(meta.windAmplitude, 0.0)
        * gustScale
        * bendMask;

    localPos.xz += localDir * displacement;
    return localPos;
}

bool IntersectRayTriangle(
    vec3 rayOrigin,
    vec3 rayDirection,
    vec3 v0,
    vec3 v1,
    vec3 v2,
    out float hitT,
    out vec2 hitBary)
{
    const float eps = 1e-6;
    vec3 edge1 = v1 - v0;
    vec3 edge2 = v2 - v0;
    vec3 pvec = cross(rayDirection, edge2);
    float det = dot(edge1, pvec);

    if (abs(det) <= eps)
    {
        return false;
    }

    float invDet = 1.0 / det;
    vec3 tvec = rayOrigin - v0;
    float u = dot(tvec, pvec) * invDet;
    if (u < 0.0 || u > 1.0)
    {
        return false;
    }

    vec3 qvec = cross(tvec, edge1);
    float v = dot(rayDirection, qvec) * invDet;
    if (v < 0.0 || (u + v) > 1.0)
    {
        return false;
    }

    float t = dot(edge2, qvec) * invDet;
    if (t <= eps)
    {
        return false;
    }

    hitT = t;
    hitBary = vec2(u, v);
    return true;
}

bool ConfirmCandidateIntersection(rayQueryEXT rayQuery, vec3 rayOrigin, vec3 rayDirection, float tMin, float tMax)
{
    uint drawIndex = rayQueryGetIntersectionInstanceCustomIndexEXT(rayQuery, false);
    if (drawIndex >= pc.drawMetadataCount)
    {
        return true;
    }

    RTShadowDrawMetadata meta = drawMeta[drawIndex];

    const bool windActive =
        (meta.windEnabled != 0u) &&
        (meta.materialWindEnabled != 0u) &&
        (abs(meta.windGlobalStrength) > 1e-6) &&
        (meta.windAmplitude > 1e-6);

    // Fast path when no wind deformation check is required.
    if (!windActive)
    {
        if (meta.alphaType == 0u)
        {
            return true;
        }
        if (meta.alphaType == 2u)
        {
            return false;
        }
    }

    if (all(equal(meta.vertexAddress, uvec2(0u))) ||
        all(equal(meta.indexAddress, uvec2(0u))) ||
        meta.vertexStride < 12u)
    {
        if (meta.alphaType == 2u)
        {
            return false;
        }
        return true;
    }

    uint primitiveIndex = rayQueryGetIntersectionPrimitiveIndexEXT(rayQuery, false);
    uint triBase = meta.indexOffset + primitiveIndex * 3u;

    IndexBufferRef ib = IndexBufferRef(meta.indexAddress);
    uint i0 = ib.indices[triBase + 0u];
    uint i1 = ib.indices[triBase + 1u];
    uint i2 = ib.indices[triBase + 2u];

    uint strideFloats = meta.vertexStride / 4u;
    if (strideFloats < 3u)
    {
        if (meta.alphaType == 2u)
        {
            return false;
        }
        return true;
    }

    VertexBufferRef vb = VertexBufferRef(meta.vertexAddress);

    uint p0 = i0 * strideFloats;
    uint p1 = i1 * strideFloats;
    uint p2 = i2 * strideFloats;

    vec3 localPos0 = vec3(vb.vertices[p0 + 0u], vb.vertices[p0 + 1u], vb.vertices[p0 + 2u]);
    vec3 localPos1 = vec3(vb.vertices[p1 + 0u], vb.vertices[p1 + 1u], vb.vertices[p1 + 2u]);
    vec3 localPos2 = vec3(vb.vertices[p2 + 0u], vb.vertices[p2 + 1u], vb.vertices[p2 + 2u]);

    vec2 hitBary = rayQueryGetIntersectionBarycentricsEXT(rayQuery, false);

    if (windActive)
    {
        float vertexMask0 = 1.0;
        float vertexMask1 = 1.0;
        float vertexMask2 = 1.0;
        if (meta.tangentOffsetBytes > 0u)
        {
            uint tangentOffsetFloats = meta.tangentOffsetBytes / 4u;
            if (strideFloats > tangentOffsetFloats + 3u)
            {
                vertexMask0 = vb.vertices[p0 + tangentOffsetFloats + 3u];
                vertexMask1 = vb.vertices[p1 + tangentOffsetFloats + 3u];
                vertexMask2 = vb.vertices[p2 + tangentOffsetFloats + 3u];
            }
        }

        mat4x3 objToWorld = rayQueryGetIntersectionObjectToWorldEXT(rayQuery, false);
        mat3 model3 = mat3(objToWorld[0], objToWorld[1], objToWorld[2]);

        localPos0 = ApplyWindToLocalPosition(drawIndex, meta, localPos0, model3, vertexMask0);
        localPos1 = ApplyWindToLocalPosition(drawIndex, meta, localPos1, model3, vertexMask1);
        localPos2 = ApplyWindToLocalPosition(drawIndex, meta, localPos2, model3, vertexMask2);

        vec3 worldPos0 = objToWorld * vec4(localPos0, 1.0);
        vec3 worldPos1 = objToWorld * vec4(localPos1, 1.0);
        vec3 worldPos2 = objToWorld * vec4(localPos2, 1.0);

        float windHitT = 0.0;
        vec2 windHitBary = vec2(0.0);
        if (!IntersectRayTriangle(
            rayOrigin,
            rayDirection,
            worldPos0,
            worldPos1,
            worldPos2,
            windHitT,
            windHitBary))
        {
            return false;
        }

        if (windHitT < tMin || windHitT > tMax)
        {
            return false;
        }

        hitBary = windHitBary;
    }

    if (meta.alphaType == 0u)
    {
        return true;
    }

    if (meta.alphaType == 2u)
    {
        return false;
    }

    // Masked material: evaluate albedo alpha at hit UV.
    if (meta.alphaType == 1u)
    {
        if (meta.albedoTextureIndex >= 1024u)
        {
            return meta.baseColorAlpha >= meta.alphaCutoff;
        }

        uint uvOffsetFloats = meta.uvOffsetBytes / 4u;
        if (strideFloats <= uvOffsetFloats + 1u)
        {
            return true;
        }

        uint v0 = i0 * strideFloats + uvOffsetFloats;
        uint v1 = i1 * strideFloats + uvOffsetFloats;
        uint v2 = i2 * strideFloats + uvOffsetFloats;

        vec2 uv0 = vec2(vb.vertices[v0 + 0u], vb.vertices[v0 + 1u]);
        vec2 uv1 = vec2(vb.vertices[v1 + 0u], vb.vertices[v1 + 1u]);
        vec2 uv2 = vec2(vb.vertices[v2 + 0u], vb.vertices[v2 + 1u]);

        float w0 = 1.0 - hitBary.x - hitBary.y;
        vec2 uv = uv0 * w0 + uv1 * hitBary.x + uv2 * hitBary.y;

        float alpha = textureLod(textures[nonuniformEXT(meta.albedoTextureIndex)], uv, 0.0).a;
        alpha *= meta.baseColorAlpha;
        return alpha >= meta.alphaCutoff;
    }

    return true;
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
    if (depth <= 0.00001)
    {
        imageStore(shadowMask, ivec2(pixelCoord), vec4(1.0));
        return;
    }

    float depthDistance = 1.0 - depth;

    if ((pc.cullingFlags & kCullCheckerboard) != 0u &&
        (pc.cullingFlags & kCullShadowLod) != 0u &&
        depthDistance >= clamp(pc.shadowLodDepthThreshold, 0.0, 1.0) &&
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

    // Production bias model for ray-traced shadows:
    // 1) base scene-scale normal offset,
    // 2) slope-scaled term for grazing angles,
    // 3) floating-point ULP floor from world-position magnitude.
    float ngDotL = clamp(dot(receiverNormal, lightDir), 0.0, 1.0);
    float slope = 1.0 - ngDotL;

    float baseBias = max(pc.shadowBias, 1e-7);
    float slopeBiasScale = max(pc.normalBias, 0.0);

    // ULP-sized floor avoids precision re-hit on large world coordinates.
    const float kFloatEpsilon = 1.1920929e-7;
    float maxAbsPos = max(max(abs(worldPos.x), abs(worldPos.y)), abs(worldPos.z));
    float ulpBias = 4.0 * kFloatEpsilon * max(maxAbsPos, 1.0);

    float distanceScale = 1.0 + 0.10 * depthDistance;
    float geometricBias = (baseBias + slopeBiasScale * slope) * distanceScale;

    float bias = max(geometricBias, ulpBias);
    float biasMax = max(baseBias * 8.0, 5e-4);
    bias = clamp(bias, baseBias, biasMax);

    // Offset strictly along geometric receiver normal.
    vec3 rayOrigin = worldPos + receiverNormal * bias;
    vec3 rayDirection = lightDir;

    // ── Fire shadow ray ──────────────────────────────────────────────────
    // Keep tMin consistent with origin offset to skip the source surface only.
    float tMin = bias;
    float tMax = pc.maxRayDistance;

    rayQueryEXT rayQuery;
    rayQueryInitializeEXT(
        rayQuery,
        topLevelAS,
        gl_RayFlagsTerminateOnFirstHitEXT |
        gl_RayFlagsNoOpaqueEXT |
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
        if (rayQueryGetIntersectionTypeEXT(rayQuery, false) ==
            gl_RayQueryCandidateIntersectionTriangleEXT)
        {
            if (ConfirmCandidateIntersection(rayQuery, rayOrigin, rayDirection, tMin, tMax))
            {
                rayQueryConfirmIntersectionEXT(rayQuery);
            }
        }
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
