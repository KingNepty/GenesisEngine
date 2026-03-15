#version 460

layout(push_constant) uniform EditorBoundsPC
{
    mat4 mvp;
    vec4 color;
} pc;

layout(location = 0) in vec3 inPosition;

void main()
{
    gl_Position = pc.mvp * vec4(inPosition, 1.0);
}
