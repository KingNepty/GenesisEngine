/// @file MaterialEditorPanel.cpp
/// @brief Implementation of Material Editor panel.

#include <Genesis/Editor/Panels/MaterialEditorPanel.h>

#include <Genesis/Editor/ImGuiPanelHelpers.h>
#include <Genesis/Editor/EditorState.h>
#include <Genesis/Editor/UndoRedo.h>
#include <Genesis/Editor/MaterialFile.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/Scene/MeshComponent.h>
#include <Genesis/Scene/MaterialComponent.h>

#include <Genesis/Asset/AssetDatabase.h>
#include <Genesis/Core/Log/Log.h>
#include <Genesis/Platform/FileSystem.h>

#include <imgui.h>

#include <algorithm>
#include <cstring>
#include <cstdio>
#include <string>

namespace Genesis::Editor
{

namespace
{
const char* kMaterialTypeNames[] = { "Lit", "Unlit", "Translucent" };
const char* kAlphaTypeNames[] = { "Opaque", "Masked", "Transparent" };
const char* kUVTypeNames[] = { "Repeat", "Wrap" };
const char* kWindDistributionTypeNames[] = { "Vertex Color (R)", "Uniform", "Gradient", "Random" };
static constexpr auto kLogCategory = Core::Log::Category::Editor;
static constexpr f32 kRefractionIorMin = 1.0f;
static constexpr f32 kRefractionIorMax = 2.5f;
static constexpr f32 kRefractionThicknessMin = 0.0f;
static constexpr f32 kRefractionThicknessMax = 0.5f;

[[nodiscard]] f32 DecodeRefractionIor(f32 encodedSpecular)
{
    const f32 t = std::clamp(encodedSpecular, 0.0f, 1.0f);
    return kRefractionIorMin + (kRefractionIorMax - kRefractionIorMin) * t;
}

[[nodiscard]] f32 EncodeRefractionIor(f32 ior)
{
    const f32 clamped = std::clamp(ior, kRefractionIorMin, kRefractionIorMax);
    const f32 range = kRefractionIorMax - kRefractionIorMin;
    return range > 1e-6f ? (clamped - kRefractionIorMin) / range : 0.0f;
}

[[nodiscard]] f32 DecodeRefractionThickness(f32 encodedRoughness)
{
    const f32 t = std::clamp(1.0f - encodedRoughness, 0.0f, 1.0f);
    return kRefractionThicknessMin + (kRefractionThicknessMax - kRefractionThicknessMin) * t;
}

[[nodiscard]] f32 EncodeRefractionThickness(f32 thickness)
{
    const f32 clamped = std::clamp(thickness, kRefractionThicknessMin, kRefractionThicknessMax);
    const f32 range = kRefractionThicknessMax - kRefractionThicknessMin;
    const f32 t = range > 1e-6f ? (clamped - kRefractionThicknessMin) / range : 0.0f;
    return 1.0f - t;
}

[[nodiscard]] const char* GetFileNameFromPath(const char* path)
{
    if (path == nullptr)
    {
        return nullptr;
    }

    const char* lastSlash = std::strrchr(path, '/');
    const char* lastBackslash = std::strrchr(path, '\\');
    const char* lastSeparator = lastSlash;
    if (lastSeparator == nullptr || (lastBackslash != nullptr && lastBackslash > lastSeparator))
    {
        lastSeparator = lastBackslash;
    }

    return (lastSeparator != nullptr) ? (lastSeparator + 1) : path;
}

[[nodiscard]] bool ResolveAssetDisplayName(const Asset::AssetDatabase* assetDatabase,
                                           Asset::AssetID id,
                                           char* outName,
                                           usize outNameSize)
{
    if (outName == nullptr || outNameSize == 0)
    {
        return false;
    }

    outName[0] = '\0';
    if (assetDatabase == nullptr || !id.IsValid())
    {
        return false;
    }

    const Asset::AssetDescriptor* descriptor = assetDatabase->FindByID(id);
    if (descriptor == nullptr)
    {
        return false;
    }

    const char* fileName = GetFileNameFromPath(descriptor->sourcePath);
    if (fileName == nullptr || fileName[0] == '\0')
    {
        return false;
    }

    std::snprintf(outName, outNameSize, "%s", fileName);
    return true;
}

[[nodiscard]] bool DrawTextureAssetPicker(const char* buttonLabel,
                                          const char* popupId,
                                          const Asset::AssetDatabase* assetDatabase,
                                          Asset::AssetID& ioTextureAssetId)
{
    if (ImGui::Button(buttonLabel))
    {
        ImGui::OpenPopup(popupId);
    }

    bool changed = false;
    if (!ImGui::BeginPopupModal(popupId, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        return false;
    }

    const Asset::AssetDescriptor* descriptors[2048] = {};
    u32 count = 0;
    if (assetDatabase != nullptr)
    {
        count = assetDatabase->GetDescriptorsInDirectory(StringView("ProjectAssets"), descriptors, 2048);
    }

    ImGui::BeginChild("TexturePickerList", ImVec2(520.0f, 300.0f), true);
    for (u32 i = 0; i < count; ++i)
    {
        const Asset::AssetDescriptor* desc = descriptors[i];
        if (desc == nullptr || desc->assetType != Asset::GenaAssetType::Texture)
        {
            continue;
        }

        const bool selected = ioTextureAssetId.high == desc->assetId.high
                           && ioTextureAssetId.low == desc->assetId.low;
        if (ImGui::Selectable(desc->sourcePath, selected))
        {
            ioTextureAssetId = desc->assetId;
            changed = true;
            ImGui::CloseCurrentPopup();
        }
    }
    ImGui::EndChild();

    if (ImGui::Button("Close"))
    {
        ImGui::CloseCurrentPopup();
    }

    ImGui::EndPopup();
    return changed;
}

[[nodiscard]] bool IsAbsolutePath(const char* path)
{
    if (path == nullptr || path[0] == '\0')
    {
        return false;
    }

    if (path[0] == '/' || path[0] == '\\')
    {
        return true;
    }

    return (((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) &&
            path[1] == ':');
}

void NormalizePathForCompare(std::string& path)
{
    for (char& c : path)
    {
        if (c == '\\')
        {
            c = '/';
        }
#if defined(_WIN32)
        if (c >= 'A' && c <= 'Z')
        {
            c = static_cast<char>(c + 32);
        }
#endif
    }
}

[[nodiscard]] Asset::AssetID ResolveMaterialAssetIdFromPath(const Asset::AssetDatabase* assetDatabase,
                                                            const char* projectRoot,
                                                            const char* absoluteMaterialPath)
{
    if (assetDatabase == nullptr || projectRoot == nullptr || absoluteMaterialPath == nullptr)
    {
        return Asset::AssetID::Invalid();
    }

    std::string targetPath(absoluteMaterialPath);
    NormalizePathForCompare(targetPath);

    const Asset::AssetDescriptor* descriptors[4096] = {};
    const u32 count = assetDatabase->GetDescriptorsInDirectory(StringView("ProjectAssets"), descriptors, 4096);
    for (u32 i = 0; i < count; ++i)
    {
        const Asset::AssetDescriptor* desc = descriptors[i];
        if (desc == nullptr || desc->assetType != Asset::GenaAssetType::Material)
        {
            continue;
        }

        std::string candidatePath;
        if (IsAbsolutePath(desc->sourcePath))
        {
            candidatePath = desc->sourcePath;
        }
        else
        {
            candidatePath = projectRoot;
            if (!candidatePath.empty() && candidatePath.back() != '/' && candidatePath.back() != '\\')
            {
                candidatePath.push_back('/');
            }
            candidatePath += desc->sourcePath;
        }

        NormalizePathForCompare(candidatePath);
        if (candidatePath == targetPath)
        {
            return desc->assetId;
        }
    }

    return Asset::AssetID::Invalid();
}

void DrawMaterialFields(Scene::MaterialComponent& material,
                        const Asset::AssetDatabase* assetDatabase)
{
    auto drawTextureMapsSubpanel = [&material, assetDatabase]()
    {
        if (!BeginInspectorSection({"MaterialTextureMaps", "Texture Maps", nullptr, nullptr, true}))
        {
            return;
        }
        char albedoLabel[256] = {};
        if (!ResolveAssetDisplayName(assetDatabase, material.albedoTextureAssetId, albedoLabel, sizeof(albedoLabel)))
        {
            std::snprintf(albedoLabel, sizeof(albedoLabel), "Select Albedo Texture");
        }
        ImGui::TextDisabled("Albedo");
        ImGui::Button(albedoLabel, ImVec2(ImGui::GetContentRegionAvail().x, 30.0f));
        if (DrawTextureAssetPicker("Browse Albedo...", "PickAlbedoTextureAssetPopup", assetDatabase, material.albedoTextureAssetId))
        {
        }
        ImGui::SameLine();
        if (ImGui::Button("Clear##AlbedoTexture"))
        {
            material.albedoTextureAssetId = Asset::AssetID::Invalid();
        }

        char normalLabel[256] = {};
        if (!ResolveAssetDisplayName(assetDatabase, material.normalTextureAssetId, normalLabel, sizeof(normalLabel)))
        {
            std::snprintf(normalLabel, sizeof(normalLabel), "Select Normal Texture");
        }
        ImGui::TextDisabled("Normal Map");
        ImGui::Button(normalLabel, ImVec2(ImGui::GetContentRegionAvail().x, 30.0f));
        if (DrawTextureAssetPicker("Browse Normal...", "PickNormalTextureAssetPopup", assetDatabase, material.normalTextureAssetId))
        {
        }
        ImGui::SameLine();
        if (ImGui::Button("Clear##NormalTexture"))
        {
            material.normalTextureAssetId = Asset::AssetID::Invalid();
        }

        char emissiveLabel[256] = {};
        if (!ResolveAssetDisplayName(assetDatabase, material.emissiveTextureAssetId, emissiveLabel, sizeof(emissiveLabel)))
        {
            std::snprintf(emissiveLabel, sizeof(emissiveLabel), "Select Emissive Texture");
        }
        ImGui::TextDisabled("Emissive Map");
        ImGui::Button(emissiveLabel, ImVec2(ImGui::GetContentRegionAvail().x, 30.0f));
        if (DrawTextureAssetPicker("Browse Emissive...", "PickEmissiveTextureAssetPopup", assetDatabase, material.emissiveTextureAssetId))
        {
        }
        ImGui::SameLine();
        if (ImGui::Button("Clear##EmissiveTexture"))
        {
            material.emissiveTextureAssetId = Asset::AssetID::Invalid();
        }

        ImGui::DragFloat("Normal Intensity", &material.normalMapIntensity, 0.01f, 0.0f, 4.0f);
        EndInspectorSection();
    };

    auto drawSettingsSubpanel = [&material]()
    {
        if (BeginInspectorSection({"MaterialUVSettings", "UV Settings", nullptr, nullptr, true}))
        {
            i32 uvType = static_cast<i32>(material.uvType);
            if (BeginPropertyGrid("MaterialUVGrid"))
            {
                if (DrawPropertyCombo("UV Type", &uvType, kUVTypeNames, 2))
                {
                    material.uvType = static_cast<Scene::UVType>(uvType);
                }

                DrawPropertyDragFloat2("Tiling", &material.uvTiling.x, 0.01f, -64.0f, 64.0f, "%.3f");
                DrawPropertyDragFloat2("Offset", &material.uvOffset.x, 0.01f, -64.0f, 64.0f, "%.3f");
                DrawPropertyDragFloat2("Scroll Speed", &material.uvScrollSpeed.x, 0.001f, -16.0f, 16.0f, "%.4f");
                DrawPropertyDragFloat("Rotation Speed", &material.uvRotationSpeed, 0.001f, -16.0f, 16.0f, "%.4f");
                EndPropertyGrid();
            }

            EndInspectorSection();
        }

        if (BeginInspectorSection({"MaterialSurface", "Surface", nullptr, nullptr, true}))
        {
            i32 materialType = static_cast<i32>(material.materialType);
            if (BeginPropertyGrid("MaterialSurfaceGrid"))
            {
                if (DrawPropertyCombo("Type", &materialType, kMaterialTypeNames, 3))
                {
                    material.materialType = static_cast<Scene::MaterialType>(materialType);
                }

                const bool isTranslucent = material.materialType == Scene::MaterialType::Translucent;
                if (isTranslucent)
                {
                    f32 refractionIor = DecodeRefractionIor(material.specular);
                    if (DrawPropertyDragFloat("Refraction IOR", &refractionIor, 0.01f, kRefractionIorMin, kRefractionIorMax, "%.3f"))
                    {
                        material.specular = EncodeRefractionIor(refractionIor);
                    }

                    f32 refractionThickness = DecodeRefractionThickness(material.roughness);
                    if (DrawPropertyDragFloat("Refraction Thickness", &refractionThickness, 0.005f, kRefractionThicknessMin, kRefractionThicknessMax, "%.3f"))
                    {
                        material.roughness = EncodeRefractionThickness(refractionThickness);
                    }
                }
                else
                {
                    DrawPropertySliderFloat("Roughness", &material.roughness, 0.0f, 1.0f, "%.3f");
                    DrawPropertySliderFloat("Specular", &material.specular, 0.0f, 1.0f, "%.3f");
                    DrawPropertySliderFloat("Metallic", &material.metallic, 0.0f, 1.0f, "%.3f");
                }

                DrawPropertyCheckbox("Two Sided", &material.twoSided);

                i32 alphaType = static_cast<i32>(material.alphaType);
                if (DrawPropertyCombo("Alpha Type", &alphaType, kAlphaTypeNames, 3))
                {
                    material.alphaType = static_cast<Scene::AlphaType>(alphaType);
                }

                if (material.alphaType == Scene::AlphaType::Masked)
                {
                    DrawPropertySliderFloat("Alpha Cutoff", &material.alphaCutoff, 0.0f, 1.0f, "%.3f");
                }

                const bool useOpacity =
                    material.materialType == Scene::MaterialType::Translucent
                    || material.alphaType == Scene::AlphaType::Transparent;
                if (useOpacity)
                {
                    DrawPropertyColor3("Base Color", &material.baseColor.x);
                    DrawPropertySliderFloat("Opacity", &material.baseColor.w, 0.0f, 1.0f, "%.3f");
                }
                else
                {
                    DrawPropertyColor4("Base Color", &material.baseColor.x);
                }

                i32 textureIndex = static_cast<i32>(material.textureIndex);
                if (DrawPropertyDragInt("Texture Index", &textureIndex, 1.0f, 0, 1000000))
                {
                    if (textureIndex < 0)
                    {
                        textureIndex = 0;
                    }
                    material.textureIndex = static_cast<u32>(textureIndex);
                }
                EndPropertyGrid();
            }

            if (material.materialType == Scene::MaterialType::Translucent)
            {
                DrawSectionDescription("Translucent refraction uses IOR/Thickness controls above.");
            }
            EndInspectorSection();
        }

        if (BeginInspectorSection({"MaterialEmissive", "Emissive", nullptr, nullptr, true}))
        {
            if (BeginPropertyGrid("MaterialEmissiveGrid"))
            {
                DrawPropertyColor3("Emissive Color", &material.emissiveColor.x);
                DrawPropertyDragFloat("Emissive Intensity", &material.emissiveIntensity, 0.01f, 0.0f, 100.0f, "%.3f");
                EndPropertyGrid();
            }
            EndInspectorSection();
        }

        if (BeginInspectorSection({"MaterialWind", "Wind", nullptr, nullptr, true, &material.windEnabled}))
        {
            if (BeginPropertyGrid("MaterialWindGrid"))
            {
                i32 windDistributionType = static_cast<i32>(material.windDistributionType);
                if (DrawPropertyCombo("Distribution", &windDistributionType, kWindDistributionTypeNames, 4))
                {
                    material.windDistributionType = static_cast<Scene::WindDistributionType>(windDistributionType);
                }
                DrawPropertySliderFloat("Amplitude", &material.windAmplitude, 0.0f, 2.0f, "%.3f");
                DrawPropertySliderFloat("Frequency", &material.windFrequency, 0.0f, 8.0f, "%.3f");
                DrawPropertySliderFloat("Stiffness", &material.windStiffness, 0.0f, 1.0f, "%.3f");
                DrawPropertySliderFloat("Gust Strength", &material.windGustStrength, 0.0f, 2.0f, "%.3f");
                EndPropertyGrid();
            }
            EndInspectorSection();
        }

        if (BeginInspectorSection({"MaterialFoliageShading", "Foliage Shading", nullptr, nullptr, true}))
        {
            if (BeginPropertyGrid("MaterialFoliageShadingGrid"))
            {
                DrawPropertySliderFloat("Albedo Texture Influence", &material.foliageAlbedoInfluence, 0.0f, 1.0f, "%.3f");

                DrawPropertyCheckbox("Enable Gradient", &material.foliageGradientEnabled);
                if (material.foliageGradientEnabled)
                {
                    DrawPropertyColor3("Root Color", &material.foliageRootColor.x);
                    DrawPropertyColor3("Tip Color", &material.foliageTipColor.x);
                    DrawPropertySliderFloat("Gradient Strength", &material.foliageGradientStrength, 0.0f, 1.0f, "%.3f");
                }
                EndPropertyGrid();
            }
            DrawSectionDescription("Albedo texture influence affects foliage RGB only; alpha remains available for masking.");
            EndInspectorSection();
        }
    };

    if (!ImGui::BeginTabBar("MaterialEditorSubPanels"))
    {
        return;
    }

    if (ImGui::BeginTabItem("Texture Maps"))
    {
        drawTextureMapsSubpanel();
        ImGui::EndTabItem();
    }

    if (ImGui::BeginTabItem("Settings"))
    {
        drawSettingsSubpanel();
        ImGui::EndTabItem();
    }

    if (ImGui::BeginTabItem("Custom"))
    {
        ImGui::TextDisabled("Reserved for custom material workflows.");
        ImGui::TextWrapped("Future custom materials (for example, blending/lerp between two textures) will be exposed in this subpanel.");
        ImGui::SeparatorText("Coming Soon");
        ImGui::BulletText("Custom shader/material variants");
        ImGui::BulletText("Per-material custom parameter blocks");
        ImGui::BulletText("Specialized texture blending controls");
        ImGui::EndTabItem();
    }

    ImGui::EndTabBar();
}

} // anonymous namespace

bool MaterialEditorPanel::OpenMaterialAssetFromPath(const char* assetPath,
                                                    const char* projectRoot)
{
    m_hasStandaloneMaterial = false;
    m_standaloneMaterialPath[0] = '\0';
    m_standaloneMaterialAssetId = Asset::AssetID::Invalid();

    if (assetPath == nullptr || assetPath[0] == '\0')
    {
        return false;
    }

    char resolvedPath[1024] = {};
    if (IsAbsolutePath(assetPath))
    {
        std::snprintf(resolvedPath, sizeof(resolvedPath), "%s", assetPath);
    }
    else if (projectRoot != nullptr && projectRoot[0] != '\0')
    {
        std::snprintf(resolvedPath, sizeof(resolvedPath), "%s/%s", projectRoot, assetPath);
    }
    else
    {
        return false;
    }

    if (!Platform::FileExists(StringView(resolvedPath)))
    {
        return false;
    }

    Scene::MaterialComponent loaded = {};
    if (!LoadMaterialFromGmat(resolvedPath, loaded))
    {
        return false;
    }

    m_standaloneMaterial = loaded;
    std::snprintf(m_standaloneMaterialPath, sizeof(m_standaloneMaterialPath), "%s", resolvedPath);
    m_hasStandaloneMaterial = true;
    return true;
}

void MaterialEditorPanel::UseSelectedEntityMaterial()
{
    m_hasStandaloneMaterial = false;
    m_standaloneMaterialPath[0] = '\0';
    m_standaloneMaterialAssetId = Asset::AssetID::Invalid();
}

bool MaterialEditorPanel::TryGetLiveOverrideForAsset(Asset::AssetID materialAssetId,
                                                     Scene::MaterialComponent& outMaterial) const
{
    if (!m_hasStandaloneMaterial || !materialAssetId.IsValid() || !m_standaloneMaterialAssetId.IsValid())
    {
        return false;
    }

    if (m_standaloneMaterialAssetId.high != materialAssetId.high
        || m_standaloneMaterialAssetId.low != materialAssetId.low)
    {
        return false;
    }

    outMaterial = m_standaloneMaterial;
    return true;
}

bool MaterialEditorPanel::ConsumeSavedMaterialUpdate(Asset::AssetID& outMaterialAssetId,
                                                     Scene::MaterialComponent& outMaterial)
{
    if (!m_hasPendingSavedMaterialUpdate || !m_pendingSavedMaterialAssetId.IsValid())
    {
        return false;
    }

    outMaterialAssetId = m_pendingSavedMaterialAssetId;
    outMaterial = m_pendingSavedMaterial;
    m_hasPendingSavedMaterialUpdate = false;
    m_pendingSavedMaterialAssetId = Asset::AssetID::Invalid();
    return true;
}

bool MaterialEditorPanel::Draw(PanelDrawContext& ctx, bool* pOpen)
{
    if (!ImGui::Begin("Material Editor", pOpen))
    {
        ImGui::End();
        return false;
    }

    ECS::Registry& registry = *ctx.registry;
    UndoRedoSystem& undoRedo = ctx.undoRedo;
    const Asset::AssetDatabase* assetDatabase = ctx.assetDatabase;
    const char* projectRoot = ctx.projectRoot;
    EditorState& state = ctx.editorState;

    if (m_hasStandaloneMaterial)
    {
        if (assetDatabase != nullptr && projectRoot != nullptr && projectRoot[0] != '\0')
        {
            static_cast<void>(ResolveMaterialTextureAssetsFromGmat(
                m_standaloneMaterialPath,
                assetDatabase,
                projectRoot,
                m_standaloneMaterial));

            m_standaloneMaterialAssetId = ResolveMaterialAssetIdFromPath(
                assetDatabase,
                projectRoot,
                m_standaloneMaterialPath);
        }

        ImGui::TextDisabled("Editing .gmat from Asset Browser");
        ImGui::TextWrapped("%s", m_standaloneMaterialPath);
        ImGui::Separator();

        DrawMaterialFields(m_standaloneMaterial, assetDatabase);

        if (ImGui::Button("Save .gmat"))
        {
            if (SaveMaterialToGmat(m_standaloneMaterialPath, m_standaloneMaterial))
            {
                GEN_LOG_INFO(kLogCategory, "[MaterialEditor] Saved material file: %s", m_standaloneMaterialPath);
                if (m_standaloneMaterialAssetId.IsValid())
                {
                    m_pendingSavedMaterialAssetId = m_standaloneMaterialAssetId;
                    m_pendingSavedMaterial = m_standaloneMaterial;
                    m_hasPendingSavedMaterialUpdate = true;
                }
            }
            else
            {
                GEN_LOG_WARN(kLogCategory, "[MaterialEditor] Failed to save material file: %s", m_standaloneMaterialPath);
            }
        }

        ImGui::SameLine();
        if (ImGui::Button("Use Selected Entity Material"))
        {
            m_hasStandaloneMaterial = false;
            m_standaloneMaterialPath[0] = '\0';
        }

        ImGui::End();
        return false;
    }

    if (!state.HasSelection() || !registry.IsAlive(state.selectedEntity))
    {
        ImGui::TextDisabled("No entity selected");
        ImGui::End();
        return false;
    }

    ECS::Entity entity = state.selectedEntity;
    Scene::MaterialComponent* material = registry.TryGetComponent<Scene::MaterialComponent>(entity);

    if (material == nullptr)
    {
        ImGui::TextDisabled("Selected entity has no Material component");
        if (ImGui::Button("Add Material Component"))
        {
            auto* cmd = new AddMaterialComponentCommand();
            cmd->registry = &registry;
            cmd->entity = entity;
            undoRedo.Execute(cmd);
        }

        ImGui::End();
        return false;
    }

    DrawMaterialFields(*material, assetDatabase);

    char materialPath[1024] = {};
    bool hasLinkedMaterialAsset = false;
    if (const auto* mesh = registry.TryGetComponent<Scene::MeshComponent>(entity))
    {
        hasLinkedMaterialAsset = ResolveMaterialSourcePath(
            assetDatabase,
            projectRoot,
            mesh->materialAssetId,
            materialPath,
            sizeof(materialPath));
    }

    if (hasLinkedMaterialAsset)
    {
        if (ImGui::Button("Save .gmat"))
        {
            if (SaveMaterialToGmat(materialPath, *material))
            {
                GEN_LOG_INFO(kLogCategory, "[MaterialEditor] Saved material file: %s", materialPath);
                if (const auto* mesh = registry.TryGetComponent<Scene::MeshComponent>(entity))
                {
                    if (mesh->materialAssetId.IsValid())
                    {
                        m_pendingSavedMaterialAssetId = mesh->materialAssetId;
                        m_pendingSavedMaterial = *material;
                        m_hasPendingSavedMaterialUpdate = true;
                    }
                }
            }
            else
            {
                GEN_LOG_WARN(kLogCategory, "[MaterialEditor] Failed to save material file: %s", materialPath);
            }
        }
    }
    else
    {
        ImGui::TextDisabled("Assign a .gmat material in Mesh component to enable Save.");
    }

    ImGui::Spacing();
    if (ImGui::Button("Remove Material Component"))
    {
        auto* cmd = new RemoveMaterialComponentCommand();
        cmd->registry = &registry;
        cmd->entity = entity;
        undoRedo.Execute(cmd);
    }

    ImGui::End();
    return false;
}

} // namespace Genesis::Editor
