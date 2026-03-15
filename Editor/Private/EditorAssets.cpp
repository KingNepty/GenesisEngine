/// @file EditorAssets.cpp
/// @brief Static editor-owned reusable asset descriptors.

#include <Genesis/Editor/EditorAssets.h>

namespace Genesis::Editor::EditorAssets
{

namespace
{
static constexpr Vec3 kWireCubeVertices[] = {
    Vec3(-0.5f, -0.5f, -0.5f),
    Vec3( 0.5f, -0.5f, -0.5f),
    Vec3(-0.5f,  0.5f, -0.5f),
    Vec3( 0.5f,  0.5f, -0.5f),
    Vec3(-0.5f, -0.5f,  0.5f),
    Vec3( 0.5f, -0.5f,  0.5f),
    Vec3(-0.5f,  0.5f,  0.5f),
    Vec3( 0.5f,  0.5f,  0.5f),
};

static constexpr u16 kWireCubeIndices[] = {
    0, 1, 1, 3, 3, 2, 2, 0,
    4, 5, 5, 7, 7, 6, 6, 4,
    0, 4, 1, 5, 2, 6, 3, 7,
};
} // namespace

WireCubeMeshData WireCubeMesh()
{
    return WireCubeMeshData{
        .vertices = Span<const Vec3>(kWireCubeVertices),
        .indices = Span<const u16>(kWireCubeIndices),
    };
}

} // namespace Genesis::Editor::EditorAssets
