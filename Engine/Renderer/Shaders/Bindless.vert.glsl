#version 450

/// @brief Bindless vertex shader (Phase 8, updated Phase 15 for lighting).
///
/// Reads the per-entity transform from the transform SSBO. Each GpuTransform
/// now contains both the MVP matrix and the model (world) matrix. The shader
/// outputs world-space position and normal for the fragment shader to use
/// in lighting and shadow calculations.

// ── Transform SSBO (set 1, binding 0) ───────────────────────────────────────
// GpuTransform { mat4 mvp; mat4 model; } -> stored contiguously as mat4 array.
// Entry N: transforms[N*2] = mvp, transforms[N*2+1] = model.

struct GpuTransform
{
    mat4 mvp;
    mat4 model;
    uvec4 skinning;
};

layout(set = 1, binding = 0) readonly buffer TransformBuffer
{
    GpuTransform transforms[];
};

// ── Push constants ───────────────────────────────────────────────────────────

layout(push_constant) uniform PC
{
    uint transformIndex;
    uint materialIndex;
} pc;

// ── Vertex inputs ────────────────────────────────────────────────────────────

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inTexCoord;
layout(location = 3) in vec4 inTangent;

// ── Fragment stage outputs ───────────────────────────────────────────────────

layout(location = 0) out vec2      fragTexCoord;
layout(location = 1) out flat uint fragMaterialIndex;
layout(location = 2) out vec3      fragWorldPos;
layout(location = 3) out vec3      fragWorldNormal;

// ── Main ─────────────────────────────────────────────────────────────────────

void main()
{
    uint drawIndex = pc.transformIndex + gl_InstanceIndex;

    mat4 mvp   = transforms[drawIndex].mvp;
    mat4 model = transforms[drawIndex].model;

    vec4 worldPos = model * vec4(inPosition, 1.0);

    gl_Position       = mvp * vec4(inPosition, 1.0);
    fragTexCoord      = inTexCoord;
    fragMaterialIndex = drawIndex;
    fragWorldPos      = worldPos.xyz;
    fragWorldNormal   = normalize(mat3(model) * inNormal);
}
