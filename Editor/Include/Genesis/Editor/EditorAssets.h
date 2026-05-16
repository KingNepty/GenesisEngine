#pragma once

/// @file EditorAssets.h
/// @brief Static editor-owned reusable asset descriptors.

#include <Genesis/Core/Containers/Span.h>
#include <Genesis/Core/Math/Vec3.h>
#include <Genesis/Core/Types.h>

namespace Genesis::Editor::EditorAssets
{

struct WireMeshData
{
    Span<const Vec3> vertices{};
    Span<const u16>  indices{};
};

using WireCubeMeshData = WireMeshData;

[[nodiscard]] WireMeshData WireCubeMesh();
[[nodiscard]] WireMeshData WireSphereMesh();
[[nodiscard]] WireMeshData WireCapsuleMesh();
[[nodiscard]] WireMeshData WireCylinderMesh();
[[nodiscard]] WireMeshData WireConeMesh();
[[nodiscard]] WireMeshData WireHemisphereMesh();
[[nodiscard]] WireMeshData WireTerrainBrushMesh();

} // namespace Genesis::Editor::EditorAssets
