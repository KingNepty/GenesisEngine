#version 460

layout(set = 0, binding = 0) uniform sampler2DMS depthMsaa;
layout(set = 0, binding = 1) uniform sampler2DMS normalMsaa;
layout(set = 0, binding = 2) uniform sampler2DMS materialMetaMsaa;

layout(location = 0) out vec4 outNormal;
layout(location = 1) out vec2 outMaterialMeta;

void main()
{
    ivec2 pixelCoord = ivec2(gl_FragCoord.xy);
    int sampleCount = textureSamples(depthMsaa);
    int selectedSample = 0;
    float selectedDepth = -1.0;

    for (int sampleIndex = 0; sampleIndex < sampleCount; ++sampleIndex)
    {
        float sampleDepth = texelFetch(depthMsaa, pixelCoord, sampleIndex).r;
        if (sampleDepth > selectedDepth)
        {
            selectedDepth = sampleDepth;
            selectedSample = sampleIndex;
        }
    }

    if (selectedDepth <= 0.00001)
    {
        outNormal = vec4(0.5, 0.5, 1.0, 1.0);
        outMaterialMeta = vec2(0.0);
        return;
    }

    outNormal = texelFetch(normalMsaa, pixelCoord, selectedSample);
    outMaterialMeta = texelFetch(materialMetaMsaa, pixelCoord, selectedSample).rg;
}