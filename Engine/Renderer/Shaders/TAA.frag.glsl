#version 460
#extension GL_EXT_nonuniform_qualifier : require

layout(set = 0, binding = 0) uniform sampler2D textures[1024];
layout(set = 1, binding = 5) readonly buffer TaaDataBuffer
{
    mat4 currentViewProj;
    mat4 previousViewProj;
    vec4 jitterNdc;
} taaData;

layout(push_constant) uniform PC
{
    uint transformIndex;
    uint materialIndex;
    uint auxIndex0;
    uint auxIndex1;
    uint packed0;
    uint packed1;
    uint flags;
    uint reserved;
} pc;

layout(location = 0) in vec2 fragUv;
layout(location = 0) out vec4 outColor;

float Luma(vec3 c)
{
    return dot(c, vec3(0.299, 0.587, 0.114));
}

vec3 SampleCurrent(uint texIdx, vec2 uv)
{
    return texture(textures[nonuniformEXT(texIdx)], uv).rgb;
}

vec2 ReprojectHistoryUv(vec2 uv, float depth, out float motionLen)
{
    motionLen = 0.0;
    if (depth >= 0.99999)
    {
        return uv;
    }

    vec4 currClip = vec4(uv * 2.0 - 1.0, depth, 1.0);
    vec4 worldPos = inverse(taaData.currentViewProj) * currClip;
    if (abs(worldPos.w) < 1e-6)
    {
        return uv;
    }
    worldPos /= worldPos.w;

    vec4 prevClip = taaData.previousViewProj * worldPos;
    if (abs(prevClip.w) < 1e-6)
    {
        return uv;
    }

    vec2 prevUv = (prevClip.xy / prevClip.w) * 0.5 + 0.5;

    vec2 currUvUnjittered = uv - 0.5 * taaData.jitterNdc.xy;
    vec2 prevUvUnjittered = prevUv - 0.5 * taaData.jitterNdc.zw;
    motionLen = length(currUvUnjittered - prevUvUnjittered);

    return prevUv;
}

void main()
{
    uint currColorTexIdx = pc.transformIndex;
    uint histColorTexIdx = pc.materialIndex;
    uint currDepthTexIdx = pc.auxIndex0;
    uint histDepthTexIdx = pc.auxIndex1;

    bool historyValid = (pc.flags & 1u) != 0u;

    float baseBlend = clamp(float(pc.packed0 & 0xFFFFu) / 10000.0, 0.05, 0.60);
    float motionBlend = clamp(float((pc.packed0 >> 16u) & 0xFFFFu) / 10000.0, baseBlend, 0.95);
    float depthReject = clamp(float(pc.packed1 & 0xFFFFu) / 1000000.0, 0.0005, 0.05);
    float sharpness = clamp(float((pc.packed1 >> 16u) & 0xFFFFu) / 10000.0, 0.0, 0.5);

    vec2 texSize = vec2(textureSize(textures[nonuniformEXT(currColorTexIdx)], 0));
    if (texSize.x <= 0.0 || texSize.y <= 0.0)
    {
        outColor = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    vec2 texel = 1.0 / texSize;
    vec3 cM = SampleCurrent(currColorTexIdx, fragUv);

    vec3 n0 = SampleCurrent(currColorTexIdx, fragUv + vec2(-1.0, 0.0) * texel);
    vec3 n1 = SampleCurrent(currColorTexIdx, fragUv + vec2(1.0, 0.0) * texel);
    vec3 n2 = SampleCurrent(currColorTexIdx, fragUv + vec2(0.0, -1.0) * texel);
    vec3 n3 = SampleCurrent(currColorTexIdx, fragUv + vec2(0.0, 1.0) * texel);

    float lumaL = Luma(n0);
    float lumaR = Luma(n1);
    float lumaT = Luma(n2);
    float lumaB = Luma(n3);

    float gradX = abs(lumaR - lumaL);
    float gradY = abs(lumaB - lumaT);
    vec3 edgeAA = (gradX > gradY) ? (0.5 * (n0 + n1)) : (0.5 * (n2 + n3));

    vec3 nbMin = min(cM, min(min(n0, n1), min(n2, n3)));
    vec3 nbMax = max(cM, max(max(n0, n1), max(n2, n3)));

    float currDepth = texture(textures[nonuniformEXT(currDepthTexIdx)], fragUv).r;
    float reprojMotion = 0.0;
    vec2 histUv = ReprojectHistoryUv(fragUv, currDepth, reprojMotion);
    bool reprojectedInside = all(greaterThanEqual(histUv, vec2(0.0))) &&
                             all(lessThanEqual(histUv, vec2(1.0)));
    bool useHistory = historyValid && reprojectedInside;

    vec3 hist = texture(textures[nonuniformEXT(histColorTexIdx)], clamp(histUv, vec2(0.0), vec2(1.0))).rgb;

    float minL = min(min(lumaL, lumaR), min(lumaT, lumaB));
    float maxL = max(max(lumaL, lumaR), max(lumaT, lumaB));
    float lumaRange = maxL - minL;
    float clampExpand = mix(0.0015, 0.015, smoothstep(0.0, 0.2, lumaRange));

    float edgeAaStrength = smoothstep(0.03, 0.22, lumaRange) * 0.35;
    vec3 cCurr = mix(cM, edgeAA, edgeAaStrength);

    if (!useHistory)
    {
        outColor = vec4(cCurr, 1.0);
        return;
    }

    hist = clamp(hist, nbMin - vec3(clampExpand), nbMax + vec3(clampExpand));

    float histDepth = texture(textures[nonuniformEXT(histDepthTexIdx)], clamp(histUv, vec2(0.0), vec2(1.0))).r;
    float depthDelta = abs(currDepth - histDepth) / max(currDepth, 0.001);
    float depthMotion = smoothstep(depthReject, depthReject * 6.0, depthDelta);
    float cameraMotion = smoothstep(0.0005, 0.03, reprojMotion);

    float lumaDelta = abs(Luma(cCurr) - Luma(hist));
    float reactive = smoothstep(0.03, 0.14, lumaDelta);
    float edgeFactor = smoothstep(0.02, 0.16, lumaRange);

    vec3 localAvg = (cM + n0 + n1 + n2 + n3) * 0.2;
    float detail = length(cM - localAvg);
    float detailFactor = smoothstep(0.02, 0.12, detail);
    float farFactor = smoothstep(0.65, 0.98, currDepth);

    float blend = mix(baseBlend, motionBlend, max(max(depthMotion, reactive), cameraMotion));
    // Preserve more history on strong edges to actually smooth jaggies.
    blend = mix(blend, max(0.04, baseBlend * 0.75), edgeFactor * 0.35);
    // Keep distant/high-frequency surfaces from becoming muddy.
    blend = mix(blend, min(0.80, motionBlend + 0.08), max(detailFactor, farFactor) * 0.20);
    blend = clamp(blend, 0.04, 0.90);
    vec3 taa = mix(hist, cCurr, blend);

    vec3 blur = localAvg;
    vec3 sharpened = taa + (taa - blur) * sharpness;

    vec3 finalColor = clamp(sharpened, nbMin - vec3(0.02), nbMax + vec3(0.02));
    outColor = vec4(finalColor, 1.0);
}
