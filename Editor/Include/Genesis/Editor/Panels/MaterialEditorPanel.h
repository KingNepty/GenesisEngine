#pragma once

/// @file MaterialEditorPanel.h
/// @brief ImGui panel for editing Scene::MaterialComponent values.

#include <Genesis/Core/Types.h>
#include <Genesis/Scene/MaterialComponent.h>

namespace Genesis::ECS { class Registry; }
namespace Genesis::Asset { class AssetDatabase; }

namespace Genesis::Editor
{

struct EditorState;
class UndoRedoSystem;

class MaterialEditorPanel
{
public:
    MaterialEditorPanel() = default;
    ~MaterialEditorPanel() = default;

    /// @brief Opens a .gmat file directly for standalone editing.
    /// @param assetPath   Absolute or project-relative path to the material source file.
    /// @param projectRoot Optional absolute project root used when assetPath is relative.
    /// @return true if the material file was loaded and is editable.
    [[nodiscard]] bool OpenMaterialAssetFromPath(const char* assetPath,
                                                 const char* projectRoot = nullptr);

    /// @brief Exits standalone .gmat editing and switches back to selected entity material editing.
    void UseSelectedEntityMaterial();

    void Draw(EditorState& state,
              ECS::Registry& registry,
              UndoRedoSystem& undoRedo,
              const Asset::AssetDatabase* assetDatabase = nullptr,
              const char* projectRoot = nullptr,
              bool* pOpen = nullptr);

    [[nodiscard]] bool TryGetLiveOverrideForAsset(Asset::AssetID materialAssetId,
                                                  Scene::MaterialComponent& outMaterial) const;

    [[nodiscard]] bool ConsumeSavedMaterialUpdate(Asset::AssetID& outMaterialAssetId,
                                                  Scene::MaterialComponent& outMaterial);

private:
    Scene::MaterialComponent m_standaloneMaterial = {};
    char m_standaloneMaterialPath[1024] = {};
    bool m_hasStandaloneMaterial = false;
    Asset::AssetID m_standaloneMaterialAssetId{};
    bool m_hasPendingSavedMaterialUpdate = false;
    Asset::AssetID m_pendingSavedMaterialAssetId{};
    Scene::MaterialComponent m_pendingSavedMaterial = {};
};

} // namespace Genesis::Editor
