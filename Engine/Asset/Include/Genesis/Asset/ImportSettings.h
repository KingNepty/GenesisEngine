#pragma once

/// @file ImportSettings.h
/// @brief Per-asset import configuration for the GenesisImporter pipeline.
/// @details Stores user-configurable import options for each source asset.
///          Serialized alongside the .gena output for repeatable re-imports.

#include <Genesis/Core/Types.h>
#include <Genesis/Asset/GenaFormat.h>

namespace Genesis::Asset
{

/// @brief Texture-specific import settings.
struct TextureImportSettings
{
    bool     generateMips   = true;    ///< Generate mipmaps on import.
    bool     srgb           = true;    ///< Treat as sRGB color data.
    bool     flipVertically = false;   ///< Flip image Y axis on import.
    u32      maxWidth       = 0;       ///< 0 = no limit. Resize if exceeded.
    u32      maxHeight      = 0;       ///< 0 = no limit. Resize if exceeded.
};

/// @brief Mesh-specific import settings.
struct MeshImportSettings
{
    bool  generateNormals      = true;   ///< Generate smooth normals if missing.
    bool  generateTangents     = true;   ///< Generate tangents/bitangents.
    bool  joinIdenticalVerts   = true;   ///< Merge duplicate vertices.
    bool  optimizeMeshes       = true;   ///< Optimize for cache locality.
    bool  importAnimations     = true;   ///< Import animation clips from source scene.
    bool  combineMeshes        = true;   ///< Compact contiguous submeshes by material.
    bool  preserveNodeInstancing = false;///< Emit node instancing manifest from source nodes.
    bool  extractTextures      = true;   ///< Extract textures to <mesh>_extracted.
    bool  extractMaterials     = true;   ///< Extract materials to <mesh>_extracted.
    bool  generateCollisions   = false;  ///< Auto-create mesh collider in editor flows.
    f32   scaleFactor          = 1.0f;   ///< Uniform scale applied on import.
};

/// @brief Combined import settings for any asset type.
struct ImportSettings
{
    GenaAssetType         assetType = GenaAssetType::Unknown;
    TextureImportSettings texture;
    MeshImportSettings    mesh;

    /// @brief Source file path (relative to project root).
    char sourcePath[512] = {};

    /// @brief Output .gena file path (relative to project root).
    char outputPath[512] = {};
};

} // namespace Genesis::Asset
