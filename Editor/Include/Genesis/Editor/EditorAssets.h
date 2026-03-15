#pragma once

/// @file EditorAssets.h
/// @brief Static editor-owned reusable asset descriptors.

#include <Genesis/Core/Containers/Span.h>
#include <Genesis/Core/Math/Vec3.h>
#include <Genesis/Core/Types.h>

namespace Genesis::Editor::EditorAssets
{

struct WireCubeMeshData
{
    Span<const Vec3> vertices{};
    Span<const u16>  indices{};
};

[[nodiscard]] WireCubeMeshData WireCubeMesh();

} // namespace Genesis::Editor::EditorAssets
