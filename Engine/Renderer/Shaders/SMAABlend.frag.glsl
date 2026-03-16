#version 460
#extension GL_EXT_nonuniform_qualifier : require

layout(set = 0, binding = 0) uniform sampler2D textures[1024];

layout(push_constant) uniform PC
{
    uint transformIndex;
    uint materialIndex;
} pc;

layout(location = 0) in vec2 fragUv;
layout(location = 0) out vec4 outWeights;

float SampleEdgeChannel(uint edgeTexIdx, vec2 uv, bool horizontal)
{
    vec2 e = texture(textures[nonuniformEXT(edgeTexIdx)], uv).rg;
    return horizontal ? e.r : e.g;
}

void main()
{
    uint edgeTexIdx = pc.transformIndex;
    vec2 texSize = vec2(textureSize(textures[nonuniformEXT(edgeTexIdx)], 0));
    if (texSize.x <= 0.0 || texSize.y <= 0.0)
    {
        outWeights = vec4(0.0);
        return;
    }

    float maxSteps = clamp(float(pc.materialIndex & 0xFFFFu), 1.0, 64.0);
    float cornerRounding = clamp(float((pc.materialIndex >> 16u) & 0xFFFFu) / 100.0, 0.0, 100.0);

    vec2 texel = 1.0 / texSize;
    vec2 edge = texture(textures[nonuniformEXT(edgeTexIdx)], fragUv).rg;

    float weightHorizontal = 0.0;
    float weightVertical = 0.0;

    if (edge.r > 0.0)
    {
        float runUp = 0.0;
        float runDown = 0.0;
        for (int i = 1; i <= int(maxSteps); ++i)
        {
            vec2 upUv = fragUv + vec2(0.0, -float(i)) * texel;
            vec2 dnUv = fragUv + vec2(0.0, float(i)) * texel;
            if (SampleEdgeChannel(edgeTexIdx, upUv, true) > 0.01)
            {
                runUp += 1.0;
            }
            if (SampleEdgeChannel(edgeTexIdx, dnUv, true) > 0.01)
            {
                runDown += 1.0;
            }
        }

        float span = max(1.0, runUp + runDown + 1.0);
        weightHorizontal = clamp((runUp + runDown) / span, 0.0, 1.0) * 0.70;
    }

    if (edge.g > 0.0)
    {
        float runLeft = 0.0;
        float runRight = 0.0;
        for (int i = 1; i <= int(maxSteps); ++i)
        {
            vec2 leftUv = fragUv + vec2(-float(i), 0.0) * texel;
            vec2 rightUv = fragUv + vec2(float(i), 0.0) * texel;
            if (SampleEdgeChannel(edgeTexIdx, leftUv, false) > 0.01)
            {
                runLeft += 1.0;
            }
            if (SampleEdgeChannel(edgeTexIdx, rightUv, false) > 0.01)
            {
                runRight += 1.0;
            }
        }

        float span = max(1.0, runLeft + runRight + 1.0);
        weightVertical = clamp((runLeft + runRight) / span, 0.0, 1.0) * 0.70;
    }

    float cornerReduce = 1.0 - cornerRounding / 100.0;
    float cornerMask = min(edge.r, edge.g);
    float cornerFactor = mix(1.0, cornerReduce, cornerMask);
    weightHorizontal *= cornerFactor;
    weightVertical *= cornerFactor;

    outWeights = vec4(weightHorizontal, weightVertical, 0.0, 1.0);
}
