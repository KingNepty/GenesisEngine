#pragma once

/// @file AssetDatabase.h
/// @brief Persistent catalog mapping source assets to their runtime descriptors.
/// @details AssetDatabase is the authoritative in-memory registry of all known
///          assets in a project. It is populated by scanning the Assets/ directory
///          for .genasset sidecar files, and persisted to Library/AssetDB.bin for
///          fast startup.
///
///          Internal storage uses a flat Array<AssetDescriptor> for cache-friendly
///          iteration, with two HashMap<u64, u32> indexes for O(1) lookup by
///          AssetID hash and by source-path hash.
///
///          Thread-safety: not thread-safe. Call from main/editor thread only.

#include <Genesis/Asset/AssetDescriptor.h>
#include <Genesis/Asset/AssetID.h>
#include <Genesis/Core/Result.h>
#include <Genesis/Core/Types.h>
#include <Genesis/Core/Containers/Array.h>
#include <Genesis/Core/Containers/HashMap.h>
#include <Genesis/Core/String/StringView.h>

namespace Genesis::Core::Memory
{
class Allocator;
}

namespace Genesis::Asset
{

// ── Error Codes ───────────────────────────────────────────────────────────────

/// @brief Error codes for AssetDatabase persistence operations.
enum class AssetDatabaseError : u8
{
    InvalidPath,        ///< Empty or too-long path argument.
    FileReadFailed,     ///< Could not open or read the database file.
    FileWriteFailed,    ///< Could not create or write the database file.
    InvalidMagic,       ///< File does not start with expected magic bytes.
    UnsupportedVersion, ///< File version is newer than engine supports.
    CorruptData,        ///< Record count or field sizes are out of range.
};

// ── AssetDatabase ─────────────────────────────────────────────────────────────

/// @brief In-memory registry of all project assets, backed by .genasset sidecars.
///
/// Lifecycle:
///   1. Construct with an allocator.
///   2. Call Initialize().
///   3. Call ScanDirectory(assetRoot) to discover all .genasset files.
///   4. Optionally call Load(dbPath) to restore a previously saved database.
///   5. Use Find* methods for O(1) lookups.
///   6. Call Save(dbPath) to persist to Library/AssetDB.bin.
///   7. Call Shutdown() before destruction.
class AssetDatabase
{
public:
    /// @brief Constructs an empty database backed by the given allocator.
    /// @param allocator Memory source for all internal containers. Must outlive this object.
    explicit AssetDatabase(Core::Memory::Allocator* allocator);
    ~AssetDatabase();

    AssetDatabase(const AssetDatabase&)            = delete;
    AssetDatabase& operator=(const AssetDatabase&) = delete;
    AssetDatabase(AssetDatabase&&)                 = delete;
    AssetDatabase& operator=(AssetDatabase&&)      = delete;

    // ── Lifecycle ─────────────────────────────────────────────────────────

    /// @brief Initializes internal containers. Must be called before any other method.
    void Initialize();

    /// @brief Releases all internal storage. Safe to call without a prior Initialize().
    void Shutdown();

    // ── Persistence ───────────────────────────────────────────────────────

    /// @brief Loads descriptors from a previously saved binary database file.
    /// @param dbPath  Path to the database file (e.g. "Library/AssetDB.bin").
    /// @return Ok on success. Existing entries are merged (duplicate IDs are skipped).
    [[nodiscard]] Result<void, AssetDatabaseError> Load(StringView dbPath);

    /// @brief Saves all registered descriptors to a binary database file.
    /// @param dbPath  Path to write (created or overwritten).
    /// @return Ok on success.
    [[nodiscard]] Result<void, AssetDatabaseError> Save(StringView dbPath) const;

    // ── Registration ──────────────────────────────────────────────────────

    /// @brief Registers a descriptor, or updates an existing one with the same AssetID.
    /// @param desc  Descriptor to insert or update.
    void RegisterDescriptor(const AssetDescriptor& desc);

    /// @brief Removes the asset with the given ID from the database.
    /// @param id  Asset to remove. No-op if not found.
    void RemoveAsset(AssetID id);

    // ── Queries ───────────────────────────────────────────────────────────

    /// @brief Looks up a descriptor by AssetID.
    /// @return Pointer into the descriptor array, or nullptr if not found.
    [[nodiscard]] const AssetDescriptor* FindByID(AssetID id) const;

    /// @brief Looks up a descriptor by project-relative source path.
    /// @param sourcePath  e.g. "Assets/Meshes/Plant01.fbx"
    /// @return Pointer into the descriptor array, or nullptr if not found.
    [[nodiscard]] const AssetDescriptor* FindBySourcePath(StringView sourcePath) const;

    // ── Discovery ─────────────────────────────────────────────────────────

    /// @brief Recursively scans a directory tree for .genasset sidecar files.
    /// @details Parses each found sidecar and registers its descriptor. Missing
    ///          or corrupt sidecars are skipped with a log warning.
    /// @param assetRoot  Absolute path to the root of the Assets/ directory.
    void ScanDirectory(StringView assetRoot);

    // ── Iteration ─────────────────────────────────────────────────────────

    /// @brief Returns the number of registered descriptors.
    [[nodiscard]] u32 GetDescriptorCount() const;

    /// @brief Fills `outDescs` with pointers to descriptors whose sourcePath
    ///        starts with `dirPrefix`.
    /// @param dirPrefix  Project-relative directory prefix (e.g. "Assets/Meshes").
    /// @param outDescs   Caller-provided array of const AssetDescriptor pointers.
    /// @param maxCount   Capacity of outDescs.
    /// @return Number of entries written to outDescs.
    [[nodiscard]] u32 GetDescriptorsInDirectory(StringView dirPrefix,
                                                 const AssetDescriptor** outDescs,
                                                 u32 maxCount) const;

private:
    /// @brief Computes the HashMap key for an AssetID.
    [[nodiscard]] static u64 MakeIdKey(AssetID id);

    /// @brief Computes the HashMap key for a source-path string.
    [[nodiscard]] static u64 MakePathKey(StringView sourcePath);

    /// @brief Rebuilds both HashMap indexes from scratch using m_descriptors.
    void RebuildIndexes();

    /// @brief Recursive helper for ScanDirectory.
    void ScanDirectoryRecursive(const char* absDir);

    Core::Memory::Allocator*  m_allocator    = nullptr;
    bool                      m_initialized  = false;

    /// @brief Flat storage for all descriptors (cache-friendly iteration).
    Array<AssetDescriptor>    m_descriptors;

    /// @brief  AssetID key → index into m_descriptors.
    HashMap<u64, u32>         m_byIdHash;

    /// @brief  sourcePath key → index into m_descriptors.
    HashMap<u64, u32>         m_byPathHash;
};

} // namespace Genesis::Asset
