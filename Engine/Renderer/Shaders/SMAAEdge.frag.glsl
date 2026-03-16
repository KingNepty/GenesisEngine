#version 460
#extension GL_EXT_nonuniform_qualifier : require

layout(set = 0, binding = 0) uniform sampler2D textures[1024];

layout(push_constant) uniform PC
{
    uint transformIndex;
    uint materialIndex;
    uint auxIndex0;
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
    uint depthTexIdx = pc.auxIndex0;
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
    vec3 cR = texture(textures[nonuniformEXT(colorTexIdx)], fragUv + vec2(1.0, 0.0) * texel).rgb;
    vec3 cB = texture(textures[nonuniformEXT(colorTexIdx)], fragUv + vec2(0.0, 1.0) * texel).rgb;

    float lM = Luma(cM);
    float lL = Luma(cL);
    float lT = Luma(cT);
    float lR = Luma(cR);
    float lB = Luma(cB);

    float zM = texture(textures[nonuniformEXT(depthTexIdx)], fragUv).r;
    float zL = texture(textures[nonuniformEXT(depthTexIdx)], fragUv + vec2(-1.0, 0.0) * texel).r;
    float zT = texture(textures[nonuniformEXT(depthTexIdx)], fragUv + vec2(0.0, -1.0) * texel).r;
    float zR = texture(textures[nonuniformEXT(depthTexIdx)], fragUv + vec2(1.0, 0.0) * texel).r;
    float zB = texture(textures[nonuniformEXT(depthTexIdx)], fragUv + vec2(0.0, 1.0) * texel).r;

    float dTop = abs(lM - lT);
    float dLeft = abs(lM - lL);
    float dRight = abs(lM - lR);
    float dBottom = abs(lM - lB);

    float depthScale = max(zM, 0.001);
    float dzTop = abs(zM - zT) / depthScale;
    float dzLeft = abs(zM - zL) / depthScale;
    float dzRight = abs(zM - zR) / depthScale;
    float dzBottom = abs(zM - zB) / depthScale;

    float maxDelta = max(max(dTop, dLeft), max(dRight, dBottom));
    float localContrast = smoothstep(threshold, threshold * 3.0, maxDelta);

    float edgeHorizontal = max(
        smoothstep(threshold * 0.50, threshold * 1.40, dTop),
        smoothstep(threshold * 0.50, threshold * 1.40, dBottom)) * localContrast;
    float edgeVertical = max(
        smoothstep(threshold * 0.50, threshold * 1.40, dLeft),
        smoothstep(threshold * 0.50, threshold * 1.40, dRight)) * localContrast;

    float depthEdgeHorizontal = max(
        smoothstep(0.0025, 0.025, dzTop),
        smoothstep(0.0025, 0.025, dzBottom));
    float depthEdgeVertical = max(
        smoothstep(0.0025, 0.025, dzLeft),
        smoothstep(0.0025, 0.025, dzRight));

    edgeHorizontal = max(edgeHorizontal, depthEdgeHorizontal * 0.9);
    edgeVertical = max(edgeVertical, depthEdgeVertical * 0.9);

    outEdges = vec2(edgeHorizontal, edgeVertical);
}
