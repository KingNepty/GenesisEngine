#version 460
#extension GL_EXT_nonuniform_qualifier : require

layout(set = 0, binding = 0) uniform sampler2D textures[1024];

layout(push_constant) uniform PC
{
    uint transformIndex;
    uint materialIndex;
} pc;

layout(location = 0) in vec2 fragUv;
layout(location = 0) out vec4 outColor;

float Luma(vec3 c)
{
    return dot(c, vec3(0.299, 0.587, 0.114));
}

void main()
{
    uint colorTexIdx = pc.transformIndex;
    float edgeThreshold = clamp(float(pc.materialIndex & 0xFFFFu) / 10000.0, 0.01, 0.50);
    float subpixelBlend = clamp(float((pc.materialIndex >> 16u) & 0xFFFFu) / 10000.0, 0.0, 1.0);
    vec2 texSize = vec2(textureSize(textures[nonuniformEXT(colorTexIdx)], 0));
    if (texSize.x <= 0.0 || texSize.y <= 0.0)
    {
        outColor = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    vec2 texel = 1.0 / texSize;

    vec3 rgbM  = texture(textures[nonuniformEXT(colorTexIdx)], fragUv).rgb;
    vec3 rgbNW = texture(textures[nonuniformEXT(colorTexIdx)], fragUv + vec2(-1.0, -1.0) * texel).rgb;
    vec3 rgbNE = texture(textures[nonuniformEXT(colorTexIdx)], fragUv + vec2( 1.0, -1.0) * texel).rgb;
    vec3 rgbSW = texture(textures[nonuniformEXT(colorTexIdx)], fragUv + vec2(-1.0,  1.0) * texel).rgb;
    vec3 rgbSE = texture(textures[nonuniformEXT(colorTexIdx)], fragUv + vec2( 1.0,  1.0) * texel).rgb;

    float lumaM  = Luma(rgbM);
    float lumaNW = Luma(rgbNW);
    float lumaNE = Luma(rgbNE);
    float lumaSW = Luma(rgbSW);
    float lumaSE = Luma(rgbSE);

    float lumaMin = min(lumaM, min(min(lumaNW, lumaNE), min(lumaSW, lumaSE)));
    float lumaMax = max(lumaM, max(max(lumaNW, lumaNE), max(lumaSW, lumaSE)));
    float range = lumaMax - lumaMin;

    if (range < max(0.0312, lumaMax * edgeThreshold))
    {
        outColor = vec4(rgbM, 1.0);
        return;
    }

    vec2 dir;
    dir.x = -((lumaNW + lumaNE) - (lumaSW + lumaSE));
    dir.y =  ((lumaNW + lumaSW) - (lumaNE + lumaSE));

    float dirReduce = max((lumaNW + lumaNE + lumaSW + lumaSE) * 0.03125, 0.0078125);
    float invDirMin = 1.0 / (min(abs(dir.x), abs(dir.y)) + dirReduce);
    dir = clamp(dir * invDirMin, vec2(-8.0), vec2(8.0)) * texel;

    vec3 rgbA = 0.5 * (
        texture(textures[nonuniformEXT(colorTexIdx)], fragUv + dir * (1.0 / 3.0 - 0.5)).rgb +
        texture(textures[nonuniformEXT(colorTexIdx)], fragUv + dir * (2.0 / 3.0 - 0.5)).rgb);

    vec3 rgbB = rgbA * 0.5 + 0.25 * (
        texture(textures[nonuniformEXT(colorTexIdx)], fragUv + dir * -0.5).rgb +
        texture(textures[nonuniformEXT(colorTexIdx)], fragUv + dir * 0.5).rgb);

    float lumaB = Luma(rgbB);
    vec3 aaColor = rgbB;
    if (lumaB < lumaMin || lumaB > lumaMax)
    {
        aaColor = rgbA;
    }

    float edgeStrength = clamp(range / max(lumaMax, 0.001), 0.0, 1.0);
    float adaptiveBlend = subpixelBlend * mix(0.55, 1.0, smoothstep(0.08, 0.28, edgeStrength));

    outColor = vec4(mix(rgbM, aaColor, adaptiveBlend), 1.0);
}
