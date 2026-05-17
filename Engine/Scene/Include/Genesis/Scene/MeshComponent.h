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
    TerrainPatch = 7,
};

/// @brief Mesh-specific metadata for entities with renderable mesh geometry.
struct MeshComponent
{
    /// @brief Built-in geometry selection used when meshAssetId is not set.
    MeshGeometryType geometryType = MeshGeometryType::Cube;

    /// @brief Optional explicit mesh asset override.
    Asset::AssetID meshAssetId{};

    /// @brief Enables automatic distance-based LOD selection for imported mesh assets.
    bool enableLOD = true;

    /// @brief Hysteresis applied to distance-based LOD transitions.
    f32 lodHysteresis = 15.0f;

    /// @brief Runtime-selected LOD index used as hysteresis anchor.
    u32 currentLOD = 0u;

    /// @brief Editor preview override (-1 = auto selection).
    i32 previewLOD = -1;

    /// @brief Visibility for rendering and picking.
    bool visible = true;

    /// @brief Whether this mesh contributes to shadow-map rendering.
    bool castShadows = true;

    /// @brief Optional per-submesh cast-shadow overrides (1=true, 0=false).
    /// Missing entries default to true.
    std::vector<u8> subMeshCastShadows{};

    /// @brief Optional per-submesh collision overrides (1=true, 0=false).
    /// Missing entries default to true.
    std::vector<u8> subMeshEnableCollisions{};

    /// @brief Optional material asset reference (.gmat logical asset).
    Asset::AssetID materialAssetId{};

    /// @brief Per-slot material asset references.
    std::vector<Asset::AssetID> materialSlots{};

    [[nodiscard]] u32 GetMaterialSlotCount() const
    {
        return static_cast<u32>(materialSlots.size());
    }

    [[nodiscard]] bool GetSubMeshCastShadows(u32 subMeshIndex) const
    {
        if (subMeshIndex >= static_cast<u32>(subMeshCastShadows.size()))
        {
            return true;
        }
        return subMeshCastShadows[subMeshIndex] != 0u;
    }

    void SetSubMeshCastShadows(u32 subMeshIndex, bool enabled)
    {
        if (subMeshIndex >= static_cast<u32>(subMeshCastShadows.size()))
        {
            subMeshCastShadows.resize(static_cast<usize>(subMeshIndex) + 1u, 1u);
        }
        subMeshCastShadows[subMeshIndex] = enabled ? 1u : 0u;
    }

    [[nodiscard]] bool GetSubMeshEnableCollisions(u32 subMeshIndex) const
    {
        if (subMeshIndex >= static_cast<u32>(subMeshEnableCollisions.size()))
        {
            return true;
        }
        return subMeshEnableCollisions[subMeshIndex] != 0u;
    }

    void SetSubMeshEnableCollisions(u32 subMeshIndex, bool enabled)
    {
        if (subMeshIndex >= static_cast<u32>(subMeshEnableCollisions.size()))
        {
            subMeshEnableCollisions.resize(static_cast<usize>(subMeshIndex) + 1u, 1u);
        }
        subMeshEnableCollisions[subMeshIndex] = enabled ? 1u : 0u;
    }
};

} // namespace Genesis::Scene
