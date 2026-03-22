#version 460
#extension GL_EXT_nonuniform_qualifier : require

layout(set = 0, binding = 0) uniform sampler2D textures[1024];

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

float Luminance(vec3 c)
{
    return dot(c, vec3(0.2126, 0.7152, 0.0722));
}

void main()
{
    uint sourceTexIdx = pc.transformIndex;
    uint emissiveTexIdx = pc.auxIndex1;
    float threshold = max(uintBitsToFloat(pc.materialIndex), 0.0);
    float knee = max(0.001, 0.5 * max(uintBitsToFloat(pc.auxIndex0), 0.0));

    vec2 texSize = vec2(textureSize(textures[nonuniformEXT(sourceTexIdx)], 0));
    if (texSize.x <= 0.0 || texSize.y <= 0.0)
    {
        outColor = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    vec2 texel = 1.0 / texSize;
    const vec2 offsets[9] = vec2[9](
        vec2(0.0, 0.0),
        vec2(1.0, 0.0),
        vec2(-1.0, 0.0),
        vec2(0.0, 1.0),
        vec2(0.0, -1.0),
        vec2(1.0, 1.0),
        vec2(-1.0, 1.0),
        vec2(1.0, -1.0),
        vec2(-1.0, -1.0));
    const float weights[9] = float[9](
        0.227027,
        0.121621,
        0.121621,
        0.121621,
        0.121621,
        0.071216,
        0.071216,
        0.071216,
        0.071216);

    vec3 bright = vec3(0.0);
    for (int i = 0; i < 9; ++i)
    {
        vec2 sampleUv = fragUv + offsets[i] * texel * 1.75;
        vec3 sampleColor = texture(textures[nonuniformEXT(sourceTexIdx)], sampleUv).rgb;
        float brightness = max(sampleColor.r, max(sampleColor.g, sampleColor.b));

        float soft = brightness - threshold + knee;
        soft = clamp(soft, 0.0, 2.0 * knee);
        soft = (soft * soft) / (4.0 * knee + 1e-4);
        float contribution = max(soft, brightness - threshold);
        vec3 brightColor = sampleColor * (contribution / max(brightness, 1e-4));

        if (emissiveTexIdx != 0xFFFFFFFFu)
        {
            vec3 emissive = texture(textures[nonuniformEXT(emissiveTexIdx)], sampleUv).rgb;
            brightColor += emissive * 1.35;
        }

        bright += brightColor * weights[i];
    }

    outColor = vec4(max(bright, vec3(0.0)), 1.0);
}
