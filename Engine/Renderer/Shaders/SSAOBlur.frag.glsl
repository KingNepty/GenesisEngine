#version 450
#extension GL_EXT_nonuniform_qualifier : require

layout(set = 0, binding = 0) uniform sampler2D textures[1024];

layout(push_constant) uniform PC
{
    uint transformIndex;
    uint materialIndex;
} pc;

layout(location = 0) out vec4 outColor;

void main()
{
    uint aoTexIdx = pc.transformIndex;
    uint depthTexIdx = pc.materialIndex;

    vec2 aoSize = vec2(textureSize(textures[nonuniformEXT(aoTexIdx)], 0));
    vec2 fullDepthSize = vec2(textureSize(textures[nonuniformEXT(depthTexIdx)], 0));
    if (aoSize.x <= 0.0 || aoSize.y <= 0.0 || fullDepthSize.x <= 0.0 || fullDepthSize.y <= 0.0)
    {
        outColor = vec4(1.0);
        return;
    }

    vec2 uv = gl_FragCoord.xy / aoSize;
    float centerDepth = texture(textures[nonuniformEXT(depthTexIdx)], uv).r;

    vec2 texel = 1.0 / aoSize;
    float sum = 0.0;
    float wsum = 0.0;

    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            vec2 sampleUv = clamp(uv + vec2(float(x), float(y)) * texel, vec2(0.001), vec2(0.999));
            float ao = texture(textures[nonuniformEXT(aoTexIdx)], sampleUv).r;
            float sampleDepth = texture(textures[nonuniformEXT(depthTexIdx)], sampleUv).r;
            float depthWeight = exp(-abs(sampleDepth - centerDepth) * 220.0);
            float kernel = (x == 0 && y == 0) ? 4.0 : ((x == 0 || y == 0) ? 2.0 : 1.0);
            float w = kernel * depthWeight;
            sum += ao * w;
            wsum += w;
        }
    }

    float blurred = (wsum > 0.0) ? (sum / wsum) : 1.0;
    outColor = vec4(blurred, blurred, blurred, 1.0);
}
