#version 460
#extension GL_EXT_nonuniform_qualifier : require

layout(set = 0, binding = 0) uniform sampler2D textures[1024];

layout(set = 1, binding = 5) readonly buffer TaaDataBuffer
{
    mat4 currentViewProjJittered;
    mat4 currentViewProjUnjittered;
    mat4 previousViewProjUnjittered;
    vec4 jitterNdc;
} taaData;

layout(push_constant) uniform PC
{
    uint currColorTex;
    uint histColorTex;
    uint currDepthTex;
    uint histDepthTex;
    uint packedBlend;
    uint packedStability;
    uint flags;
    uint reserved;
} pc;

layout(location = 0) in vec2 fragUv;
layout(location = 0) out vec4 outColor;

struct NeighborhoodStats
{
    vec3 mean;
    vec3 sigma;
    vec3 minColor;
    vec3 maxColor;
};

float DecodeU16Norm(uint packed)
{
    return float(packed & 0xFFFFu) / 10000.0;
}

float DecodeDepthReject(uint packed)
{
    return float(packed & 0xFFFFu) / 1000000.0;
}

vec3 SampleColor(uint idx, vec2 uv)
{
    return texture(textures[nonuniformEXT(idx)], uv).rgb;
}

float SampleDepth(uint idx, vec2 uv)
{
    return texture(textures[nonuniformEXT(idx)], uv).r;
}

vec2 ClampUvToTexelCenter(vec2 uv, vec2 texel)
{
    vec2 lo = texel * 0.5;
    vec2 hi = vec2(1.0) - lo;
    return clamp(uv, lo, hi);
}

float Luma(vec3 c)
{
    return dot(c, vec3(0.299, 0.587, 0.114));
}

float CatmullRomWeight(float x)
{
    x = abs(x);
    if (x < 1.0)
    {
        return 1.5 * x * x * x - 2.5 * x * x + 1.0;
    }
    if (x < 2.0)
    {
        return -0.5 * x * x * x + 2.5 * x * x - 4.0 * x + 2.0;
    }
    return 0.0;
}

NeighborhoodStats ComputeNeighborhood3x3(vec2 centerUv, vec2 texel)
{
    NeighborhoodStats s;
    vec3 sum = vec3(0.0);
    vec3 sumSq = vec3(0.0);
    vec3 mn = vec3(1e20);
    vec3 mx = vec3(-1e20);

    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            vec2 suv = ClampUvToTexelCenter(centerUv + vec2(float(x), float(y)) * texel, texel);
            vec3 c = SampleColor(pc.currColorTex, suv);
            sum += c;
            sumSq += c * c;
            mn = min(mn, c);
            mx = max(mx, c);
        }
    }

    s.mean = sum * (1.0 / 9.0);
    vec3 var = max(sumSq * (1.0 / 9.0) - s.mean * s.mean, vec3(0.0));
    s.sigma = sqrt(var);
    s.minColor = mn;
    s.maxColor = mx;
    return s;
}

vec3 CatmullRomSample(uint texIdx, vec2 sampleUv, vec2 texel, vec3 neighborhoodMin, vec3 neighborhoodMax)
{
    vec2 border = texel * 1.5;
    bool nearEdge =
        sampleUv.x < border.x || sampleUv.y < border.y ||
        sampleUv.x > (1.0 - border.x) || sampleUv.y > (1.0 - border.y);

    if (nearEdge)
    {
        vec3 bilinear = SampleColor(texIdx, ClampUvToTexelCenter(sampleUv, texel));
        return clamp(bilinear, neighborhoodMin, neighborhoodMax);
    }

    vec2 texSize = 1.0 / texel;
    vec2 pixelPos = sampleUv * texSize - 0.5;
    vec2 base = floor(pixelPos);
    vec2 f = pixelPos - base;

    float wx[4];
    float wy[4];
    wx[0] = CatmullRomWeight(1.0 + f.x);
    wx[1] = CatmullRomWeight(f.x);
    wx[2] = CatmullRomWeight(1.0 - f.x);
    wx[3] = CatmullRomWeight(2.0 - f.x);

    wy[0] = CatmullRomWeight(1.0 + f.y);
    wy[1] = CatmullRomWeight(f.y);
    wy[2] = CatmullRomWeight(1.0 - f.y);
    wy[3] = CatmullRomWeight(2.0 - f.y);

    vec3 accum = vec3(0.0);
    float wsum = 0.0;
    for (int j = 0; j < 4; ++j)
    {
        for (int i = 0; i < 4; ++i)
        {
            vec2 tapPixel = base + vec2(float(i - 1), float(j - 1)) + vec2(0.5);
            vec2 tapUv = ClampUvToTexelCenter(tapPixel * texel, texel);
            vec3 c = SampleColor(texIdx, tapUv);
            float w = wx[i] * wy[j];
            accum += c * w;
            wsum += w;
        }
    }

    vec3 bicubic = accum / max(wsum, 1e-6);
    return clamp(bicubic, neighborhoodMin, neighborhoodMax);
}

vec3 VarianceClip(vec3 history, vec3 mean, vec3 sigma, float motionFactor)
{
    float gamma = mix(1.0, 2.0, motionFactor);
    vec3 minBound = mean - gamma * sigma;
    vec3 maxBound = mean + gamma * sigma;
    return clamp(history, minBound, maxBound);
}

vec3 TemporalResolve(vec3 current, vec3 history, float motionLen, float depthValue)
{
    float blend = mix(0.05, 0.7, smoothstep(0.001, 0.02, motionLen));
    float farFactor = smoothstep(0.6, 1.0, 1.0 - depthValue);
    blend = mix(blend, 0.04, farFactor);
    blend = clamp(blend, 0.0, 1.0);
    return mix(history, current, blend);
}

void main()
{
    vec2 texSize = vec2(textureSize(textures[nonuniformEXT(pc.currColorTex)], 0));
    if (texSize.x <= 0.0 || texSize.y <= 0.0)
    {
        outColor = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    vec2 texel = 1.0 / texSize;
    float baseBlend = clamp(DecodeU16Norm(pc.packedBlend), 0.02, 0.98);
    float motionBlend = clamp(float((pc.packedBlend >> 16u) & 0xFFFFu) / 10000.0, 0.02, 0.98);
    float depthReject = clamp(DecodeDepthReject(pc.packedStability), 0.0, 0.06);
    float sharpness = clamp(float((pc.packedStability >> 16u) & 0xFFFFu) / 10000.0, 0.0, 1.0);

    vec3 current = SampleColor(pc.currColorTex, fragUv);

    float currDepth = SampleDepth(pc.currDepthTex, fragUv);
    mat4 invCurrentUnjittered = inverse(taaData.currentViewProjUnjittered);
    vec4 clip = vec4(fragUv * 2.0 - 1.0, currDepth, 1.0);
    vec4 worldPos = invCurrentUnjittered * clip;
    worldPos.xyz /= max(worldPos.w, 1e-6);

    vec4 prevClip = taaData.previousViewProjUnjittered * vec4(worldPos.xyz, 1.0);
    vec2 historyUV = fragUv;
    if (abs(prevClip.w) > 1e-6)
    {
        historyUV = (prevClip.xy / prevClip.w) * 0.5 + 0.5;
    }

    vec2 motion = fragUv - historyUV;
    if (length(motion) < 0.0005)
    {
        motion = vec2(0.0);
    }

    historyUV = fragUv - motion;
    bool validHistory =
        (pc.flags & 1u) != 0u &&
        all(greaterThanEqual(historyUV, vec2(0.0))) &&
        all(lessThanEqual(historyUV, vec2(1.0)));

    if (validHistory)
    {
        float historyDepth = SampleDepth(pc.histDepthTex, historyUV);
        float reprojectedDepth = prevClip.z / max(prevClip.w, 1e-6);
        float depthThreshold = depthReject * mix(1.0, 4.0, smoothstep(0.6, 1.0, 1.0 - currDepth));
        validHistory = abs(reprojectedDepth - historyDepth) <= depthThreshold;
    }

    NeighborhoodStats nb = ComputeNeighborhood3x3(fragUv, texel);
    float motionLen = length(motion);
    float motionFactor = smoothstep(0.001, 0.02, motionLen);

    if (!validHistory)
    {
        vec3 nL = SampleColor(pc.currColorTex, ClampUvToTexelCenter(fragUv + vec2(-1.0, 0.0) * texel, texel));
        vec3 nR = SampleColor(pc.currColorTex, ClampUvToTexelCenter(fragUv + vec2(1.0, 0.0) * texel, texel));
        vec3 nD = SampleColor(pc.currColorTex, ClampUvToTexelCenter(fragUv + vec2(0.0, -1.0) * texel, texel));
        vec3 nU = SampleColor(pc.currColorTex, ClampUvToTexelCenter(fragUv + vec2(0.0, 1.0) * texel, texel));
        vec3 localAvg = 0.25 * (nL + nR + nD + nU);
        float sharpenAmount = mix(0.0, 0.25, sharpness);
        vec3 sharpened = current + (current - localAvg) * sharpenAmount;
        outColor = vec4(clamp(sharpened, nb.minColor, nb.maxColor), 1.0);
        return;
    }

    vec3 history = CatmullRomSample(pc.histColorTex, historyUV, texel, nb.minColor, nb.maxColor);
    history = VarianceClip(history, nb.mean, nb.sigma, motionFactor);
    history = clamp(history, nb.minColor, nb.maxColor);

    float lumaDelta = abs(Luma(current) - Luma(history));
    float reactive = smoothstep(0.02, 0.12, lumaDelta);

    float blend = mix(baseBlend, motionBlend, motionFactor);
    float farFactor = smoothstep(0.6, 1.0, 1.0 - currDepth);
    blend = mix(blend, 0.04, farFactor);
    blend = max(blend, reactive * 0.85);
    blend = clamp(blend, 0.02, 0.98);

    vec3 taaColor = mix(history, current, blend);

    vec3 nL = SampleColor(pc.currColorTex, ClampUvToTexelCenter(fragUv + vec2(-1.0, 0.0) * texel, texel));
    vec3 nR = SampleColor(pc.currColorTex, ClampUvToTexelCenter(fragUv + vec2(1.0, 0.0) * texel, texel));
    vec3 nD = SampleColor(pc.currColorTex, ClampUvToTexelCenter(fragUv + vec2(0.0, -1.0) * texel, texel));
    vec3 nU = SampleColor(pc.currColorTex, ClampUvToTexelCenter(fragUv + vec2(0.0, 1.0) * texel, texel));
    vec3 localAvg = 0.25 * (nL + nR + nD + nU);

    float sharpenAmount = mix(0.02, 0.35, sharpness);
    taaColor += (taaColor - localAvg) * sharpenAmount;
    taaColor = clamp(taaColor, nb.minColor, nb.maxColor);

    outColor = vec4(taaColor, 1.0);
}