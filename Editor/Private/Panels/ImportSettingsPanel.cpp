/// @file ImportSettingsPanel.cpp
/// @brief Implementation of the per-asset import settings panel.
/// @details Provides ImGui property editors for texture and mesh import
///          options, with a "Reimport" action button.

#include <Genesis/Editor/Panels/ImportSettingsPanel.h>
#include <Genesis/Asset/AssetImporter.h>
#include <Genesis/Core/Log/Log.h>

#include <imgui.h>

#include <cstring>

namespace Genesis::Editor
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Editor;
} // anonymous namespace

void ImportSettingsPanel::SetAssetPath(StringView path)
{
    if (!path.IsEmpty())
    {
        const usize currentLen = std::strlen(m_settings.sourcePath);
        if (currentLen == path.Length()
            && std::memcmp(m_settings.sourcePath, path.Data(), path.Length()) == 0)
        {
            return;
        }
    }

    std::memset(&m_settings, 0, sizeof(Asset::ImportSettings));
    m_dirty = false;

    if (path.IsEmpty())
    {
        return;
    }

    const usize copyLen = (path.Length() < sizeof(m_settings.sourcePath) - 1)
                            ? path.Length()
                            : sizeof(m_settings.sourcePath) - 1;
    std::memcpy(m_settings.sourcePath, path.Data(), copyLen);
    m_settings.sourcePath[copyLen] = '\0';

    // Auto-detect asset type from extension.
    m_settings.assetType = Asset::AssetImporter::DetectAssetType(path);

    // Output path is resolved lazily via the live AssetImporter + AssetDatabase.
    m_settings.outputPath[0] = '\0';

    // Set defaults.
    m_settings.texture = Asset::TextureImportSettings{};
    m_settings.mesh    = Asset::MeshImportSettings{};
    if (m_settings.assetType == Asset::GenaAssetType::Mesh)
    {
        m_settings.mesh.extractTextures = true;
        m_settings.mesh.extractMaterials = true;
    }
}

bool ImportSettingsPanel::Draw(PanelDrawContext& /*ctx*/, bool* pOpen, Asset::AssetImporter* importer)
{
    bool reimportRequested = false;

    if (!ImGui::Begin("Import Settings", pOpen))
    {
        ImGui::End();
        return false;
    }

    if (!HasAsset())
    {
        ImGui::TextDisabled("Select a source asset in the Asset Browser");
        ImGui::TextDisabled("to view and edit import settings.");
        ImGui::End();
        return false;
    }

    // ── Header ──────────────────────────────────────────────────────────
    ImGui::Text("Source: %s", m_settings.sourcePath);

    // Resolve output path on-demand (needs a live AssetDatabase).
    if (m_settings.outputPath[0] == '\0' && importer != nullptr)
    {
        static_cast<void>(importer->DeriveOutputPath(
            StringView(m_settings.sourcePath),
            m_settings.outputPath,
            sizeof(m_settings.outputPath)));
    }
    ImGui::Text("Output: %s", m_settings.outputPath);

    const char* typeName = "Unknown";
    switch (m_settings.assetType)
    {
        case Asset::GenaAssetType::Mesh:     typeName = "Mesh";    break;
        case Asset::GenaAssetType::Texture:  typeName = "Texture"; break;
        case Asset::GenaAssetType::Shader:   typeName = "Shader";  break;
        case Asset::GenaAssetType::Material: typeName = "Material"; break;
        case Asset::GenaAssetType::Scene:    typeName = "Scene";   break;
        case Asset::GenaAssetType::Animation:typeName = "Animation"; break;
        case Asset::GenaAssetType::Skeleton: typeName = "Skeleton"; break;
        default: break;
    }
    ImGui::Text("Type: %s", typeName);

    ImGui::Separator();

    // ── Type-specific settings ──────────────────────────────────────────
    switch (m_settings.assetType)
    {
        case Asset::GenaAssetType::Texture:
            DrawTextureSettings();
            break;
        case Asset::GenaAssetType::Mesh:
            DrawMeshSettings();
            break;
        default:
            ImGui::TextDisabled("No configurable settings for this asset type.");
            break;
    }

    ImGui::Separator();

    // ── Reimport button ─────────────────────────────────────────────────
    if (importer != nullptr)
    {
        if (ImGui::Button("Reimport", ImVec2(120.0f, 0.0f)))
        {
            static_cast<void>(importer->ApplyImportSettings(m_settings));
            static_cast<void>(importer->RequestReimport(
                StringView(m_settings.sourcePath),
                StringView(m_settings.outputPath),
                m_settings.assetType,
                &m_settings));

            reimportRequested = true;
            m_dirty = false;

            GEN_LOG_INFO(kLogCategory, "[ImportSettings] Reimport requested: %s",
                         m_settings.sourcePath);
        }

        ImGui::SameLine();
        if (m_dirty)
        {
            ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.2f, 1.0f), "(unsaved changes)");
        }
    }
    else
    {
        ImGui::TextDisabled("Importer not available.");
    }

    ImGui::End();
    return reimportRequested;
}

void ImportSettingsPanel::DrawTextureSettings()
{
    auto& tex = m_settings.texture;

    if (ImGui::CollapsingHeader("Texture Import", ImGuiTreeNodeFlags_DefaultOpen))
    {
        if (ImGui::Checkbox("Generate Mipmaps", &tex.generateMips))
        {
            m_dirty = true;
        }

        if (ImGui::Checkbox("sRGB Color Space", &tex.srgb))
        {
            m_dirty = true;
        }

        if (ImGui::Checkbox("Flip Vertically", &tex.flipVertically))
        {
            m_dirty = true;
        }
    }

    if (ImGui::CollapsingHeader("Texture Limits", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::Text("Max Resolution (0 = no limit):");

        int maxW = static_cast<int>(tex.maxWidth);
        int maxH = static_cast<int>(tex.maxHeight);

        if (ImGui::InputInt("Max Width", &maxW))
        {
            if (maxW < 0) { maxW = 0; }
            tex.maxWidth = static_cast<u32>(maxW);
            m_dirty = true;
        }

        if (ImGui::InputInt("Max Height", &maxH))
        {
            if (maxH < 0) { maxH = 0; }
            tex.maxHeight = static_cast<u32>(maxH);
            m_dirty = true;
        }
    }
}

void ImportSettingsPanel::DrawMeshSettings()
{
    auto& mesh = m_settings.mesh;

    if (ImGui::CollapsingHeader("Geometry Processing", ImGuiTreeNodeFlags_DefaultOpen))
    {
        if (ImGui::Checkbox("Generate Normals", &mesh.generateNormals))
        {
            m_dirty = true;
        }

        if (ImGui::Checkbox("Generate Tangents", &mesh.generateTangents))
        {
            m_dirty = true;
        }

        if (ImGui::Checkbox("Join Identical Vertices", &mesh.joinIdenticalVerts))
        {
            m_dirty = true;
        }

        if (ImGui::Checkbox("Optimize Meshes", &mesh.optimizeMeshes))
        {
            m_dirty = true;
        }
    }

    if (ImGui::CollapsingHeader("Animation and Instancing", ImGuiTreeNodeFlags_DefaultOpen))
    {
        if (ImGui::Checkbox("Import Animations", &mesh.importAnimations))
        {
            m_dirty = true;
        }

        if (ImGui::Checkbox("Combine Meshes (material compaction)", &mesh.combineMeshes))
        {
            m_dirty = true;
        }

        if (ImGui::Checkbox("Preserve Node Instancing Manifest", &mesh.preserveNodeInstancing))
        {
            m_dirty = true;
        }
    }

    if (ImGui::CollapsingHeader("Material Extraction", ImGuiTreeNodeFlags_DefaultOpen))
    {
        if (ImGui::Checkbox("Extract Textures", &mesh.extractTextures))
        {
            m_dirty = true;
        }

        if (ImGui::Checkbox("Extract Materials", &mesh.extractMaterials))
        {
            m_dirty = true;
        }
    }

    if (ImGui::CollapsingHeader("Collision and Scale", ImGuiTreeNodeFlags_DefaultOpen))
    {
        if (ImGui::Checkbox("Generate Collisions", &mesh.generateCollisions))
        {
            m_dirty = true;
        }

        if (ImGui::DragFloat("Scale Factor", &mesh.scaleFactor, 0.01f, 0.001f, 100.0f, "%.3f"))
        {
            m_dirty = true;
        }
    }

    if (mesh.extractMaterials && !mesh.extractTextures)
    {
        mesh.extractTextures = true;
        m_dirty = true;
    }
}

} // namespace Genesis::Editor
