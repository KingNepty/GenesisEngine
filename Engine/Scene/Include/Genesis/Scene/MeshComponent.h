#pragma once

/// @file MeshComponent.h
/// @brief Scene mesh metadata stored on entities that render mesh geometry.

#include <Genesis/Core/Types.h>
#include <Genesis/Asset/AssetID.h>
#include <vector>

namespace Genesis::Scene
{

/// @brief Built-in mesh geometry kinds.
enum class MeshGeometryType : u32
{
    Cube = 0,
    Plane = 1,
    Sphere = 2,
    Cylinder = 3,
    Cone = 4,
    Grid = 5,
    Capsule = 6,
};

/// @brief Mesh-specific metadata for entities with renderable mesh geometry.
struct MeshComponent
{
    /// @brief Built-in geometry selection used when meshAssetId is not set.
    MeshGeometryType geometryType = MeshGeometryType::Cube;

    /// @brief Optional explicit mesh asset override.
    Asset::AssetID meshAssetId{};

    /// @brief Visibility for rendering and picking.
    bool visible = true;

    /// @brief Optional material asset reference (.gmat logical asset).
    Asset::AssetID materialAssetId{};

    /// @brief Per-slot material asset references.
    std::vector<Asset::AssetID> materialSlots{};

    [[nodiscard]] u32 GetMaterialSlotCount() const
    {
        return static_cast<u32>(materialSlots.size());
    }
};

} // namespace Genesis::Scene
