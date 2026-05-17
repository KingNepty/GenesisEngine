#version 450

#include "Shared/GpuTransform.glslinc"
#include "Shared/GpuDrawParameters.glslinc"

layout(push_constant) uniform PC
{
    uint transformIndex;
    uint materialIndex;
} pc;

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inTexCoord;
layout(location = 3) in vec4 inTangent;

layout(location = 0) out vec2 fragTexCoord;
layout(location = 1) out flat uint fragMaterialIndex;
layout(location = 2) out vec3 fragWorldPos;
layout(location = 3) out vec3 fragWorldNormal;
layout(location = 4) out flat uint fragSelectionIndex;
layout(location = 5) out flat uint fragDrawIndex;

void main()
{
    const uint drawIndex = pc.transformIndex + gl_InstanceIndex;
    const mat4 mvp = transforms[drawIndex].mvp;
    const mat4 model = transforms[drawIndex].model;

    const vec4 worldPos = model * vec4(inPosition, 1.0);
    const GpuDrawParameters drawParamsData = drawParams[drawIndex];

    gl_Position = mvp * vec4(inPosition, 1.0);
    fragTexCoord = inTexCoord;
    fragMaterialIndex = drawParamsData.materialIndex;
    fragWorldPos = worldPos.xyz;
    fragWorldNormal = normalize(mat3(model) * inNormal);
    fragSelectionIndex = drawParamsData.selectionIndex;
    fragDrawIndex = drawIndex;
}
