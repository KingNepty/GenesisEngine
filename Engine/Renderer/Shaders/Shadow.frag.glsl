#version 450

/// @brief Shadow depth-only fragment shader (Phase 15).
///
/// Empty fragment shader for depth-only rendering. Vulkan writes depth
/// automatically from gl_Position.z set by the vertex shader.

void main()
{
    // Depth is written automatically.
}
