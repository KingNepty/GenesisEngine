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
    uint sourceTexIdx = pc.transformIndex;
    uint bloomTexIdx = pc.materialIndex;

    vec3 sourceColor = texture(textures[nonuniformEXT(sourceTexIdx)], fragUv).rgb;
    vec3 bloomColor = texture(textures[nonuniformEXT(bloomTexIdx)], fragUv).rgb;
    outColor = vec4(sourceColor + bloomColor, 1.0);
}
