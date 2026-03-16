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

void main()
{
    uint colorTexIdx = pc.transformIndex;
    uint blendTexIdx = pc.materialIndex;

    vec2 texSize = vec2(textureSize(textures[nonuniformEXT(colorTexIdx)], 0));
    if (texSize.x <= 0.0 || texSize.y <= 0.0)
    {
        outColor = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    vec2 texel = 1.0 / texSize;

    vec4 center = texture(textures[nonuniformEXT(colorTexIdx)], fragUv);
    vec2 weights = texture(textures[nonuniformEXT(blendTexIdx)], fragUv).rg;

    vec3 top = texture(textures[nonuniformEXT(colorTexIdx)], fragUv + vec2(0.0, -1.0) * texel).rgb;
    vec3 bottom = texture(textures[nonuniformEXT(colorTexIdx)], fragUv + vec2(0.0, 1.0) * texel).rgb;
    vec3 left = texture(textures[nonuniformEXT(colorTexIdx)], fragUv + vec2(-1.0, 0.0) * texel).rgb;
    vec3 right = texture(textures[nonuniformEXT(colorTexIdx)], fragUv + vec2(1.0, 0.0) * texel).rgb;

    vec3 horizontalPair = 0.5 * (top + bottom);
    vec3 verticalPair = 0.5 * (left + right);

    float wH = clamp(weights.r, 0.0, 1.0);
    float wV = clamp(weights.g, 0.0, 1.0);
    float wSum = clamp(wH + wV, 0.0, 1.0);

    vec3 pairBlend = center.rgb;
    if (wSum > 0.0001)
    {
        pairBlend = (horizontalPair * wH + verticalPair * wV) / (wH + wV);
    }

    vec3 blended = mix(center.rgb, pairBlend, wSum);

    outColor = vec4(blended, center.a);
}
