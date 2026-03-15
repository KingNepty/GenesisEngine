#version 460
#extension GL_EXT_nonuniform_qualifier : require

layout(set = 0, binding = 0) uniform sampler2D textures[1024];

layout(push_constant) uniform PC
{
    uint transformIndex;
    uint materialIndex;
} pc;

layout(location = 0) in vec2 fragUv;
layout(location = 0) out vec2 outEdges;

float Luma(vec3 c)
{
    return dot(c, vec3(0.299, 0.587, 0.114));
}

void main()
{
    uint colorTexIdx = pc.transformIndex;
    vec2 texSize = vec2(textureSize(textures[nonuniformEXT(colorTexIdx)], 0));
    if (texSize.x <= 0.0 || texSize.y <= 0.0)
    {
        outEdges = vec2(0.0);
        return;
    }

    float threshold = clamp(float(pc.materialIndex & 0xFFFFu) / 10000.0, 0.01, 0.50);
    vec2 texel = 1.0 / texSize;

    vec3 cM = texture(textures[nonuniformEXT(colorTexIdx)], fragUv).rgb;
    vec3 cL = texture(textures[nonuniformEXT(colorTexIdx)], fragUv + vec2(-1.0, 0.0) * texel).rgb;
    vec3 cT = texture(textures[nonuniformEXT(colorTexIdx)], fragUv + vec2(0.0, -1.0) * texel).rgb;

    float lM = Luma(cM);
    float lL = Luma(cL);
    float lT = Luma(cT);

    float edgeHorizontal = step(threshold, abs(lM - lT));
    float edgeVertical = step(threshold, abs(lM - lL));

    outEdges = vec2(edgeHorizontal, edgeVertical);
}
