#pragma once

/// @file AssetImporter.h
/// @brief Coordinates re-importing source assets via the GenesisImporter tool.
/// @details Detects source asset changes (via FileWatcher events), invokes
///          GenesisImporter to produce updated .gena files, and triggers
///          hot-reload of loaded assets through the AssetRegistry/AssetLoader.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/String/StringView.h>
#include <Genesis/Asset/ImportSettings.h>
#include <Genesis/Asset/AssetHandle.h>

namespace Genesis::Core::Memory { class Allocator; }

namespace Genesis::Asset
{

class AssetDatabase;
class AssetRegistry;
class AssetLoader;

/// @brief Error codes for import operations.
enum class AssetImporterError : u8
{
    InvalidPath,
    ImporterNotFound,
    ImportFailed,
    UnsupportedType,
    InternalError,
};

/// @brief Tracks pending and completed reimport operations.
struct ReimportRequest
{
    char      sourcePath[512] = {};
    char      outputPath[512] = {};
    GenaAssetType assetType   = GenaAssetType::Unknown;
    bool      hasImportSettings = false;
    ImportSettings importSettings{};
    bool      completed       = false;
    bool      success         = false;
    u32       requestId       = 0;
};

/// @brief Manages source-to-gena import pipeline and hot-reload coordination.
///
/// Workflow:
/// 1. EditorApp detects file changes via FileWatcher.
/// 2. Calls RequestReimport() for modified source files.
/// 3. AssetImporter invokes GenesisImporter.exe as a child process.
/// 4. On success, triggers asset reload through AssetRegistry/AssetLoader.
///
/// @note Not thread-safe. Call from main thread only.
class AssetImporter
{
public:
    AssetImporter(
        Core::Memory::Allocator* allocator,
        AssetDatabase*           database,
        AssetRegistry*           registry,
        AssetLoader*             loader);
    ~AssetImporter();

    AssetImporter(const AssetImporter&) = delete;
    AssetImporter& operator=(const AssetImporter&) = delete;
    AssetImporter(AssetImporter&&) = delete;
    AssetImporter& operator=(AssetImporter&&) = delete;

    /// @brief Sets the path to the GenesisImporter executable.
    /// @param path Absolute or relative path to GenesisImporter.exe.
    void SetImporterPath(StringView path);

    /// @brief Sets the project root directory for resolving relative paths.
    /// @param path Absolute path to the project root.
    void SetProjectRoot(StringView path);

    /// @brief Queues a source file for re-import.
    /// @param sourcePath Relative path to the source file (e.g., "Assets/hero.gltf").
    /// @param outputPath Relative path for the .gena output (e.g., "Assets/hero_mesh.gena").
    /// @param type        Asset type. If Unknown, auto-detected from extension.
    /// @return Request ID, or 0 on failure.
    [[nodiscard]] u32 RequestReimport(
        StringView sourcePath,
        StringView outputPath,
        GenaAssetType type,
        const ImportSettings* importSettings = nullptr);

    /// @brief Applies import settings to the source asset descriptor sidecar.
    /// @param settings Import settings to persist.
    /// @return true if settings were saved.
    [[nodiscard]] bool ApplyImportSettings(const ImportSettings& settings);

    /// @brief Processes completed reimport requests and triggers reloads.
    /// @return Number of completed reimports processed this call.
    [[nodiscard]] u32 PumpCompleted();

    /// @brief Returns true if any reimport requests are pending.
    [[nodiscard]] bool HasPendingRequests() const;

    /// @brief Returns number of pending reimport requests.
    [[nodiscard]] u32 GetPendingCount() const;

    /// @brief Attempts to determine the asset type from a file extension.
    /// @param path File path to examine.
    /// @return Detected asset type, or Unknown.
    [[nodiscard]] static GenaAssetType DetectAssetType(StringView path);

    /// @brief Derives the absolute .gena output path for a source file.
    /// @details Looks up the AssetDatabase for an existing descriptor; if none
    ///          exists a new AssetID is generated, the descriptor is saved to a
    ///          .genasset sidecar, and the asset is registered in the database.
    ///          Returns an absolute path suitable for passing as --output to
    ///          GenesisImporter.exe.
    /// @param sourcePath  Absolute or project-relative path to the source file.
    /// @param outBuffer   Buffer to write the output path into.
    /// @param bufferSize  Size of outBuffer in bytes.
    /// @return true if a valid output path was written.
    [[nodiscard]] bool DeriveOutputPath(
        StringView sourcePath,
        char* outBuffer,
        usize bufferSize);

    /// @brief Triggers a hot-reload for a specific asset handle.
    /// @param handle Asset to reload.
    /// @param genaPath Path to the updated .gena file.
    /// @return true if reload was initiated.
    [[nodiscard]] bool ReloadAsset(AssetHandleBase handle, StringView genaPath);

private:
    /// @brief Executes GenesisImporter as a child process (blocking).
    [[nodiscard]] bool RunImporter(
        StringView sourcePath,
        StringView outputPath,
        GenaAssetType type,
        const ImportSettings* importSettings);

    Core::Memory::Allocator* m_allocator = nullptr;
    AssetDatabase*           m_database  = nullptr;
    AssetRegistry*           m_registry  = nullptr;
    AssetLoader*             m_loader    = nullptr;

    char m_importerPath[512]  = {};
    char m_projectRoot[512]   = {};

    static constexpr u32 kMaxPendingRequests = 32;
    ReimportRequest      m_requests[kMaxPendingRequests] = {};
    u32                  m_requestCount  = 0;
    u32                  m_nextRequestId = 1;
};

} // namespace Genesis::Asset
