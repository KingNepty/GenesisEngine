#pragma once

/// @file AssetDescriptor.h
/// @brief Per-asset metadata stored as a `.genasset` sidecar alongside source files.
/// @details An AssetDescriptor is the authoritative record for a single source asset.
///          It maps source path → runtime path, stores import settings, dependency
///          list, source hash, and last-import timestamp.
///
///          On disk layout (.genasset binary file):
///          [GnasHeader   – 16 bytes]
///          [GnasBody     – fixed fields]
///          [Dependencies – dependencyCount × 16 bytes]
///          [sourcePath   – sourcePathLen bytes, no null terminator]
///          [runtimePath  – runtimePathLen bytes, no null terminator]
///
///          One .genasset file lives alongside each source asset:
///            Assets/Meshes/Plant01.fbx
///            Assets/Meshes/Plant01.fbx.genasset   ← this file
///
///          The runtime binary lives in Library/:
///            Library/a1b2c3d4e5f67890-0102030405060708.gena

#include <Genesis/Asset/AssetID.h>
#include <Genesis/Asset/GenaFormat.h>
#include <Genesis/Asset/ImportSettings.h>
#include <Genesis/Core/Result.h>
#include <Genesis/Core/Types.h>
#include <Genesis/Core/String/StringView.h>

#include <vector>

namespace Genesis::Asset
{

/// @brief Maximum number of tracked inter-asset dependencies per descriptor.
constexpr u32 kMaxAssetDependencies = 16u;

/// @brief Magic bytes for the .genasset binary file format ("GNAS").
constexpr char kGnasMagic[4] = {'G', 'N', 'A', 'S'};

/// @brief Current .genasset format version.
constexpr u32 kGnasVersion = 5u;

struct MeshLOD
{
    AssetID mesh = AssetID::Invalid();
    u32 vertexCount = 0;
    u32 indexCount = 0;

    f32 distance = 0.0f;
    f32 screenSize = 1.0f;
};

// ── Error Codes ──────────────────────────────────────────────────────────────

/// @brief Error codes for AssetDescriptor load/save operations.
enum class AssetDescriptorError : u8
{
    InvalidPath,       ///< Empty or too-long path argument.
    FileNotFound,      ///< Sidecar file does not exist.
    FileReadFailed,    ///< Could not open or read the file.
    FileWriteFailed,   ///< Could not create or write the file.
    InvalidMagic,      ///< File does not start with "GNAS".
    UnsupportedVersion,///< File version is newer than engine supports.
    CorruptData,       ///< Data is structurally invalid (sizes, counts out of range).
};

// ── AssetDescriptor ───────────────────────────────────────────────────────────

/// @brief Complete metadata record for one source asset.
///
/// Stored as a .genasset binary sidecar next to the source file, and also
/// cached in the AssetDatabase (Library/AssetDB.bin) for fast startup.
///
/// @note Paths are project-relative (e.g. "Assets/Meshes/Plant01.fbx").
struct AssetDescriptor
{
    // ── Identity ─────────────────────────────────────────────────────────

    /// @brief Stable unique ID for this asset. Never changes even if file is renamed.
    AssetID       assetId;

    /// @brief Type of this asset (Mesh, Texture, etc.).
    GenaAssetType assetType       = GenaAssetType::Unknown;

    // ── Paths ─────────────────────────────────────────────────────────────

    /// @brief Project-relative path to the source file.
    /// @example "Assets/Meshes/Plant01.fbx"
    char sourcePath[512]   = {};

    /// @brief Project-relative path to the generated runtime binary.
    /// @example "Library/a1b2c3d4e5f67890-0102030405060708.gena"
    char runtimePath[512]  = {};

    // ── Cache Tracking ────────────────────────────────────────────────────

    /// @brief FNV-1a 64-bit hash of the source file contents at last import.
    /// @details Used to detect source changes and trigger re-import.
    u64 sourceHash       = 0u;

    /// @brief Unix timestamp (seconds) of the last successful import.
    i64 lastImportTime   = 0;

    // ── Import Settings ───────────────────────────────────────────────────

    TextureImportSettings textureSettings;
    MeshImportSettings    meshSettings;

    // ── Dependencies ──────────────────────────────────────────────────────

    /// @brief Number of valid entries in dependencies[].
    u32 dependencyCount = 0u;

    /// @brief IDs of other assets this one depends on (e.g. textures used by a mesh).
    AssetID dependencies[kMaxAssetDependencies] = {};

    /// @brief Optional LOD mesh chain for mesh assets. LOD 0 is highest detail.
    std::vector<MeshLOD> lods{};

    // ── Helpers ───────────────────────────────────────────────────────────

    /// @brief Returns true if the cached runtime binary is stale or missing.
    /// @param projectRoot  Absolute path to the project root directory.
    [[nodiscard]] bool NeedsReimport(StringView projectRoot) const;
};

// ── Free Functions ─────────────────────────────────────────────────────────

/// @brief Loads and parses an AssetDescriptor from a .genasset sidecar file.
/// @param sidecarPath  Project-relative or absolute path to the .genasset file.
/// @return Parsed descriptor, or an error code.
[[nodiscard]] Result<AssetDescriptor, AssetDescriptorError>
LoadDescriptor(StringView sidecarPath);

/// @brief Serializes an AssetDescriptor to a .genasset sidecar file.
/// @param desc       Descriptor to serialize.
/// @param sidecarPath Path to write (created or overwritten).
/// @return Ok on success, or an error code.
[[nodiscard]] Result<void, AssetDescriptorError>
SaveDescriptor(const AssetDescriptor& desc, StringView sidecarPath);

/// @brief Computes the FNV-1a 64-bit hash of a file's contents.
/// @param absPath  Absolute path to the file.
/// @return Hash value, or 0 on failure.
[[nodiscard]] u64 HashSourceFile(StringView absPath);

/// @brief Derives the sidecar path for a given source asset path.
/// @details Appends ".genasset" to the source path.
/// @param sourcePath  Source asset path.
/// @param outBuf      Output buffer.
/// @param bufSize     Size of outBuf in bytes.
/// @return Number of characters written (excluding null), or 0 on failure.
[[nodiscard]] usize DeriveSidecarPath(StringView sourcePath, char* outBuf, usize bufSize);

} // namespace Genesis::Asset
