#pragma once

/// @file ImportSettingsPanel.h
/// @brief ImGui panel for editing per-asset import configuration.
/// @details Displays and edits import settings for the currently selected
///          source asset in the asset browser. Supports mesh and texture
///          options, with a "Reimport" button to apply changes.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/String/StringView.h>
#include <Genesis/Asset/ImportSettings.h>
#include <Genesis/Editor/PanelDrawContext.h>

namespace Genesis::Asset { class AssetImporter; }

namespace Genesis::Editor
{

struct EditorState;

/// @brief ImGui panel for per-asset import configuration.
///
/// Shows different property editors depending on the asset type:
/// - Textures: sRGB, mip generation, flip, max resolution
/// - Meshes: normals, tangents, vertex optimization, scale factor
///
/// The panel tracks which source asset is selected and loads/saves
/// import settings alongside the .gena output.
class ImportSettingsPanel
{
public:
    ImportSettingsPanel() = default;
    ~ImportSettingsPanel() = default;

    /// @brief Sets the asset path to edit import settings for.
    /// @param path Relative path to the source asset.
    void SetAssetPath(StringView path);

    /// @brief Draws the import settings panel.
    /// @param ctx      Panel draw context.
    /// @param importer Asset importer for triggering reimports.
    /// @return true if the user pressed "Reimport" (settings may have changed).
    [[nodiscard]] bool Draw(PanelDrawContext& ctx, bool* pOpen, Asset::AssetImporter* importer);

    /// @brief Returns the current import settings.
    [[nodiscard]] const Asset::ImportSettings& GetSettings() const { return m_settings; }

    /// @brief Returns true if the panel has a valid asset selected.
    [[nodiscard]] bool HasAsset() const { return m_settings.sourcePath[0] != '\0'; }

private:
    void DrawTextureSettings();
    void DrawMeshSettings();

    Asset::ImportSettings m_settings;
    bool                  m_dirty = false;
};

} // namespace Genesis::Editor
