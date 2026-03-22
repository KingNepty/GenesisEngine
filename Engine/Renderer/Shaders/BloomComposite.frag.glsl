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

void main()
{
    uint brightTexIdx = pc.transformIndex;

    vec2 texSize = vec2(textureSize(textures[nonuniformEXT(brightTexIdx)], 0));
    if (texSize.x <= 0.0 || texSize.y <= 0.0)
    {
        outColor = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    vec2 texel = 1.0 / texSize;
    vec3 bloom = vec3(0.0);
    float totalWeight = 0.0;

    // Dense isotropic kernel to avoid visible radial rings around emissive highlights.
    for (int y = -2; y <= 2; ++y)
    {
        for (int x = -2; x <= 2; ++x)
        {
            vec2 offset = vec2(float(x), float(y));
            float d2 = dot(offset, offset);
            float w = exp(-d2 / 3.2);
            bloom += texture(textures[nonuniformEXT(brightTexIdx)], fragUv + offset * texel * 1.6).rgb * w;
            totalWeight += w;
        }
    }

    // Add a soft wider lobe for cinematic spread without introducing hard sample bands.
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            vec2 offset = vec2(float(x), float(y));
            float d2 = dot(offset, offset);
            float w = 0.45 * exp(-d2 / 1.8);
            bloom += texture(textures[nonuniformEXT(brightTexIdx)], fragUv + offset * texel * 4.0).rgb * w;
            totalWeight += w;
        }
    }

    bloom /= max(totalWeight, 1e-4);

    outColor = vec4(max(bloom, vec3(0.0)), 1.0);
}
