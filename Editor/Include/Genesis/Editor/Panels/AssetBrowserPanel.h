#pragma once

/// @file AssetBrowserPanel.h
/// @brief ImGui-based asset browser panel — directory tree, thumbnails, drag-drop.
/// @details Displays the project's asset directory as a navigable tree with
///          file icons, type indicators, and ImGui drag-drop source support
///          for assigning assets to entities in the viewport or inspector.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/String/StringView.h>
#include <Genesis/Asset/GenaFormat.h>
#include <Genesis/Asset/AssetID.h>
#include <Genesis/Editor/EditorIconManager.h>
#include <Genesis/Editor/PreviewRenderer.h>
#include <Genesis/Editor/PanelDrawContext.h>
#include <Genesis/Runtime/MaterialResolver.h>

#include <unordered_map>

namespace Genesis::Runtime { struct EngineContext; }
namespace Genesis::Asset { class AssetImporter; }
namespace Genesis::Asset { class AssetDatabase; }
namespace Genesis::Platform { class FileWatcher; }

namespace Genesis::Editor
{

/// @brief A cached directory entry for the asset browser.
struct AssetBrowserEntry
{
    char     name[128]      = {};    ///< File or directory name.
    char     relativePath[512] = {}; ///< Path relative to the asset root.
    char     runtimePath[512] = {};  ///< Runtime .gena path from descriptor.
    char     extension[16]  = {};    ///< File extension (lowercase, with dot).
    Asset::AssetID assetId  = {};    ///< Stable asset identity from AssetDatabase.
    bool     isDirectory    = false;
    bool     isInternalArtifact = false; ///< True if this is an engine-generated artifact.
    bool     isGenaAsset    = false; ///< True if this is a .gena file.
    bool     isSourceAsset  = false; ///< True if this is an importable source file.
    Asset::GenaAssetType assetType = Asset::GenaAssetType::Unknown;
};

/// @brief ImGui panel for browsing and managing project assets.
///
/// Features:
/// - Directory tree navigation (left pane)
/// - File grid/list with icons (right pane)
/// - ImGui drag-drop source for .gena assets
/// - Double-click to navigate into directories
/// - Breadcrumb path display
/// - File type detection and icon display
/// - Refresh on file watcher notification
class AssetBrowserPanel
{
public:
    AssetBrowserPanel() = default;
    ~AssetBrowserPanel() = default;

    /// @brief Initializes the panel with the project asset root path.
    /// @param assetRoot Relative or absolute path to the asset directory.
    /// @param database  Logical asset database used for browser listing.
    void Initialize(StringView assetRoot, Asset::AssetDatabase* database);

    /// @brief Draws the full asset browser panel.
    /// @param ctx      Panel draw context.
    /// @param importer Asset importer for triggering reimports.
    /// @param watcher  File watcher for detecting changes.
    /// @return true if content was modified.
    [[nodiscard]] bool Draw(PanelDrawContext& ctx,
                            bool* pOpen,
                            Asset::AssetImporter* importer,
                            Platform::FileWatcher* watcher);

    /// @brief Forces a refresh of the current directory listing.
    void Refresh();

    /// @brief Returns the currently selected asset path (relative), or empty.
    [[nodiscard]] StringView GetSelectedAssetPath() const;

    /// @brief Returns true if an asset is currently being dragged.
    [[nodiscard]] bool IsDragging() const { return m_isDragging; }

    /// @brief Returns the drag payload path if dragging, or empty.
    [[nodiscard]] StringView GetDragPayloadPath() const;

    /// @brief Consumes pending request to open the Material Editor panel.
    [[nodiscard]] bool ConsumeOpenMaterialEditorRequest();

    /// @brief Consumes pending request to open a scene file by absolute/relative path.
    [[nodiscard]] bool ConsumeOpenSceneRequest(char* outScenePath, usize outScenePathSize);

    /// @brief Consumes pending request to open Animation System from an animator asset activation.
    [[nodiscard]] bool ConsumeOpenAnimationSystemRequest();

    /// @brief Consumes pending request to open Flow Graph editor from a .gscript asset activation.
    [[nodiscard]] bool ConsumeOpenFlowGraphRequest();

    /// @brief Consumes deferred "create prefab from selected entity" request.
    [[nodiscard]] bool ConsumeCreatePrefabRequest(char* outDirectory, usize outDirectorySize);

    /// @brief Consumes deferred request to import assets into one directory.
    [[nodiscard]] bool ConsumeImportAssetsRequest(char* outDirectory, usize outDirectorySize);

    /// @brief Returns current thumbnail size used by grid mode.
    [[nodiscard]] f32 GetThumbnailSize() const { return m_thumbnailSize; }

    /// @brief Applies thumbnail size used by grid mode.
    void SetThumbnailSize(f32 size);

private:
    static constexpr u32 kMaxEntries = 512;

    struct TextureThumbnailCacheEntry
    {
        void* textureId = nullptr;
        u32   textureIndex = 0;
        bool  valid = false;
    };

    /// @brief Scans the current directory and populates m_entries.
    void ScanDirectory(StringView path);

    /// @brief Ensures material preview support systems are configured.
    void EnsurePreviewSystems(PanelDrawContext& ctx);

    /// @brief Clears cached thumbnail/preview state.
    void InvalidatePreviewCaches();

    /// @brief Resolves preview texture for one browser entry.
    [[nodiscard]] void* ResolveEntryPreviewTexture(const AssetBrowserEntry& entry,
                                                    PanelDrawContext& ctx);

    /// @brief Resolves icon texture for entries without thumbnail previews.
    [[nodiscard]] void* ResolveEntryIconTexture(const AssetBrowserEntry& entry) const;

    /// @brief Maps one asset-browser entry to the icon manager kind.
    [[nodiscard]] static EditorIconKind ResolveIconKind(const AssetBrowserEntry& entry);

    /// @brief Draws the directory tree in the left pane.
    void DrawDirectoryTree(StringView rootPath, Asset::AssetImporter* importer);

    /// @brief Recursively draws a directory tree node.
    void DrawDirectoryTreeNode(StringView dirPath,
                               StringView displayName,
                               Asset::AssetImporter* importer);

    /// @brief Handles drop payload on a destination directory target.
    bool HandleDirectoryDropTarget(const char* destinationDirectory,
                                   Asset::AssetImporter* importer);

    /// @brief Attempts to move one file/folder into a destination directory.
    bool TryMoveEntryToDirectory(const char* sourcePath,
                                 const char* destinationDirectory,
                                 Asset::AssetImporter* importer);

    /// @brief Returns true if one path is part of the active browser selection set.
    [[nodiscard]] bool IsPathSelected(const char* path) const;

    /// @brief Replaces current selection with one path and updates primary selection.
    void SelectSinglePath(const char* path);

    /// @brief Adds one path to selection if not already present.
    void AddSelectedPath(const char* path);

    /// @brief Toggles one path in selection and keeps primary selection coherent.
    void ToggleSelectedPath(const char* path);

    /// @brief Removes one exact path from selection.
    void RemoveSelectedPath(const char* path);

    /// @brief Removes selected entries that live under one deleted path prefix.
    void RemoveSelectionForDeletedPath(const char* deletedPath);

    /// @brief Remaps selected entries when a path prefix changes (move/rename).
    void RemapSelectionPathPrefix(const char* oldPrefix, const char* newPrefix);

    /// @brief Collects selected entries in current directory, or fallback context entry if none are selected.
    [[nodiscard]] u32 CollectSelectedEntries(const AssetBrowserEntry& contextEntry,
                                             AssetBrowserEntry* outEntries,
                                             u32 outCapacity,
                                             bool includeDirectories,
                                             bool includeFiles) const;

    /// @brief Handles delete action for one or many selected entries.
    bool DeleteSelectionOrEntry(const AssetBrowserEntry& contextEntry);

    /// @brief Handles duplicate action for one or many selected file entries.
    bool DuplicateSelectionOrEntry(const AssetBrowserEntry& contextEntry,
                                   Asset::AssetImporter* importer);

    /// @brief Handles per-entry context actions with selection-aware semantics.
    void DrawEntryContextMenu(const AssetBrowserEntry& entry,
                              Asset::AssetImporter* importer);

    /// @brief Handles click/selection interaction for one entry.
    void HandleEntryPressed(const AssetBrowserEntry& entry, bool ctrlHeld);

    /// @brief Handles double-click activation for one entry.
    void HandleEntryDoubleClicked(const AssetBrowserEntry& entry);

    /// @brief Moves one or many drag source paths to destination directory.
    bool TryMoveDraggedSelectionToDirectory(const char* draggedSourcePath,
                                            const char* destinationDirectory,
                                            Asset::AssetImporter* importer);

    /// @brief Draws the content grid/list in the right pane.
    void DrawContentArea(PanelDrawContext& ctx,
                          Asset::AssetImporter* importer);

    /// @brief Draws a single asset entry (icon + label).
    void DrawAssetEntry(const AssetBrowserEntry& entry,
                        PanelDrawContext& ctx,
                        Asset::AssetImporter* importer);

    /// @brief Draws the breadcrumb path navigation bar.
    void DrawBreadcrumbs();

    /// @brief Draws the right-click context menu for the content area.
    void DrawContextMenu(PanelDrawContext& ctx, Asset::AssetImporter* importer);

    /// @brief Draws rename popup for file/folder entries.
    void DrawRenamePopup(Asset::AssetImporter* importer);

    /// @brief Returns a display character/icon for an asset type.
    [[nodiscard]] static const char* GetAssetTypeIcon(Asset::GenaAssetType type);

    /// @brief Returns a display color for an asset type.
    [[nodiscard]] static u32 GetAssetTypeColor(Asset::GenaAssetType type);

    // ── State ────────────────────────────────────────────────────────────
    char m_assetRoot[512]    = {};
    char m_currentDir[512]   = {};
    char m_selectedPath[512] = {};
    bool m_selectedEntries[kMaxEntries] = {};
    u32  m_selectedEntryCount = 0;
    char m_dragPath[512]     = {};
    bool m_isDragging        = false;
    bool m_needsRefresh      = true;
    bool m_initialized       = false;
    bool m_requestOpenMaterialEditor = false;
    bool m_requestOpenScene  = false;
    bool m_requestOpenAnimationSystem = false;
    bool m_requestOpenFlowGraph = false;
    char m_sceneOpenRequestPath[512] = {};
    bool m_requestImportAssets = false;
    char m_importRequestDirectory[512] = {};
    bool m_showListView      = false;   ///< false = grid, true = list.
    f32  m_thumbnailSize     = 80.0f;
    Asset::AssetDatabase* m_assetDatabase = nullptr;

    // ── Cached directory entries ─────────────────────────────────────────
    AssetBrowserEntry    m_entries[kMaxEntries] = {};
    u32                  m_entryCount = 0;

    // ── Search/filter ────────────────────────────────────────────────────
    char m_searchFilter[128] = {};

    // ── Rename state ─────────────────────────────────────────────────────
    char m_renameSourcePath[512] = {};
    char m_renameNewName[128] = {};
    bool m_openRenamePopup = false;
    bool m_requestCreatePrefab = false;
    char m_prefabRequestDirectory[512] = {};

    // ── Preview systems / caches ─────────────────────────────────────────
    static constexpr u32 kMaxTextureThumbnailCacheEntries = 1024;
    PreviewRenderer m_previewRenderer{};
    EditorIconManager m_iconManager{};
    Runtime::MaterialResolver m_thumbnailMaterialResolver{};
    std::unordered_map<u64, TextureThumbnailCacheEntry> m_textureThumbnailCache{};
    bool m_textureThumbnailCacheOverflowWarned = false;
};

} // namespace Genesis::Editor
