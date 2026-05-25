/// @file InspectorPanel.cpp
/// @brief Component inspector panel -- edit transforms, materials, lights, etc.

#include <Genesis/Editor/Panels/InspectorPanel.h>
#include <Genesis/Editor/Panels/MaterialEditorPanel.h>
#include <Genesis/Editor/ImGuiPanelHelpers.h>
#include <Genesis/Editor/AssetDragDropPayload.h>
#include <Genesis/Editor/FontAwesomeIcons.h>
#include <Genesis/Editor/EntityNaming.h>
#include <Genesis/Editor/EditorState.h>
#include <Genesis/Editor/UndoRedo.h>
#include <Genesis/Asset/AssetDatabase.h>
#include <Genesis/Asset/AssetDescriptor.h>
#include <Genesis/Asset/GenaReader.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/Scene/TransformSystem.h>
#include <Genesis/Scene/MeshComponent.h>
#include <Genesis/Scene/SkeletalAnimationComponent.h>
#include <Genesis/Scene/LightComponent.h>
#include <Genesis/Scene/ParticleSystemComponent.h>
#include <Genesis/Scene/CameraComponent.h>
#include <Genesis/Scene/MaterialComponent.h>
#include <Genesis/Scene/AnimatorSource.h>
#include <Genesis/Scene/MaterialSource.h>
#include <Genesis/Scene/NameComponent.h>
#include <Genesis/Scene/ActiveComponent.h>
#include <Genesis/Scene/VisualScriptComponent.h>
#include <Genesis/Scene/FlowScriptGraph.h>
#include <Genesis/Scene/FlowScriptGraphIO.h>
#include <Genesis/Gameplay/GameplayComponents.h>
#include <Genesis/Runtime/LuaScriptSystem.h>
#include <Genesis/Physics/PhysicsComponents.h>
#include <Genesis/Platform/FileSystem.h>
#include <Genesis/Core/Math/Vec3.h>
#include <Genesis/Core/Math/Quat.h>
#include <Genesis/Core/Log/Log.h>
#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <array>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <commdlg.h>
#undef CreateDirectory
#undef DeleteFile
#undef CopyFile
#endif

namespace Genesis::Editor
{

// ── Helpers ─────────────────────────────────────────────────────────────────

static void LogBoneMatrix(const Mat4x4& matrix)
{
    GEN_LOG_INFO(
        Core::Log::Category::Editor,
        "[AnimationDebug] First final bone matrix: [(%.4f %.4f %.4f %.4f) (%.4f %.4f %.4f %.4f) (%.4f %.4f %.4f %.4f) (%.4f %.4f %.4f %.4f)]",
        matrix(0, 0), matrix(0, 1), matrix(0, 2), matrix(0, 3),
        matrix(1, 0), matrix(1, 1), matrix(1, 2), matrix(1, 3),
        matrix(2, 0), matrix(2, 1), matrix(2, 2), matrix(2, 3),
        matrix(3, 0), matrix(3, 1), matrix(3, 2), matrix(3, 3));
}

static void RestoreEntityBindPose(ECS::Registry& registry, ECS::Entity entity)
{
    Scene::SkeletalMeshComponent* skeletalMesh = registry.TryGetComponent<Scene::SkeletalMeshComponent>(entity);
    if (skeletalMesh == nullptr || skeletalMesh->skeleton == nullptr)
    {
        return;
    }

    if (!registry.HasComponent<Scene::SkeletalPoseComponent>(entity))
    {
        registry.AddComponent<Scene::SkeletalPoseComponent>(entity);
    }

    Scene::SkeletalPoseComponent* skeletalPose = registry.TryGetComponent<Scene::SkeletalPoseComponent>(entity);
    if (skeletalPose == nullptr)
    {
        return;
    }

    const Scene::Skeleton& skeleton = *skeletalMesh->skeleton;
    const u32 boneCount = skeleton.BoneCount();
    if (boneCount == 0)
    {
        skeletalPose->poseValid = false;
        skeletalPose->localPose.clear();
        skeletalPose->globalPose.clear();
        skeletalPose->finalBoneMatrices.clear();
        return;
    }

    skeletalPose->localPose.resize(boneCount, Mat4x4::Identity());
    skeletalPose->globalPose.resize(boneCount, Mat4x4::Identity());
    skeletalPose->finalBoneMatrices.resize(boneCount, Mat4x4::Identity());

    for (u32 boneIndex = 0; boneIndex < boneCount; ++boneIndex)
    {
        const Scene::SkeletonBone& bone = skeleton.bones[static_cast<usize>(boneIndex)];
        skeletalPose->localPose[static_cast<usize>(boneIndex)] = bone.bindLocalTransform.ToMatrix();
    }

    for (u32 boneIndex = 0; boneIndex < boneCount; ++boneIndex)
    {
        const Scene::SkeletonBone& bone = skeleton.bones[static_cast<usize>(boneIndex)];
        if (bone.parentIndex >= 0 && static_cast<u32>(bone.parentIndex) < boneCount)
        {
            skeletalPose->globalPose[static_cast<usize>(boneIndex)] = Mat4x4(
                skeletalPose->globalPose[static_cast<usize>(bone.parentIndex)]
                * skeletalPose->localPose[static_cast<usize>(boneIndex)]);
        }
        else
        {
            skeletalPose->globalPose[static_cast<usize>(boneIndex)] = skeletalPose->localPose[static_cast<usize>(boneIndex)];
        }

        skeletalPose->finalBoneMatrices[static_cast<usize>(boneIndex)] = Mat4x4(
            skeletalPose->globalPose[static_cast<usize>(boneIndex)] * bone.inverseBindPose);
    }

    skeletalPose->poseValid = true;
}

static const char* kGeometryNames[] =
{
    "Cube", "Plane", "Sphere", "Cylinder", "Cone", "Grid", "Capsule"
};
static constexpr u32 kGeometryCount = static_cast<u32>(sizeof(kGeometryNames) / sizeof(kGeometryNames[0]));

struct LayerUiEntry
{
    u32 bit = Physics::Layer_Default;
    const char* name = "Default";
};

static constexpr std::array<LayerUiEntry, 5> kLayerUiEntries = {{
    { Physics::Layer_Default, "Default" },
    { Physics::Layer_World, "World" },
    { Physics::Layer_Character, "Character" },
    { Physics::Layer_Dynamic, "Dynamic" },
    { Physics::Layer_Trigger, "Trigger" },
}};

[[nodiscard]] i32 FindLayerUiIndex(u32 layer)
{
    const u32 normalized = Physics::NormalizeLayerBit(layer);
    for (i32 i = 0; i < static_cast<i32>(kLayerUiEntries.size()); ++i)
    {
        if (kLayerUiEntries[static_cast<usize>(i)].bit == normalized)
        {
            return i;
        }
    }

    return 0;
}

struct ImportedMaterialSlot
{
    u32 slotIndex = 0;
    std::string fileName;
    std::string absolutePath;
    std::string relativePath;
    Asset::AssetID assetId{};
    std::filesystem::file_time_type lastWriteTime{};
};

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

    const Asset::AssetDescriptor* desc = assetDatabase->FindByID(id);
    if (desc == nullptr)
    {
        return false;
    }

    const char* fileName = GetFileNameFromPath(desc->sourcePath);
    if (fileName == nullptr || fileName[0] == '\0')
    {
        return false;
    }

    std::snprintf(outName, outNameSize, "%s", fileName);
    return true;
}

[[nodiscard]] bool AcceptsPayloadType(const Asset::AssetDatabase* assetDatabase,
                                      const AssetDragDropPayload& payload,
                                      Asset::GenaAssetType expected)
{
    if (!payload.assetId.IsValid())
    {
        return false;
    }

    if (payload.assetType == expected)
    {
        return true;
    }

    if (assetDatabase != nullptr)
    {
        if (const Asset::AssetDescriptor* desc = assetDatabase->FindByID(payload.assetId))
        {
            return desc->assetType == expected;
        }
    }

    return false;
}

[[nodiscard]] bool EqualsIgnoreCaseAscii(const char* a, const char* b)
{
    if (a == nullptr || b == nullptr)
    {
        return false;
    }

    while (*a != '\0' && *b != '\0')
    {
        char ca = *a;
        char cb = *b;
        if (ca >= 'A' && ca <= 'Z') { ca = static_cast<char>(ca + 32); }
        if (cb >= 'A' && cb <= 'Z') { cb = static_cast<char>(cb + 32); }
        if (ca != cb)
        {
            return false;
        }
        ++a;
        ++b;
    }

    return (*a == '\0' && *b == '\0');
}

[[nodiscard]] bool ContainsIgnoreCaseAscii(const char* text, const char* needle)
{
    if (text == nullptr || needle == nullptr)
    {
        return false;
    }

    const usize textLen = std::strlen(text);
    const usize needleLen = std::strlen(needle);
    if (needleLen == 0)
    {
        return true;
    }
    if (needleLen > textLen)
    {
        return false;
    }

    for (usize i = 0; i <= textLen - needleLen; ++i)
    {
        bool match = true;
        for (usize j = 0; j < needleLen; ++j)
        {
            char a = text[i + j];
            char b = needle[j];
            if (a >= 'A' && a <= 'Z') { a = static_cast<char>(a + 32); }
            if (b >= 'A' && b <= 'Z') { b = static_cast<char>(b + 32); }
            if (a != b)
            {
                match = false;
                break;
            }
        }
        if (match)
        {
            return true;
        }
    }

    return false;
}

[[nodiscard]] bool AssetIdEquals(Asset::AssetID a, Asset::AssetID b)
{
    return a.high == b.high && a.low == b.low;
}

struct RegisteredGameplayTagOption
{
    u32 id = 0;
    const std::string* name = nullptr;
};

[[nodiscard]] std::vector<RegisteredGameplayTagOption> BuildRegisteredGameplayTagOptions()
{
    const auto& idToName = Gameplay::GameplayTagRegistry::Get().GetIdToNameMap();

    std::vector<RegisteredGameplayTagOption> options;
    options.reserve(idToName.size());
    for (const auto& [id, name] : idToName)
    {
        options.push_back(RegisteredGameplayTagOption{id, &name});
    }

    std::sort(options.begin(), options.end(), [](const RegisteredGameplayTagOption& a,
                                                 const RegisteredGameplayTagOption& b)
    {
        if (a.name == nullptr || b.name == nullptr)
        {
            return a.id < b.id;
        }
        return *a.name < *b.name;
    });

    return options;
}

[[nodiscard]] bool DrawGameplayTagSelector(const char* label, Gameplay::GameplayTag& ioTag)
{
    const Gameplay::GameplayTagRegistry& registry = Gameplay::GameplayTagRegistry::Get();
    const char* preview = ioTag.IsValid()
        ? registry.ToString(ioTag).c_str()
        : "<None>";

    bool changed = false;
    if (ImGui::BeginCombo(label, preview))
    {
        const bool isNoneSelected = !ioTag.IsValid();
        if (ImGui::Selectable("<None>", isNoneSelected))
        {
            ioTag = Gameplay::GameplayTag{};
            changed = true;
        }
        if (isNoneSelected)
        {
            ImGui::SetItemDefaultFocus();
        }

        const std::vector<RegisteredGameplayTagOption> options = BuildRegisteredGameplayTagOptions();
        for (const RegisteredGameplayTagOption& option : options)
        {
            if (option.name == nullptr)
            {
                continue;
            }

            const bool selected = (ioTag.id == option.id);
            if (ImGui::Selectable(option.name->c_str(), selected))
            {
                ioTag = Gameplay::GameplayTag{option.id};
                changed = true;
            }
            if (selected)
            {
                ImGui::SetItemDefaultFocus();
            }
        }

        ImGui::EndCombo();
    }

    return changed;
}

struct EntityActiveBinding
{
    bool supported = false;
    bool active = true;
};

[[nodiscard]] EntityActiveBinding ResolveEntityActiveBinding(ECS::Entity entity, ECS::Registry& registry)
{
    EntityActiveBinding out{};

    out.supported = registry.IsAlive(entity);
    out.active = true;
    if (const auto* active = registry.TryGetComponent<Scene::ActiveComponent>(entity))
    {
        out.active = active->active;
    }

    return out;
}

void ApplyEntityActiveBinding(ECS::Entity entity, ECS::Registry& registry, bool active)
{
    if (auto* activeComponent = registry.TryGetComponent<Scene::ActiveComponent>(entity))
    {
        activeComponent->active = active;
        return;
    }

    if (!active)
    {
        Scene::ActiveComponent component{};
        component.active = false;
        registry.AddComponent<Scene::ActiveComponent>(entity, component);
    }
}

[[nodiscard]] bool DrawColliderLayerControls(Physics::ColliderComponent& collider)
{
    bool changed = false;

    const u32 normalizedLayer = Physics::NormalizeLayerBit(collider.layers.layer);
    if (normalizedLayer != collider.layers.layer)
    {
        collider.layers.layer = normalizedLayer;
        changed = true;
    }

    const i32 selectedLayerIndex = FindLayerUiIndex(collider.layers.layer);
    const char* selectedLayerName = kLayerUiEntries[static_cast<usize>(selectedLayerIndex)].name;
    if (ImGui::BeginCombo("Layer", selectedLayerName))
    {
        for (i32 i = 0; i < static_cast<i32>(kLayerUiEntries.size()); ++i)
        {
            const LayerUiEntry& entry = kLayerUiEntries[static_cast<usize>(i)];
            const bool isSelected = (entry.bit == collider.layers.layer);
            if (ImGui::Selectable(entry.name, isSelected))
            {
                collider.layers.layer = entry.bit;
                changed = true;
            }
            if (isSelected)
            {
                ImGui::SetItemDefaultFocus();
            }
        }
        ImGui::EndCombo();
    }

    ImGui::TextUnformatted("Collision Mask");
    ImGui::Indent();
    for (usize i = 0; i < kLayerUiEntries.size(); ++i)
    {
        const LayerUiEntry& entry = kLayerUiEntries[i];
        bool enabled = (collider.layers.mask & entry.bit) != 0u;
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::Checkbox(entry.name, &enabled))
        {
            if (enabled)
            {
                collider.layers.mask |= entry.bit;
            }
            else
            {
                collider.layers.mask &= ~entry.bit;
            }
            changed = true;
        }
        ImGui::PopID();
    }
    ImGui::Unindent();

    return changed;
}

[[nodiscard]] bool DrawAssetPickerDialogButton(const char* buttonLabel,
                                               const char* popupId,
                                               const Asset::AssetDatabase* assetDatabase,
                                               Asset::GenaAssetType expectedType,
                                               Asset::AssetID& ioSelectedAssetId)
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

    static char meshFilter[128] = {};
    static char materialFilter[128] = {};
    static char animationFilter[128] = {};
    char* filter = materialFilter;
    if (expectedType == Asset::GenaAssetType::Mesh)
    {
        filter = meshFilter;
    }
    else if (expectedType == Asset::GenaAssetType::Animation)
    {
        filter = animationFilter;
    }

    ImGui::InputTextWithHint("##AssetFilter", "Filter assets...", filter, 128);
    ImGui::Separator();

    const Asset::AssetDescriptor* descriptors[2048] = {};
    u32 count = 0;
    if (assetDatabase != nullptr)
    {
        count = assetDatabase->GetDescriptorsInDirectory(StringView("ProjectAssets"), descriptors, 2048);
    }

    ImGui::BeginChild("AssetPickerList", ImVec2(520.0f, 300.0f), true);
    for (u32 i = 0; i < count; ++i)
    {
        const Asset::AssetDescriptor* desc = descriptors[i];
        if (desc == nullptr || desc->assetType != expectedType)
        {
            continue;
        }

        if (filter[0] != '\0' && !ContainsIgnoreCaseAscii(desc->sourcePath, filter))
        {
            continue;
        }

        const bool selected = AssetIdEquals(ioSelectedAssetId, desc->assetId);
        if (ImGui::Selectable(desc->sourcePath, selected))
        {
            ioSelectedAssetId = desc->assetId;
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

enum class ComponentSectionHeaderAction
{
    None,
    MoveUp,
    MoveDown,
    Remove,
};

struct ComponentSectionHeaderResult
{
    bool open = false;
    ComponentSectionHeaderAction action = ComponentSectionHeaderAction::None;
};

[[nodiscard]] ComponentSectionHeaderResult DrawComponentSectionHeaderUi(const char* label,
                                                                       bool canMoveUp,
                                                                       bool canMoveDown,
                                                                       bool canRemove)
{
    ComponentSectionHeaderResult result{};
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(9.0f, 6.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0.155f, 0.158f, 0.165f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0.205f, 0.210f, 0.220f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, ImVec4(0.235f, 0.245f, 0.260f, 1.0f));
    result.open = ImGui::CollapsingHeader(label,
                                          ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_AllowOverlap);
    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar(2);
    ImGui::SetItemAllowOverlap();

    const float buttonSize = ImGui::GetFrameHeight();
    const float rightEdge = ImGui::GetWindowContentRegionMax().x;
    ImGui::SameLine();
    ImGui::SetCursorPosX((std::max)(ImGui::GetCursorPosX(), rightEdge - buttonSize));
    if (ImGui::Button(ICON_FA_GEAR, ImVec2(buttonSize, buttonSize)))
    {
        ImGui::OpenPopup("ComponentSectionMenu");
    }

    if (ImGui::BeginPopup("ComponentSectionMenu"))
    {
        if (ImGui::MenuItem("Move Up", nullptr, false, canMoveUp))
        {
            result.action = ComponentSectionHeaderAction::MoveUp;
        }
        if (ImGui::MenuItem("Move Down", nullptr, false, canMoveDown))
        {
            result.action = ComponentSectionHeaderAction::MoveDown;
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Remove Component", nullptr, false, canRemove))
        {
            result.action = ComponentSectionHeaderAction::Remove;
        }
        ImGui::EndPopup();
    }

    return result;
}

[[nodiscard]] u64 BuildComponentOrderKey(ECS::Entity entity)
{
    return (static_cast<u64>(entity.generation) << 32) | static_cast<u64>(entity.index);
}

std::vector<InspectorPanel::ComponentSection>& InspectorPanel::GetOrCreateComponentOrder(ECS::Entity entity,
                                                                                         ECS::Registry& registry)
{
    std::vector<ComponentSection>& order = m_componentOrderByEntity[BuildComponentOrderKey(entity)];
    SyncComponentOrder(order, entity, registry);
    return order;
}

void InspectorPanel::SyncComponentOrder(std::vector<ComponentSection>& order,
                                        ECS::Entity entity,
                                        ECS::Registry& registry) const
{
    static const std::array<ComponentSection, 18> kDefaultOrder = {
        ComponentSection::Transform,
        ComponentSection::Mesh,
        ComponentSection::DirectionalLight,
        ComponentSection::PointLight,
        ComponentSection::SpotLight,
        ComponentSection::Skylight,
        ComponentSection::Skybox,
        ComponentSection::Camera,
        ComponentSection::Animator,
        ComponentSection::AnimationPlayer,
        ComponentSection::CharacterController,
        ComponentSection::OrbitCamera,
        ComponentSection::PhysicsBody,
        ComponentSection::Script,
        ComponentSection::Ability,
        ComponentSection::ParticleSystem,
        ComponentSection::Collider,
        ComponentSection::VisualScript,
    };

    std::vector<ComponentSection> filtered{};
    filtered.reserve(kDefaultOrder.size());
    for (ComponentSection section : order)
    {
        if (!HasComponentSection(entity, registry, section))
        {
            continue;
        }

        if (std::find(filtered.begin(), filtered.end(), section) == filtered.end())
        {
            filtered.push_back(section);
        }
    }

    for (ComponentSection section : kDefaultOrder)
    {
        if (!HasComponentSection(entity, registry, section))
        {
            continue;
        }

        if (std::find(filtered.begin(), filtered.end(), section) == filtered.end())
        {
            filtered.push_back(section);
        }
    }

    order = static_cast<std::vector<ComponentSection>&&>(filtered);
}

bool InspectorPanel::HasComponentSection(ECS::Entity entity,
                                         ECS::Registry& registry,
                                         ComponentSection section) const
{
    switch (section)
    {
        case ComponentSection::Transform:
            return registry.HasComponent<Scene::TransformComponent>(entity);
        case ComponentSection::Mesh:
            return registry.HasComponent<Scene::MeshComponent>(entity);
        case ComponentSection::DirectionalLight:
            return registry.HasComponent<Scene::DirectionalLightComponent>(entity);
        case ComponentSection::PointLight:
            return registry.HasComponent<Scene::PointLightComponent>(entity);
        case ComponentSection::SpotLight:
            return registry.HasComponent<Scene::SpotLightComponent>(entity);
        case ComponentSection::Skylight:
            return registry.HasComponent<Scene::SkylightComponent>(entity);
        case ComponentSection::Skybox:
            return registry.HasComponent<Scene::SkyboxComponent>(entity);
        case ComponentSection::Camera:
            return registry.HasComponent<Scene::CameraComponent>(entity);
        case ComponentSection::Animator:
            return registry.HasComponent<Scene::AnimatorComponent>(entity);
        case ComponentSection::AnimationPlayer:
            return registry.HasComponent<Scene::AnimationPlayerComponent>(entity);
        case ComponentSection::CharacterController:
            return registry.HasComponent<Gameplay::CharacterControllerComponent>(entity);
        case ComponentSection::OrbitCamera:
            return registry.HasComponent<Gameplay::OrbitCameraComponent>(entity);
        case ComponentSection::PhysicsBody:
            return registry.HasComponent<Physics::PhysicsBodyComponent>(entity);
        case ComponentSection::Script:
            return registry.HasComponent<Gameplay::ScriptComponent>(entity);
        case ComponentSection::Ability:
            return registry.HasComponent<Gameplay::AbilityComponent>(entity);
        case ComponentSection::ParticleSystem:
            return registry.HasComponent<Scene::ParticleSystemComponent>(entity);
        case ComponentSection::Collider:
            return registry.HasComponent<Physics::ColliderComponent>(entity);
        case ComponentSection::VisualScript:
            return registry.HasComponent<Scene::VisualScriptComponent>(entity);
        default:
            return false;
    }
}

void InspectorPanel::MoveComponentSection(ECS::Entity entity,
                                          ECS::Registry& registry,
                                          ComponentSection section,
                                          i32 direction)
{
    std::vector<ComponentSection>& order = GetOrCreateComponentOrder(entity, registry);
    auto it = std::find(order.begin(), order.end(), section);
    if (it == order.end())
    {
        return;
    }

    const i32 index = static_cast<i32>(it - order.begin());
    const i32 newIndex = index + direction;
    if (newIndex < 0 || newIndex >= static_cast<i32>(order.size()))
    {
        return;
    }

    std::iter_swap(order.begin() + index, order.begin() + newIndex);
}

void InspectorPanel::RemoveComponentSectionState(ECS::Entity entity,
                                                 ComponentSection section)
{
    auto it = m_componentOrderByEntity.find(BuildComponentOrderKey(entity));
    if (it == m_componentOrderByEntity.end())
    {
        return;
    }

    std::vector<ComponentSection>& order = it->second;
    order.erase(std::remove(order.begin(), order.end(), section), order.end());
}

bool InspectorPanel::BeginOrderedComponentSection(ECS::Entity entity,
                                                  ECS::Registry& registry,
                                                  ComponentSection section,
                                                  const char* label,
                                                  bool allowRemove,
                                                  bool* pRemoveRequested)
{
    if (pRemoveRequested != nullptr)
    {
        *pRemoveRequested = false;
    }

    std::vector<ComponentSection>& order = GetOrCreateComponentOrder(entity, registry);
    const auto it = std::find(order.begin(), order.end(), section);
    const usize index = (it != order.end()) ? static_cast<usize>(it - order.begin()) : 0u;
    const bool canMoveUp = it != order.end() && index > 0u;
    const bool canMoveDown = it != order.end() && (index + 1u) < order.size();

    ImGui::PushID(static_cast<int>(section));
    const ComponentSectionHeaderResult header = DrawComponentSectionHeaderUi(label,
                                                                             canMoveUp,
                                                                             canMoveDown,
                                                                             allowRemove);
    ImGui::PopID();

    switch (header.action)
    {
        case ComponentSectionHeaderAction::MoveUp:
            MoveComponentSection(entity, registry, section, -1);
            break;
        case ComponentSectionHeaderAction::MoveDown:
            MoveComponentSection(entity, registry, section, 1);
            break;
        case ComponentSectionHeaderAction::Remove:
            if (pRemoveRequested != nullptr)
            {
                *pRemoveRequested = true;
            }
            break;
        case ComponentSectionHeaderAction::None:
        default:
            break;
    }

    return header.open;
}

void InspectorPanel::DrawOrderedComponents(ECS::Entity entity,
                                            PanelDrawContext& ctx,
                                            MaterialEditorPanel* pMaterialEditorPanel,
                                            bool* pShowMaterialEditor)
{
    EditorState& state = ctx.editorState;
    ECS::Registry& registry = *ctx.registry;
    UndoRedoSystem& undoRedo = ctx.undoRedo;
    const Asset::AssetDatabase* assetDatabase = ctx.assetDatabase;
    const char* projectRoot = ctx.projectRoot;

    const std::vector<ComponentSection> drawOrder = GetOrCreateComponentOrder(entity, registry);
    for (ComponentSection section : drawOrder)
    {
        switch (section)
        {
            case ComponentSection::Transform:
                DrawTransformComponent(entity, registry, undoRedo);
                break;
            case ComponentSection::Mesh:
                DrawMeshComponent(entity, ctx, pMaterialEditorPanel, pShowMaterialEditor);
                break;
            case ComponentSection::DirectionalLight:
                DrawDirectionalLightComponent(entity, registry, undoRedo);
                break;
            case ComponentSection::PointLight:
                DrawPointLightComponent(entity, registry, undoRedo);
                break;
            case ComponentSection::SpotLight:
                DrawSpotLightComponent(entity, registry, undoRedo);
                break;
            case ComponentSection::Skylight:
                DrawSkylightComponent(entity, registry, undoRedo);
                break;
            case ComponentSection::Skybox:
                DrawSkyboxComponent(entity, registry, undoRedo);
                break;
            case ComponentSection::Camera:
                DrawCameraComponent(entity, registry, undoRedo);
                break;
            case ComponentSection::Animator:
                DrawAnimatorComponent(entity, registry, undoRedo, ctx);
                break;
            case ComponentSection::AnimationPlayer:
                DrawAnimationPlayerComponent(entity, registry, undoRedo, ctx);
                break;
            case ComponentSection::CharacterController:
                DrawCharacterControllerComponent(entity, registry, undoRedo);
                break;
            case ComponentSection::OrbitCamera:
                DrawOrbitCameraComponent(entity, registry, undoRedo);
                break;
            case ComponentSection::PhysicsBody:
                DrawPhysicsBodyComponent(entity, registry, undoRedo);
                break;
            case ComponentSection::Script:
                DrawScriptComponent(entity, registry, undoRedo, ctx);
                break;
            case ComponentSection::Ability:
                DrawAbilityComponent(entity, registry, undoRedo);
                break;
            case ComponentSection::ParticleSystem:
                DrawParticleSystemComponent(entity, registry, undoRedo, ctx);
                break;
            case ComponentSection::Collider:
                DrawColliderComponent(entity, registry, undoRedo, false);
                break;
            case ComponentSection::VisualScript:
                DrawVisualScriptComponent(entity, registry, undoRedo, ctx);
                break;
            default:
                break;
        }
    }
}

[[nodiscard]] bool IsAbsolutePath(const char* path)
{
    if (path == nullptr || path[0] == '\0')
    {
        return false;
    }

    if ((path[0] == '/' || path[0] == '\\'))
    {
        return true;
    }

    if (((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) &&
        path[1] == ':')
    {
        return true;
    }

    return false;
}

[[nodiscard]] bool IsLuaFilePath(const char* path)
{
    if (path == nullptr || path[0] == '\0')
    {
        return false;
    }

    const std::filesystem::path fsPath(path);
    return EqualsIgnoreCaseAscii(fsPath.extension().string().c_str(), ".lua");
}

void NormalizePathSlashes(char* path)
{
    if (path == nullptr)
    {
        return;
    }

    for (char* c = path; *c != '\0'; ++c)
    {
        if (*c == '\\')
        {
            *c = '/';
        }
    }
}

[[nodiscard]] std::array<char, 1024> BuildDialogFilterBuffer(const char* filter)
{
    std::array<char, 1024> out{};
    if (filter == nullptr)
    {
        return out;
    }

    usize wi = 0;
    for (usize i = 0; filter[i] != '\0' && wi + 1 < out.size(); ++i)
    {
        out[wi++] = (filter[i] == '|') ? '\0' : filter[i];
    }

    if (wi < out.size())
    {
        out[wi++] = '\0';
    }
    if (wi < out.size())
    {
        out[wi] = '\0';
    }

    return out;
}

[[nodiscard]] bool OpenLuaScriptDialog(const char* initialDirectory,
                                       char* outPath,
                                       usize outPathSize)
{
    if (outPath == nullptr || outPathSize == 0)
    {
        return false;
    }

    outPath[0] = '\0';

#if defined(_WIN32)
    std::array<char, 2048> selectedPath{};
    std::array<char, 1024> filterBuffer = BuildDialogFilterBuffer(
        "Lua Scripts (*.lua)|*.lua|All Files (*.*)|*.*");

    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = nullptr;
    ofn.lpstrFilter = filterBuffer.data();
    ofn.lpstrFile = selectedPath.data();
    ofn.nMaxFile = static_cast<DWORD>(selectedPath.size());
    ofn.lpstrTitle = "Select Lua Script";
    ofn.lpstrInitialDir = (initialDirectory != nullptr && initialDirectory[0] != '\0')
        ? initialDirectory
        : nullptr;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_EXPLORER;

    if (!::GetOpenFileNameA(&ofn))
    {
        return false;
    }

    std::snprintf(outPath, outPathSize, "%s", selectedPath.data());
    NormalizePathSlashes(outPath);
    return true;
#else
    (void)initialDirectory;
    return false;
#endif
}

[[nodiscard]] bool OpenGScriptDialog(const char* initialDirectory,
                                       char* outPath,
                                       usize outPathSize)
{
    if (outPath == nullptr || outPathSize == 0)
    {
        return false;
    }

    outPath[0] = '\0';

#if defined(_WIN32)
    std::array<char, 2048> selectedPath{};
    std::array<char, 1024> filterBuffer = BuildDialogFilterBuffer(
        "Genesis Flow Graph (*.gscript)|*.gscript|All Files (*.*)|*.*");

    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = nullptr;
    ofn.lpstrFilter = filterBuffer.data();
    ofn.lpstrFile = selectedPath.data();
    ofn.nMaxFile = static_cast<DWORD>(selectedPath.size());
    ofn.lpstrTitle = "Select Flow Graph Script";
    ofn.lpstrInitialDir = (initialDirectory != nullptr && initialDirectory[0] != '\0')
        ? initialDirectory
        : nullptr;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_EXPLORER;

    if (!::GetOpenFileNameA(&ofn))
    {
        return false;
    }

    std::snprintf(outPath, outPathSize, "%s", selectedPath.data());
    NormalizePathSlashes(outPath);
    return true;
#else
    (void)initialDirectory;
    return false;
#endif
}

[[nodiscard]] bool TryMakeProjectRelativePath(const char* projectRoot,
                                              const char* path,
                                              char* outRelative,
                                              usize outRelativeSize)
{
    if (projectRoot == nullptr || projectRoot[0] == '\0' ||
        path == nullptr || path[0] == '\0' ||
        outRelative == nullptr || outRelativeSize == 0)
    {
        return false;
    }

    outRelative[0] = '\0';

    std::filesystem::path rootPath(projectRoot);
    std::filesystem::path inputPath(path);
    std::error_code ec;

    if (!inputPath.is_absolute())
    {
        inputPath = rootPath / inputPath;
    }

    const std::filesystem::path relative = std::filesystem::relative(inputPath, rootPath, ec);
    if (ec)
    {
        return false;
    }

    const std::string relativeGeneric = relative.generic_string();
    if (relativeGeneric.empty() || relativeGeneric == ".." || relativeGeneric.rfind("../", 0) == 0)
    {
        return false;
    }

    std::snprintf(outRelative, outRelativeSize, "%s", relativeGeneric.c_str());
    return true;
}

[[nodiscard]] bool TryLoadDroppedMaterial(const Asset::AssetDatabase* assetDatabase,
                                          const char* projectRoot,
                                          Asset::AssetID materialAssetId,
                                          Scene::MaterialComponent& outMaterial)
{
    return Scene::LoadMaterialFromAsset(
        assetDatabase,
        projectRoot,
        materialAssetId,
        outMaterial);
}

[[nodiscard]] bool TryResolveAbsoluteRuntimePath(const Asset::AssetDatabase* assetDatabase,
                                                 const char* projectRoot,
                                                 Asset::AssetID meshAssetId,
                                                 std::filesystem::path& outRuntimePath)
{
    if (assetDatabase == nullptr || projectRoot == nullptr || projectRoot[0] == '\0' || !meshAssetId.IsValid())
    {
        return false;
    }

    const Asset::AssetDescriptor* descriptor = assetDatabase->FindByID(meshAssetId);
    if (descriptor == nullptr || descriptor->runtimePath[0] == '\0')
    {
        return false;
    }

    std::filesystem::path runtimePath(descriptor->runtimePath);
    if (runtimePath.is_absolute())
    {
        outRuntimePath = runtimePath;
        return true;
    }

    outRuntimePath = std::filesystem::path(projectRoot) / runtimePath;
    return true;
}

[[nodiscard]] bool TryResolveImportedMeshBounds(const Asset::AssetDatabase* assetDatabase,
                                                const char* projectRoot,
                                                Asset::AssetID meshAssetId,
                                                Vec3& outCenter,
                                                Vec3& outHalfExtents)
{
    std::filesystem::path runtimePath;
    if (!TryResolveAbsoluteRuntimePath(assetDatabase, projectRoot, meshAssetId, runtimePath))
    {
        return false;
    }

    std::ifstream file(runtimePath, std::ios::binary | std::ios::ate);
    if (!file.is_open())
    {
        return false;
    }

    const std::streamsize size = file.tellg();
    if (size <= 0)
    {
        return false;
    }

    std::vector<u8> bytes(static_cast<usize>(size));
    file.seekg(0, std::ios::beg);
    if (!file.read(reinterpret_cast<char*>(bytes.data()), size))
    {
        return false;
    }

    const auto docResult = Asset::ParseGenaDocument(Span<const u8>(bytes.data(), bytes.size()));
    if (docResult.IsError())
    {
        return false;
    }

    const auto meshResult = Asset::ParseGenaMesh(docResult.Value());
    if (meshResult.IsError())
    {
        return false;
    }

    const Asset::GenaMeshView meshView = meshResult.Value();
    if (meshView.subMeshCount == 0 || !meshView.HasSubMeshBounds())
    {
        return false;
    }

    AABB bounds{};
    for (u32 i = 0; i < meshView.subMeshCount; ++i)
    {
        bounds.Expand(meshView.GetSubMeshBounds(i));
    }

    if (!bounds.IsValid())
    {
        return false;
    }

    outCenter = bounds.Center();
    outHalfExtents = bounds.Extents();
    return true;
}

[[nodiscard]] std::vector<Asset::MeshLOD> BuildEffectiveMeshLods(const Asset::AssetDescriptor* descriptor,
                                                                  Asset::AssetID fallbackMeshAssetId)
{
    std::vector<Asset::MeshLOD> lods{};
    if (descriptor != nullptr && descriptor->assetType == Asset::GenaAssetType::Mesh)
    {
        lods = descriptor->lods;
        if (lods.empty())
        {
            Asset::MeshLOD lod0{};
            lod0.mesh = fallbackMeshAssetId;
            lods.push_back(lod0);
        }
    }
    else if (fallbackMeshAssetId.IsValid())
    {
        Asset::MeshLOD lod0{};
        lod0.mesh = fallbackMeshAssetId;
        lods.push_back(lod0);
    }

    if (!lods.empty() && !lods[0].mesh.IsValid())
    {
        lods[0].mesh = fallbackMeshAssetId;
    }

    return lods;
}

[[nodiscard]] bool TryResolveMeshVertexIndexCounts(const Asset::AssetDatabase* assetDatabase,
                                                   const char* projectRoot,
                                                   Asset::AssetID meshAssetId,
                                                   u32& outVertexCount,
                                                   u32& outIndexCount)
{
    outVertexCount = 0u;
    outIndexCount = 0u;

    std::filesystem::path runtimePath;
    if (!TryResolveAbsoluteRuntimePath(assetDatabase, projectRoot, meshAssetId, runtimePath))
    {
        return false;
    }

    std::ifstream file(runtimePath, std::ios::binary | std::ios::ate);
    if (!file.is_open())
    {
        return false;
    }

    const std::streamsize size = file.tellg();
    if (size <= 0)
    {
        return false;
    }

    std::vector<u8> bytes(static_cast<usize>(size));
    file.seekg(0, std::ios::beg);
    if (!file.read(reinterpret_cast<char*>(bytes.data()), size))
    {
        return false;
    }

    const auto docResult = Asset::ParseGenaDocument(Span<const u8>(bytes.data(), bytes.size()));
    if (docResult.IsError())
    {
        return false;
    }

    const auto meshResult = Asset::ParseGenaMesh(docResult.Value());
    if (meshResult.IsError())
    {
        return false;
    }

    const Asset::GenaMeshView meshView = meshResult.Value();
    outVertexCount = meshView.vertexCount;
    outIndexCount = meshView.indexCount;
    return true;
}

struct ImportedMeshWindInfo
{
    bool valid = false;
    bool hasWindMask = false;
    Asset::GenaWindDistribution distribution = Asset::GenaWindDistribution::None;
};

struct ImportedSubMeshMaterialMap
{
    bool valid = false;
    std::vector<u32> subMeshToMaterialSlot{};
};

[[nodiscard]] bool TryResolveImportedMeshWindInfo(const Asset::AssetDatabase* assetDatabase,
                                                  const char* projectRoot,
                                                  Asset::AssetID meshAssetId,
                                                  ImportedMeshWindInfo& outInfo)
{
    outInfo = ImportedMeshWindInfo{};

    std::filesystem::path runtimePath;
    if (!TryResolveAbsoluteRuntimePath(assetDatabase, projectRoot, meshAssetId, runtimePath))
    {
        return false;
    }

    std::ifstream file(runtimePath, std::ios::binary | std::ios::ate);
    if (!file.is_open())
    {
        return false;
    }

    const std::streamsize size = file.tellg();
    if (size <= 0)
    {
        return false;
    }

    std::vector<u8> bytes(static_cast<usize>(size));
    file.seekg(0, std::ios::beg);
    if (!file.read(reinterpret_cast<char*>(bytes.data()), size))
    {
        return false;
    }

    const auto docResult = Asset::ParseGenaDocument(Span<const u8>(bytes.data(), bytes.size()));
    if (docResult.IsError())
    {
        return false;
    }

    const auto meshResult = Asset::ParseGenaMesh(docResult.Value());
    if (meshResult.IsError())
    {
        return false;
    }

    const Asset::GenaMeshView meshView = meshResult.Value();
    outInfo.valid = true;
    outInfo.hasWindMask = meshView.hasWindMask;
    outInfo.distribution = meshView.windDistribution;
    return true;
}

[[nodiscard]] bool TryResolveImportedSubMeshMaterialMap(const Asset::AssetDatabase* assetDatabase,
                                                        const char* projectRoot,
                                                        Asset::AssetID meshAssetId,
                                                        ImportedSubMeshMaterialMap& outMap)
{
    outMap = ImportedSubMeshMaterialMap{};

    std::filesystem::path runtimePath;
    if (!TryResolveAbsoluteRuntimePath(assetDatabase, projectRoot, meshAssetId, runtimePath))
    {
        return false;
    }

    std::ifstream file(runtimePath, std::ios::binary | std::ios::ate);
    if (!file.is_open())
    {
        return false;
    }

    const std::streamsize size = file.tellg();
    if (size <= 0)
    {
        return false;
    }

    std::vector<u8> bytes(static_cast<usize>(size));
    file.seekg(0, std::ios::beg);
    if (!file.read(reinterpret_cast<char*>(bytes.data()), size))
    {
        return false;
    }

    const auto docResult = Asset::ParseGenaDocument(Span<const u8>(bytes.data(), bytes.size()));
    if (docResult.IsError())
    {
        return false;
    }

    const auto meshResult = Asset::ParseGenaMesh(docResult.Value());
    if (meshResult.IsError())
    {
        return false;
    }

    const Asset::GenaMeshView meshView = meshResult.Value();
    outMap.valid = true;
    outMap.subMeshToMaterialSlot.assign(meshView.subMeshCount, 0u);
    for (u32 i = 0; i < meshView.subMeshCount; ++i)
    {
        outMap.subMeshToMaterialSlot[i] = meshView.GetSubMesh(i).materialIndex;
    }

    return true;
}

[[nodiscard]] const char* WindDistributionToLabel(const ImportedMeshWindInfo& info)
{
    if (info.hasWindMask)
    {
        return "Vertex Color (R)";
    }

    switch (info.distribution)
    {
        case Asset::GenaWindDistribution::Uniform:
            return "Fallback: Uniform";
        case Asset::GenaWindDistribution::Gradient:
            return "Fallback: Gradient";
        case Asset::GenaWindDistribution::Random:
            return "Fallback: Random";
        case Asset::GenaWindDistribution::VertexColor:
            return "Vertex Color (R)";
        case Asset::GenaWindDistribution::None:
        default:
            return "Fallback: Gradient";
    }
}

void ApplyGeneratedColliderForMeshAsset(ECS::Registry& registry,
                                        ECS::Entity entity,
                                        const Asset::AssetDatabase* assetDatabase,
                                        const char* projectRoot,
                                        Asset::AssetID meshAssetId)
{
    if (assetDatabase == nullptr || !meshAssetId.IsValid())
    {
        return;
    }

    const Asset::AssetDescriptor* descriptor = assetDatabase->FindByID(meshAssetId);
    if (descriptor == nullptr || descriptor->assetType != Asset::GenaAssetType::Mesh)
    {
        return;
    }

    if (!descriptor->meshSettings.generateCollisions)
    {
        return;
    }

    Vec3 centerOffset = Vec3::Zero();
    Vec3 halfExtents = Vec3(0.5f);
    static_cast<void>(TryResolveImportedMeshBounds(assetDatabase, projectRoot, meshAssetId, centerOffset, halfExtents));
    halfExtents = Vec3::Max(halfExtents, Vec3(0.001f));

    auto* collider = registry.TryGetComponent<Physics::ColliderComponent>(entity);
    if (collider == nullptr)
    {
        Physics::ColliderComponent generated{};
        generated.type = Physics::ColliderType::Mesh;
        generated.centerOffset = centerOffset;
        generated.useMeshBounds = true;
        generated.meshBoundsHalfExtents = halfExtents;
        generated.halfExtents = halfExtents;
        std::snprintf(generated.meshRuntimePath,
                      sizeof(generated.meshRuntimePath),
                      "%s",
                      descriptor->runtimePath);
        generated.dirty = true;
        registry.AddComponent<Physics::ColliderComponent>(entity, generated);
        return;
    }

    collider->type = Physics::ColliderType::Mesh;
    collider->centerOffset = centerOffset;
    collider->useMeshBounds = true;
    collider->meshBoundsHalfExtents = halfExtents;
    collider->halfExtents = halfExtents;
    std::snprintf(collider->meshRuntimePath,
                  sizeof(collider->meshRuntimePath),
                  "%s",
                  descriptor->runtimePath);
    collider->dirty = true;
}

[[nodiscard]] bool ParseSlotIndexFromFileName(const std::string& fileName,
                                              const std::string& prefix,
                                              u32& outSlotIndex)
{
    if (fileName.size() <= prefix.size())
    {
        return false;
    }

    if (fileName.compare(0, prefix.size(), prefix) != 0)
    {
        return false;
    }

    usize pos = prefix.size();
    if (pos >= fileName.size() || fileName[pos] < '0' || fileName[pos] > '9')
    {
        return false;
    }

    u32 value = 0;
    while (pos < fileName.size() && fileName[pos] >= '0' && fileName[pos] <= '9')
    {
        value = static_cast<u32>(value * 10u + static_cast<u32>(fileName[pos] - '0'));
        ++pos;
    }

    outSlotIndex = value;
    return true;
}

[[nodiscard]] std::string SanitizeToken(const std::string& value)
{
    std::string sanitized;
    sanitized.reserve(value.size());
    for (char c : value)
    {
        const bool alphaNum = (c >= 'a' && c <= 'z')
                            || (c >= 'A' && c <= 'Z')
                            || (c >= '0' && c <= '9');
        if (alphaNum || c == '_' || c == '-')
        {
            sanitized.push_back(c);
        }
        else
        {
            sanitized.push_back('_');
        }
    }

    if (sanitized.empty())
    {
        return std::string("asset");
    }

    return sanitized;
}

[[nodiscard]] std::vector<ImportedMaterialSlot> GatherImportedMaterialSlots(const Asset::AssetDatabase* assetDatabase,
                                                                            const char* projectRoot,
                                                                            Asset::AssetID meshAssetId)
{
    std::vector<ImportedMaterialSlot> slots;

    if (assetDatabase == nullptr || projectRoot == nullptr || projectRoot[0] == '\0' || !meshAssetId.IsValid())
    {
        return slots;
    }

    const Asset::AssetDescriptor* meshDesc = assetDatabase->FindByID(meshAssetId);
    if (meshDesc == nullptr || meshDesc->sourcePath[0] == '\0')
    {
        return slots;
    }

    std::filesystem::path sourcePath(meshDesc->sourcePath);
    if (!sourcePath.is_absolute())
    {
        sourcePath = std::filesystem::path(projectRoot) / sourcePath;
    }

    const std::string meshStem = SanitizeToken(sourcePath.stem().string());
    const std::filesystem::path extractedDir = sourcePath.parent_path() / (meshStem + "_extracted");
    if (meshStem.empty() || extractedDir.empty())
    {
        return slots;
    }

    std::error_code ec;
    if (!std::filesystem::exists(extractedDir, ec) || ec)
    {
        return slots;
    }

    const std::string prefix = meshStem + "_mat";
    const std::filesystem::path projectRootPath(projectRoot);
    const auto tryFindBySourcePathAnySlash =
        [&](const std::string& relPath) -> const Asset::AssetDescriptor*
    {
        if (relPath.empty())
        {
            return nullptr;
        }

        if (const Asset::AssetDescriptor* desc =
                assetDatabase->FindBySourcePath(StringView(relPath.c_str(), relPath.size())))
        {
            return desc;
        }

        std::string alternate = relPath;
        for (char& c : alternate)
        {
            if (c == '/')
            {
                c = '\\';
            }
            else if (c == '\\')
            {
                c = '/';
            }
        }

        if (alternate != relPath)
        {
            if (const Asset::AssetDescriptor* desc =
                    assetDatabase->FindBySourcePath(StringView(alternate.c_str(), alternate.size())))
            {
                return desc;
            }
        }

        return nullptr;
    };

    for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(extractedDir, ec))
    {
        if (ec || !entry.is_regular_file())
        {
            continue;
        }

        const std::filesystem::path filePath = entry.path();
        if (!EqualsIgnoreCaseAscii(filePath.extension().string().c_str(), ".gmat"))
        {
            continue;
        }

        const std::string fileName = filePath.filename().string();
        u32 slotIndex = 0;
        if (!ParseSlotIndexFromFileName(fileName, prefix, slotIndex))
        {
            continue;
        }

        ImportedMaterialSlot slot{};
        slot.slotIndex = slotIndex;
        slot.fileName = fileName;
        slot.absolutePath = filePath.string();
        slot.lastWriteTime = entry.last_write_time(ec);
        if (ec)
        {
            ec.clear();
            slot.lastWriteTime = std::filesystem::file_time_type::min();
        }

        std::string rel;
        std::error_code relEc;
        std::filesystem::path relPathFs = std::filesystem::relative(filePath, projectRootPath, relEc);
        if (!relEc)
        {
            const std::string relGeneric = relPathFs.generic_string();
            const bool escapesRoot = (relGeneric == "..") || (relGeneric.rfind("../", 0) == 0);
            if (!relGeneric.empty() && !escapesRoot)
            {
                rel = relGeneric;
            }
        }

        if (!rel.empty())
        {
            slot.relativePath = rel;
            if (const Asset::AssetDescriptor* matDesc = tryFindBySourcePathAnySlash(rel))
            {
                slot.assetId = matDesc->assetId;
            }
        }
        slots.push_back(static_cast<ImportedMaterialSlot&&>(slot));
    }

    std::sort(slots.begin(), slots.end(), [](const ImportedMaterialSlot& a, const ImportedMaterialSlot& b)
    {
        if (a.slotIndex != b.slotIndex)
        {
            return a.slotIndex < b.slotIndex;
        }
        return a.lastWriteTime > b.lastWriteTime;
    });

    std::vector<ImportedMaterialSlot> deduped{};
    deduped.reserve(slots.size());
    for (const ImportedMaterialSlot& candidate : slots)
    {
        if (!deduped.empty() && deduped.back().slotIndex == candidate.slotIndex)
        {
            const bool bestHasAsset = deduped.back().assetId.IsValid();
            const bool candidateHasAsset = candidate.assetId.IsValid();
            if (!bestHasAsset && candidateHasAsset)
            {
                deduped.back() = candidate;
            }
            continue;
        }
        deduped.push_back(candidate);
    }

    slots = static_cast<std::vector<ImportedMaterialSlot>&&>(deduped);

    return slots;
}

// ── InspectorPanel::Draw ────────────────────────────────────────────────────

[[nodiscard]] bool InspectorPanel::Draw(PanelDrawContext& ctx,
                                          bool* pOpen,
                                          MaterialEditorPanel* pMaterialEditorPanel,
                                          bool* pShowMaterialEditor)
{
    EditorState& state = ctx.editorState;
    ECS::Registry& registry = *ctx.registry;
    UndoRedoSystem& undoRedo = ctx.undoRedo;
    const Asset::AssetDatabase* assetDatabase = ctx.assetDatabase;
    const char* projectRoot = ctx.projectRoot;

    if (!ImGui::Begin("Inspector", pOpen))
    {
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

    static ECS::Entity s_nameEditEntity = ECS::Entity::Invalid();
    static char s_nameEditBuffer[Scene::NameComponent::kMaxNameLength + 1] = {};

    if (s_nameEditEntity != entity)
    {
        BuildEntityDisplayName(entity, registry, s_nameEditBuffer, sizeof(s_nameEditBuffer));
        s_nameEditEntity = entity;
    }

    ImGui::SetNextItemWidth(260.0f);
    ImGui::InputText("Name", s_nameEditBuffer, sizeof(s_nameEditBuffer));
    if (ImGui::IsItemDeactivatedAfterEdit())
    {
        AssignUniqueEntityName(entity, registry, s_nameEditBuffer);
        BuildEntityDisplayName(entity, registry, s_nameEditBuffer, sizeof(s_nameEditBuffer));
    }

    ImGui::SameLine();
    const EntityActiveBinding activeBinding = ResolveEntityActiveBinding(entity, registry);
    bool entityActive = activeBinding.active;
    if (ImGui::Checkbox("Active", &entityActive) && activeBinding.supported)
    {
        ApplyEntityActiveBinding(entity, registry, entityActive);
    }

    char header[128] = {};
    BuildEntityDisplayName(entity, registry, header, sizeof(header));
    ImGui::Text("Entity: %s  (id %u, gen %u)", header, entity.index, entity.generation);

    ImGui::Separator();

    if (ImGui::BeginTabBar("InspectorSections"))
    {
        if (ImGui::BeginTabItem(ICON_TEXT(ICON_FA_CUBE, "Components")))
        {
            ImGui::SeparatorText(ICON_TEXT(ICON_FA_CUBE, "Components"));
            DrawAddComponentUI(entity, registry, undoRedo);
            ImGui::Spacing();

            DrawOrderedComponents(entity, ctx, pMaterialEditorPanel, pShowMaterialEditor);

            ImGui::EndTabItem();
        }

        if (ImGui::BeginTabItem(ICON_TEXT(ICON_FA_LAYER_GROUP, "Tags and Layers")))
        {
            ImGui::SeparatorText(ICON_TEXT(ICON_FA_TAG, "Tags & Layers"));

            if (BeginInspectorSection({"InspectorTagsCard", ICON_TEXT(ICON_FA_TAG, "Tag"), nullptr, nullptr, true}))
            {
                if (registry.HasComponent<Gameplay::GameplayTagSetComponent>(entity))
                {
                    DrawGameplayTagSetComponent(entity, registry, undoRedo, false);
                }
                else
                {
                    ImGui::Text("Tag editing requires a Gameplay Tag Set component.");
                    if (ImGui::Button("Add Gameplay Tag Set##TagsAndLayers"))
                    {
                        registry.AddComponent<Gameplay::GameplayTagSetComponent>(entity);
                    }
                }
                EndInspectorSection();
            }

            if (auto* collider = registry.TryGetComponent<Physics::ColliderComponent>(entity))
            {
                if (BeginInspectorSection({"InspectorLayersCard", ICON_TEXT(ICON_FA_LAYER_GROUP, "Layers"), nullptr, nullptr, true}))
                {
                    if (DrawColliderLayerControls(*collider))
                    {
                        collider->dirty = true;
                    }
                    EndInspectorSection();
                }
            }
            else
            {
                ImGui::Text("Layers require a Collider component.");
                if (ImGui::Button("Add Collider##TagsAndLayers"))
                {
                    registry.AddComponent<Physics::ColliderComponent>(entity);
                }
            }

            ImGui::EndTabItem();
        }

        ImGui::EndTabBar();
    }

    ImGui::End();
    return false;
}

// ── Add Component UI ───────────────────────────────────────────────────────

void InspectorPanel::DrawAddComponentUI(ECS::Entity entity,
                                        ECS::Registry& registry,
                                        UndoRedoSystem& undoRedo)
{
    if (ImGui::Button("Add Component"))
    {
        ImGui::OpenPopup("AddComponentPopup");
    }

    if (!ImGui::BeginPopup("AddComponentPopup"))
    {
        return;
    }

    const bool hasMesh = registry.HasComponent<Scene::MeshComponent>(entity);
    const bool hasDirectionalLight = registry.HasComponent<Scene::DirectionalLightComponent>(entity);
    const bool hasPointLight = registry.HasComponent<Scene::PointLightComponent>(entity);
    const bool hasSpotLight = registry.HasComponent<Scene::SpotLightComponent>(entity);
    const bool hasSkylight = registry.HasComponent<Scene::SkylightComponent>(entity);
    const bool hasSkybox = registry.HasComponent<Scene::SkyboxComponent>(entity);
    const bool hasCamera = registry.HasComponent<Scene::CameraComponent>(entity);
    const bool hasMaterial = registry.HasComponent<Scene::MaterialComponent>(entity);
    const bool hasCharacterController = registry.HasComponent<Gameplay::CharacterControllerComponent>(entity);
    const bool hasOrbitCamera = registry.HasComponent<Gameplay::OrbitCameraComponent>(entity);
    const bool hasGameplayTagSet = registry.HasComponent<Gameplay::GameplayTagSetComponent>(entity);
    const bool hasAbility = registry.HasComponent<Gameplay::AbilityComponent>(entity);
    const bool hasParticleSystem = registry.HasComponent<Scene::ParticleSystemComponent>(entity);
    const bool hasScript = registry.HasComponent<Gameplay::ScriptComponent>(entity);
    const bool hasCollider = registry.HasComponent<Physics::ColliderComponent>(entity);
    const bool hasPhysicsBody = registry.HasComponent<Physics::PhysicsBodyComponent>(entity);
    const bool hasAnimator = registry.HasComponent<Scene::AnimatorComponent>(entity);
    const bool hasVisualScript = registry.HasComponent<Scene::VisualScriptComponent>(entity);

    if (!hasDirectionalLight && ImGui::MenuItem("Directional Light"))
    {
        auto* cmd = new AddDirectionalLightComponentCommand();
        cmd->registry = &registry;
        cmd->entity = entity;
        undoRedo.Execute(cmd);
        ImGui::CloseCurrentPopup();
    }

    if (!hasPointLight && ImGui::MenuItem("Point Light"))
    {
        auto* cmd = new AddPointLightComponentCommand();
        cmd->registry = &registry;
        cmd->entity = entity;
        undoRedo.Execute(cmd);
        ImGui::CloseCurrentPopup();
    }

    if (!hasSpotLight && ImGui::MenuItem("Spot Light"))
    {
        auto* cmd = new AddSpotLightComponentCommand();
        cmd->registry = &registry;
        cmd->entity = entity;
        undoRedo.Execute(cmd);
        ImGui::CloseCurrentPopup();
    }

    if (!hasSkylight && ImGui::MenuItem("Skylight"))
    {
        auto* cmd = new AddSkylightComponentCommand();
        cmd->registry = &registry;
        cmd->entity = entity;
        undoRedo.Execute(cmd);
        ImGui::CloseCurrentPopup();
    }

    if (!hasSkybox && ImGui::MenuItem("Skybox"))
    {
        auto* cmd = new AddSkyboxComponentCommand();
        cmd->registry = &registry;
        cmd->entity = entity;
        undoRedo.Execute(cmd);
        ImGui::CloseCurrentPopup();
    }

    if (!hasCamera && ImGui::MenuItem("Camera"))
    {
        auto* cmd = new AddCameraComponentCommand();
        cmd->registry = &registry;
        cmd->entity = entity;
        undoRedo.Execute(cmd);
        ImGui::CloseCurrentPopup();
    }

    if (!hasMaterial && ImGui::MenuItem("Material"))
    {
        auto* cmd = new AddMaterialComponentCommand();
        cmd->registry = &registry;
        cmd->entity = entity;
        undoRedo.Execute(cmd);
        ImGui::CloseCurrentPopup();
    }

    if (!hasMesh && ImGui::MenuItem("Mesh"))
    {
        auto* cmd = new AddMeshComponentCommand();
        cmd->registry = &registry;
        cmd->entity = entity;
        undoRedo.Execute(cmd);
        ImGui::CloseCurrentPopup();
    }

    if (!hasCharacterController && ImGui::MenuItem("Character Controller"))
    {
        registry.AddComponent<Gameplay::CharacterControllerComponent>(entity);

        Physics::PhysicsBodyComponent* body = registry.TryGetComponent<Physics::PhysicsBodyComponent>(entity);
        if (body == nullptr)
        {
            Physics::PhysicsBodyComponent newBody{};
            newBody.bodyType = Physics::BodyType::Kinematic;
            newBody.interpolation = Physics::BodyInterpolation::Interpolate;
            newBody.useGravity = false;
            Physics::UpdateInverseMass(newBody);
            registry.AddComponent<Physics::PhysicsBodyComponent>(entity, newBody);
        }
        else
        {
            body->bodyType = Physics::BodyType::Kinematic;
            body->interpolation = Physics::BodyInterpolation::Interpolate;
            body->useGravity = false;
            body->interpolationStateInitialized = false;
            body->presentationApplied = false;
            Physics::UpdateInverseMass(*body);
        }

        if (!registry.HasComponent<Physics::ColliderComponent>(entity))
        {
            Physics::ColliderComponent collider{};
            collider.type = Physics::ColliderType::Capsule;
            collider.radius = 0.4f;
            collider.height = 1.8f;
            collider.isTrigger = false;
            registry.AddComponent<Physics::ColliderComponent>(entity, collider);
        }
        ImGui::CloseCurrentPopup();
    }

    if (!hasOrbitCamera && ImGui::MenuItem("Orbit Camera"))
    {
        registry.AddComponent<Gameplay::OrbitCameraComponent>(entity);
        ImGui::CloseCurrentPopup();
    }

    if (!hasGameplayTagSet && ImGui::MenuItem("Gameplay Tag Set"))
    {
        registry.AddComponent<Gameplay::GameplayTagSetComponent>(entity);
        ImGui::CloseCurrentPopup();
    }

    if (!hasAbility && ImGui::MenuItem("Ability"))
    {
        registry.AddComponent<Gameplay::AbilityComponent>(entity);
        ImGui::CloseCurrentPopup();
    }

    if (!hasParticleSystem && ImGui::MenuItem("Particle System"))
    {
        registry.AddComponent<Scene::ParticleSystemComponent>(entity);
        ImGui::CloseCurrentPopup();
    }

    if (!hasScript && ImGui::MenuItem("Script"))
    {
        registry.AddComponent<Gameplay::ScriptComponent>(entity);
        ImGui::CloseCurrentPopup();
    }

    if (!hasCollider && ImGui::MenuItem("Collider"))
    {
        registry.AddComponent<Physics::ColliderComponent>(entity);
        ImGui::CloseCurrentPopup();
    }

    if (!hasPhysicsBody && ImGui::MenuItem("Physics Body"))
    {
        Physics::PhysicsBodyComponent body{};
        Physics::UpdateInverseMass(body);
        registry.AddComponent<Physics::PhysicsBodyComponent>(entity, body);
        ImGui::CloseCurrentPopup();
    }

    if (!hasAnimator && ImGui::MenuItem("Animator"))
    {
        registry.AddComponent<Scene::AnimatorComponent>(entity);
        if (!registry.HasComponent<Scene::AnimationPlayerComponent>(entity))
        {
            registry.AddComponent<Scene::AnimationPlayerComponent>(entity);
        }
        ImGui::CloseCurrentPopup();
    }

    if (!hasVisualScript && ImGui::MenuItem("Flow Script"))
    {
        registry.AddComponent<Scene::VisualScriptComponent>(entity);
        ImGui::CloseCurrentPopup();
    }

    if (hasMesh && hasDirectionalLight && hasPointLight && hasSpotLight && hasSkylight && hasSkybox
        && hasCamera && hasMaterial && hasCharacterController && hasOrbitCamera && hasGameplayTagSet && hasAbility
        && hasParticleSystem && hasScript && hasCollider && hasPhysicsBody && hasAnimator && hasVisualScript)
    {
        ImGui::TextDisabled("All available components already added");
    }

    ImGui::EndPopup();
}

// ── Transform ───────────────────────────────────────────────────────────────

void InspectorPanel::DrawTransformComponent(ECS::Entity entity,
                                             ECS::Registry& registry,
                                             UndoRedoSystem& undoRedo)
{
    auto* xform = registry.TryGetComponent<Scene::TransformComponent>(entity);
    if (xform == nullptr)
    {
        return;
    }

    if (!BeginOrderedComponentSection(entity,
                                      registry,
                                      ComponentSection::Transform,
                                      ICON_TEXT(ICON_FA_CUBE, "Transform"),
                                      false))
    {
        return;
    }

    ImGui::Text("Required component");

    // Statics for tracking drag start values (only one entity inspected at a time).
    static Vec3 dragStartPos  = Vec3::Zero();
    static Quat dragStartRot  = Quat::Identity();
    static Vec3 dragStartScl  = Vec3::One();
    static ECS::Entity cachedRotationEntity = ECS::Entity::Invalid();
    static Quat cachedRotationQuat = Quat::Identity();
    static Vec3 cachedRotationEulerDeg = Vec3::Zero();

    auto normalizeDegrees = [](f32 degrees) -> f32
    {
        f32 normalized = std::fmod(degrees + 180.0f, 360.0f);
        if (normalized < 0.0f)
        {
            normalized += 360.0f;
        }
        return normalized - 180.0f;
    };

    auto wrappedDeltaDegrees = [&](f32 from, f32 to) -> f32
    {
        return normalizeDegrees(to - from);
    };

    auto eulerDistance = [&](Vec3 a, Vec3 b) -> f32
    {
        const f32 dx = wrappedDeltaDegrees(a.x, b.x);
        const f32 dy = wrappedDeltaDegrees(a.y, b.y);
        const f32 dz = wrappedDeltaDegrees(a.z, b.z);
        return std::fabs(dx) + std::fabs(dy) + std::fabs(dz);
    };

    auto syncCachedRotationFromTransform = [&]()
    {
        f32 pitch = 0.0f;
        f32 yaw   = 0.0f;
        f32 roll  = 0.0f;
        xform->localRotation.ToEuler(pitch, yaw, roll);

        const Vec3 primaryEulerDeg(RadToDeg(pitch), RadToDeg(yaw), RadToDeg(roll));

        // Equivalent XYZ representation: (x + 180, 180 - y, z + 180).
        // Prefer the one that preserves continuity (same entity) and avoids
        // unnecessary cross-axis spill for isolated axis rotations.
        Vec3 alternateEulerDeg(
            normalizeDegrees(primaryEulerDeg.x + 180.0f),
            normalizeDegrees(180.0f - primaryEulerDeg.y),
            normalizeDegrees(primaryEulerDeg.z + 180.0f));

        if (cachedRotationEntity == entity)
        {
            const f32 primaryDistance = eulerDistance(cachedRotationEulerDeg, primaryEulerDeg);
            const f32 alternateDistance = eulerDistance(cachedRotationEulerDeg, alternateEulerDeg);
            cachedRotationEulerDeg = (alternateDistance < primaryDistance)
                ? alternateEulerDeg
                : primaryEulerDeg;
        }
        else
        {
            const f32 primarySpill = std::fabs(primaryEulerDeg.x) + std::fabs(primaryEulerDeg.z);
            const f32 alternateSpill = std::fabs(alternateEulerDeg.x) + std::fabs(alternateEulerDeg.z);
            cachedRotationEulerDeg = (alternateSpill < primarySpill)
                ? alternateEulerDeg
                : primaryEulerDeg;
        }

        cachedRotationQuat = xform->localRotation;
        cachedRotationEntity = entity;
    };

    if (cachedRotationEntity != entity)
    {
        syncCachedRotationFromTransform();
    }

    // ── Position ────────────────────────────────────────────────────────
    Vec3 pos = xform->localPosition;
    if (ImGui::DragFloat3("Position", &pos.x, 0.1f))
    {
        xform->localPosition = pos;
        xform->dirty = true;
    }
    if (ImGui::IsItemActivated())
    {
        dragStartPos = xform->localPosition;
    }
    if (ImGui::IsItemDeactivatedAfterEdit())
    {
        auto* cmd = new SetPositionCommand();
        cmd->registry = &registry;
        cmd->entity   = entity;
        cmd->oldValue = dragStartPos;
        cmd->newValue = xform->localPosition;
        undoRedo.Execute(cmd);
    }

    // ── Rotation (euler degrees) ────────────────────────────────────────
    if (!xform->localRotation.ApproxEqual(cachedRotationQuat, kSmallEpsilon))
    {
        syncCachedRotationFromTransform();
    }

    Vec3 eulerDeg = cachedRotationEulerDeg;
    if (ImGui::DragFloat3("Rotation", &eulerDeg.x, 0.5f))
    {
        const f32 deltaPitchDeg = eulerDeg.x - cachedRotationEulerDeg.x;
        const f32 deltaYawDeg   = eulerDeg.y - cachedRotationEulerDeg.y;
        const f32 deltaRollDeg  = eulerDeg.z - cachedRotationEulerDeg.z;

        cachedRotationEulerDeg = eulerDeg;

        Quat newRot = xform->localRotation;

        if (std::fabs(deltaYawDeg) > kSmallEpsilon)
        {
            // Apply yaw around world up so yaw direction remains stable near pitch singularities.
            const Quat deltaYaw = Quat::FromAxisAngle(Vec3::Up(), DegToRad(deltaYawDeg));
            newRot = Quat(deltaYaw * newRot);
        }

        if (std::fabs(deltaPitchDeg) > kSmallEpsilon)
        {
            const Quat deltaPitch = Quat::FromAxisAngle(Vec3::Right(), DegToRad(deltaPitchDeg));
            newRot = Quat(newRot * deltaPitch);
        }

        if (std::fabs(deltaRollDeg) > kSmallEpsilon)
        {
            const Quat deltaRoll = Quat::FromAxisAngle(Vec3::Forward(), DegToRad(deltaRollDeg));
            newRot = Quat(newRot * deltaRoll);
        }

        newRot = newRot.Normalized();
        xform->localRotation = newRot;
        cachedRotationQuat = newRot;
        xform->dirty = true;
    }
    if (ImGui::IsItemActivated())
    {
        dragStartRot = xform->localRotation;
    }
    if (ImGui::IsItemDeactivatedAfterEdit())
    {
        auto* cmd = new SetRotationCommand();
        cmd->registry = &registry;
        cmd->entity   = entity;
        cmd->oldValue = dragStartRot;
        cmd->newValue = xform->localRotation;
        undoRedo.Execute(cmd);
    }

    // ── Scale ───────────────────────────────────────────────────────────
    Vec3 scl = xform->localScale;
    if (ImGui::DragFloat3("Scale", &scl.x, 0.05f, 0.001f, 1000.0f))
    {
        xform->localScale = scl;
        xform->dirty = true;
    }
    if (ImGui::IsItemActivated())
    {
        dragStartScl = xform->localScale;
    }
    if (ImGui::IsItemDeactivatedAfterEdit())
    {
        auto* cmd = new SetScaleCommand();
        cmd->registry = &registry;
        cmd->entity   = entity;
        cmd->oldValue = dragStartScl;
        cmd->newValue = xform->localScale;
        undoRedo.Execute(cmd);
    }
}

// ── Mesh ────────────────────────────────────────────────────────────────────

void InspectorPanel::DrawMeshComponent(ECS::Entity entity,
                                        PanelDrawContext& ctx,
                                        MaterialEditorPanel* pMaterialEditorPanel,
                                        bool* pShowMaterialEditor)
{
    EditorState& state = ctx.editorState;
    ECS::Registry& registry = *ctx.registry;
    UndoRedoSystem& undoRedo = ctx.undoRedo;
    const Asset::AssetDatabase* assetDatabase = ctx.assetDatabase;
    const char* projectRoot = ctx.projectRoot;

    auto* mesh = registry.TryGetComponent<Scene::MeshComponent>(entity);
    if (mesh == nullptr)
    {
        return;
    }

    auto refreshMeshPointer = [&]() -> bool
    {
        mesh = registry.TryGetComponent<Scene::MeshComponent>(entity);
        return mesh != nullptr;
    };

    bool removeRequested = false;
    const bool open = BeginOrderedComponentSection(entity,
                                                   registry,
                                                   ComponentSection::Mesh,
                                                   ICON_TEXT(ICON_FA_CUBE, "Mesh"),
                                                   true,
                                                   &removeRequested);
    if (removeRequested)
    {
        auto* cmd = new RemoveMeshComponentCommand();
        cmd->registry = &registry;
        cmd->entity = entity;
        undoRedo.Execute(cmd);
        RemoveComponentSectionState(entity, ComponentSection::Mesh);
        return;
    }

    if (!open)
    {
        return;
    }

    static ECS::Entity s_cachedImportedSlotsEntity = ECS::Entity::Invalid();
    static Asset::AssetID s_cachedImportedSlotsMeshAssetId = Asset::AssetID::Invalid();
    static const Asset::AssetDatabase* s_cachedImportedSlotsAssetDatabase = nullptr;
    static std::string s_cachedImportedSlotsProjectRoot;
    static std::vector<ImportedMaterialSlot> s_cachedImportedSlots;
    static std::vector<i32> s_cachedImportedSlotLookup;
    static u32 s_cachedImportedSlotCount = 0;
    static bool s_importedSlotsCacheValid = false;
    static bool s_showAllMaterialSlots = false;
    static ECS::Entity s_cachedWindInfoEntity = ECS::Entity::Invalid();
    static Asset::AssetID s_cachedWindInfoMeshAssetId = Asset::AssetID::Invalid();
    static const Asset::AssetDatabase* s_cachedWindInfoAssetDatabase = nullptr;
    static std::string s_cachedWindInfoProjectRoot;
    static ImportedMeshWindInfo s_cachedWindInfo{};
    static bool s_windInfoCacheValid = false;
    static ECS::Entity s_cachedSubMeshMaterialMapEntity = ECS::Entity::Invalid();
    static Asset::AssetID s_cachedSubMeshMaterialMapMeshAssetId = Asset::AssetID::Invalid();
    static const Asset::AssetDatabase* s_cachedSubMeshMaterialMapAssetDatabase = nullptr;
    static std::string s_cachedSubMeshMaterialMapProjectRoot;
    static ImportedSubMeshMaterialMap s_cachedSubMeshMaterialMap{};
    static bool s_subMeshMaterialMapCacheValid = false;

    auto invalidateImportedSlotsCache = [&]()
    {
        s_importedSlotsCacheValid = false;
    };

    auto invalidateWindInfoCache = [&]()
    {
        s_windInfoCacheValid = false;
    };

    auto invalidateSubMeshMaterialMapCache = [&]()
    {
        s_subMeshMaterialMapCacheValid = false;
    };

    i32 geometryType = static_cast<i32>(mesh->geometryType);
    if (ImGui::Combo("Geometry", &geometryType, kGeometryNames, static_cast<i32>(kGeometryCount)))
    {
        mesh->geometryType = static_cast<Scene::MeshGeometryType>(geometryType);
    }

    ImGui::Checkbox("Visible", &mesh->visible);
    ImGui::Checkbox("Cast Shadows", &mesh->castShadows);

    bool collisionsEnabled = false;
    if (const auto* collider = registry.TryGetComponent<Physics::ColliderComponent>(entity))
    {
        collisionsEnabled = (collider->layers.mask != 0u);
    }

    if (ImGui::Checkbox("Enable Collisions", &collisionsEnabled))
    {
        auto* collider = registry.TryGetComponent<Physics::ColliderComponent>(entity);
        if (collisionsEnabled)
        {
            if (collider == nullptr)
            {
                Physics::ColliderComponent newCollider{};
                switch (mesh->geometryType)
                {
                    case Scene::MeshGeometryType::Sphere:
                        newCollider.type = Physics::ColliderType::Sphere;
                        newCollider.radius = 0.5f;
                        break;
                    case Scene::MeshGeometryType::Capsule:
                        newCollider.type = Physics::ColliderType::Capsule;
                        newCollider.radius = 0.5f;
                        newCollider.height = 2.0f;
                        break;
                    case Scene::MeshGeometryType::Plane:
                        newCollider.type = Physics::ColliderType::Plane;
                        newCollider.planeExtents = Vec3(0.5f, 0.05f, 0.5f);
                        break;
                    case Scene::MeshGeometryType::Cube:
                    case Scene::MeshGeometryType::Cylinder:
                    case Scene::MeshGeometryType::Cone:
                    case Scene::MeshGeometryType::Grid:
                    default:
                        newCollider.type = Physics::ColliderType::Box;
                        newCollider.halfExtents = Vec3(0.5f);
                        break;
                }

                registry.AddComponent<Physics::ColliderComponent>(entity, newCollider);
                collider = registry.TryGetComponent<Physics::ColliderComponent>(entity);

                if (mesh->meshAssetId.IsValid())
                {
                    ApplyGeneratedColliderForMeshAsset(
                        registry,
                        entity,
                        assetDatabase,
                        projectRoot,
                        mesh->meshAssetId);
                    collider = registry.TryGetComponent<Physics::ColliderComponent>(entity);
                }
            }

            if (collider != nullptr && collider->layers.mask == 0u)
            {
                collider->layers.mask = 0xFFFFFFFFu;
                collider->dirty = true;
            }
        }
        else if (collider != nullptr)
        {
            collider->layers.mask = 0u;
            collider->dirty = true;
        }
    }

    auto resetAllMaterialSlots = [&]()
    {
        mesh->materialSlots.clear();
        mesh->subMeshCastShadows.clear();
        mesh->subMeshEnableCollisions.clear();
        mesh->materialAssetId = Asset::AssetID::Invalid();

        if (registry.HasComponent<Scene::MaterialComponent>(entity))
        {
            registry.RemoveComponent<Scene::MaterialComponent>(entity);
            if (!refreshMeshPointer())
            {
                return;
            }
        }

        invalidateImportedSlotsCache();
        invalidateWindInfoCache();
        invalidateSubMeshMaterialMapCache();
    };

    char meshSlotLabel[256] = {};
    if (ResolveAssetDisplayName(assetDatabase, mesh->meshAssetId, meshSlotLabel, sizeof(meshSlotLabel)))
    {
    }
    else
    {
        std::snprintf(meshSlotLabel, sizeof(meshSlotLabel), "Drop Mesh Here");
    }

    ImGui::Spacing();
    ImGui::Text("Drag a Mesh Asset here to assign:");
    ImGui::Button(meshSlotLabel, ImVec2(ImGui::GetContentRegionAvail().x, 30.0f));
    if (ImGui::BeginDragDropTarget())
    {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kAssetDragDropPayloadType))
        {
            if (payload->DataSize == sizeof(AssetDragDropPayload))
            {
                const auto* dropped = static_cast<const AssetDragDropPayload*>(payload->Data);
                if (AcceptsPayloadType(assetDatabase, *dropped, Asset::GenaAssetType::Mesh))
                {
                    if (mesh->meshAssetId != dropped->assetId)
                    {
                        resetAllMaterialSlots();
                    }
                    mesh->meshAssetId = dropped->assetId;
                    if (!registry.HasComponent<Scene::SkeletalMeshComponent>(entity))
                    {
                        registry.AddComponent<Scene::SkeletalMeshComponent>(entity);
                    }
                    if (!registry.HasComponent<Scene::SkeletalPoseComponent>(entity))
                    {
                        registry.AddComponent<Scene::SkeletalPoseComponent>(entity);
                    }
                    if (!registry.HasComponent<Scene::AnimationPlayerComponent>(entity))
                    {
                        registry.AddComponent<Scene::AnimationPlayerComponent>(entity);
                    }

                    if (!refreshMeshPointer())
                    {
                        return;
                    }
                    ApplyGeneratedColliderForMeshAsset(registry, entity, assetDatabase, projectRoot, mesh->meshAssetId);
                    GEN_LOG_INFO(Core::Log::Category::Editor,
                                 "[Inspector] Assigned mesh AssetID to mesh component");
                }
            }
        }
        ImGui::EndDragDropTarget();
    }

    if (mesh->meshAssetId.IsValid())
    {
        if (ImGui::Button("Clear Mesh"))
        {
            mesh->meshAssetId = Asset::AssetID::Invalid();
            if (registry.HasComponent<Scene::AnimationPlayerComponent>(entity))
            {
                registry.RemoveComponent<Scene::AnimationPlayerComponent>(entity);
            }
            if (registry.HasComponent<Scene::SkeletalPoseComponent>(entity))
            {
                registry.RemoveComponent<Scene::SkeletalPoseComponent>(entity);
            }
            if (registry.HasComponent<Scene::SkeletalMeshComponent>(entity))
            {
                registry.RemoveComponent<Scene::SkeletalMeshComponent>(entity);
            }
            if (!refreshMeshPointer())
            {
                return;
            }
            invalidateImportedSlotsCache();
            invalidateWindInfoCache();
            invalidateSubMeshMaterialMapCache();
        }
    }

    ImGui::SameLine();
    const Asset::AssetID previousMeshAssetId = mesh->meshAssetId;
    if (DrawAssetPickerDialogButton(
            "Browse Mesh...",
            "PickMeshAssetPopup",
            assetDatabase,
            Asset::GenaAssetType::Mesh,
            mesh->meshAssetId))
    {
        const Asset::AssetID selectedMeshAssetId = mesh->meshAssetId;
        if (!AssetIdEquals(previousMeshAssetId, selectedMeshAssetId))
        {
            resetAllMaterialSlots();
            mesh->meshAssetId = selectedMeshAssetId;
            if (selectedMeshAssetId.IsValid())
            {
                if (!registry.HasComponent<Scene::SkeletalMeshComponent>(entity))
                {
                    registry.AddComponent<Scene::SkeletalMeshComponent>(entity);
                }
                if (!registry.HasComponent<Scene::SkeletalPoseComponent>(entity))
                {
                    registry.AddComponent<Scene::SkeletalPoseComponent>(entity);
                }
                if (!registry.HasComponent<Scene::AnimationPlayerComponent>(entity))
                {
                    registry.AddComponent<Scene::AnimationPlayerComponent>(entity);
                }

                if (!refreshMeshPointer())
                {
                    return;
                }

                ApplyGeneratedColliderForMeshAsset(registry, entity, assetDatabase, projectRoot, mesh->meshAssetId);
                invalidateWindInfoCache();
                invalidateSubMeshMaterialMapCache();
            }
        }
        GEN_LOG_INFO(Core::Log::Category::Editor,
                     "[Inspector] Assigned mesh AssetID via built-in asset dialog");
    }

    const std::string windProjectRootKey = (projectRoot != nullptr) ? std::string(projectRoot) : std::string();
    const bool shouldRefreshWindInfo =
        !s_windInfoCacheValid ||
        (s_cachedWindInfoEntity != entity) ||
        (s_cachedWindInfoMeshAssetId != mesh->meshAssetId) ||
        (s_cachedWindInfoAssetDatabase != assetDatabase) ||
        (s_cachedWindInfoProjectRoot != windProjectRootKey);
    if (shouldRefreshWindInfo)
    {
        ImportedMeshWindInfo info{};
        static_cast<void>(TryResolveImportedMeshWindInfo(assetDatabase, projectRoot, mesh->meshAssetId, info));
        s_cachedWindInfo = info;
        s_cachedWindInfoEntity = entity;
        s_cachedWindInfoMeshAssetId = mesh->meshAssetId;
        s_cachedWindInfoAssetDatabase = assetDatabase;
        s_cachedWindInfoProjectRoot = windProjectRootKey;
        s_windInfoCacheValid = true;
    }

    const bool shouldRefreshSubMeshMaterialMap =
        !s_subMeshMaterialMapCacheValid
        || (s_cachedSubMeshMaterialMapEntity != entity)
        || (s_cachedSubMeshMaterialMapMeshAssetId != mesh->meshAssetId)
        || (s_cachedSubMeshMaterialMapAssetDatabase != assetDatabase)
        || (s_cachedSubMeshMaterialMapProjectRoot != windProjectRootKey);
    if (shouldRefreshSubMeshMaterialMap)
    {
        ImportedSubMeshMaterialMap map{};
        static_cast<void>(TryResolveImportedSubMeshMaterialMap(assetDatabase,
                                                               projectRoot,
                                                               mesh->meshAssetId,
                                                               map));
        s_cachedSubMeshMaterialMap = static_cast<ImportedSubMeshMaterialMap&&>(map);
        s_cachedSubMeshMaterialMapEntity = entity;
        s_cachedSubMeshMaterialMapMeshAssetId = mesh->meshAssetId;
        s_cachedSubMeshMaterialMapAssetDatabase = assetDatabase;
        s_cachedSubMeshMaterialMapProjectRoot = windProjectRootKey;
        s_subMeshMaterialMapCacheValid = true;
    }

    if (mesh->meshAssetId.IsValid())
    {
        if (s_cachedWindInfo.valid)
        {
            ImGui::Text("Wind Distribution: %s", WindDistributionToLabel(s_cachedWindInfo));
        }
        else
        {
            ImGui::TextDisabled("Wind Distribution: Unknown");
        }
    }

    const Asset::AssetDescriptor* meshDescriptor = nullptr;
    if (assetDatabase != nullptr && mesh->meshAssetId.IsValid())
    {
        meshDescriptor = assetDatabase->FindByID(mesh->meshAssetId);
    }

    std::vector<Asset::MeshLOD> meshLods = BuildEffectiveMeshLods(meshDescriptor, mesh->meshAssetId);
    if (!meshLods.empty() && ImGui::TreeNodeEx("Mesh LODs", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::Checkbox("Enable LOD", &mesh->enableLOD);
        ImGui::DragFloat("LOD Hysteresis", &mesh->lodHysteresis, 0.5f, 0.0f, 10000.0f, "%.2f");

        const u32 maxLod = static_cast<u32>(meshLods.size() - 1u);
        if (mesh->previewLOD >= 0 && static_cast<u32>(mesh->previewLOD) > maxLod)
        {
            mesh->previewLOD = -1;
        }

        char previewLabel[64] = {};
        if (mesh->previewLOD < 0)
        {
            std::snprintf(previewLabel, sizeof(previewLabel), "Auto");
        }
        else
        {
            std::snprintf(previewLabel, sizeof(previewLabel), "LOD %d", mesh->previewLOD);
        }

        if (ImGui::BeginCombo("Preview LOD", previewLabel))
        {
            const bool autoSelected = (mesh->previewLOD < 0);
            if (ImGui::Selectable("Auto", autoSelected))
            {
                mesh->previewLOD = -1;
            }

            for (u32 lodIndex = 0u; lodIndex <= maxLod; ++lodIndex)
            {
                char lodLabel[64] = {};
                std::snprintf(lodLabel, sizeof(lodLabel), "LOD %u", lodIndex);
                const bool selected = (mesh->previewLOD == static_cast<i32>(lodIndex));
                if (ImGui::Selectable(lodLabel, selected))
                {
                    mesh->previewLOD = static_cast<i32>(lodIndex);
                }
            }

            ImGui::EndCombo();
        }

        for (u32 lodIndex = 0u; lodIndex <= maxLod; ++lodIndex)
        {
            Asset::MeshLOD& lod = meshLods[lodIndex];

            u32 vertexCount = lod.vertexCount;
            u32 indexCount = lod.indexCount;
            if ((vertexCount == 0u || indexCount == 0u) && lod.mesh.IsValid())
            {
                u32 resolvedVertexCount = 0u;
                u32 resolvedIndexCount = 0u;
                if (TryResolveMeshVertexIndexCounts(
                        assetDatabase,
                        projectRoot,
                        lod.mesh,
                        resolvedVertexCount,
                        resolvedIndexCount))
                {
                    vertexCount = resolvedVertexCount;
                    indexCount = resolvedIndexCount;
                }
            }

            char meshName[256] = {};
            const bool hasMeshName = ResolveAssetDisplayName(assetDatabase, lod.mesh, meshName, sizeof(meshName));
            if (!hasMeshName)
            {
                std::snprintf(meshName, sizeof(meshName), "%s", lod.mesh.IsValid() ? "(Unresolved Mesh)" : "(Invalid Mesh)");
            }

            ImGui::SeparatorText((std::string("LOD ") + std::to_string(lodIndex)).c_str());
            ImGui::Text("Mesh: %s", meshName);
            ImGui::Text("Vertex/Index: %u / %u", vertexCount, indexCount);
            ImGui::Text("Distance: %.2f", lod.distance);
        }

        ImGui::TreePop();
    }

    auto syncLegacyMaterial = [&]()
    {
        if (!mesh->materialSlots.empty())
        {
            mesh->materialAssetId = mesh->materialSlots[0];
        }
        else
        {
            mesh->materialAssetId = Asset::AssetID::Invalid();
        }
    };

    auto trimTrailingEmptySlots = [&]()
    {
        while (!mesh->materialSlots.empty())
        {
            if (mesh->materialSlots.back().IsValid())
            {
                break;
            }
            mesh->materialSlots.pop_back();
        }
    };

    auto assignSlotMaterial = [&](u32 slotIndex, Asset::AssetID materialAssetId)
    {
        if (mesh->materialSlots.size() <= slotIndex)
        {
            mesh->materialSlots.resize(static_cast<usize>(slotIndex) + 1u, Asset::AssetID::Invalid());
        }

        mesh->materialSlots[slotIndex] = materialAssetId;
        trimTrailingEmptySlots();
        syncLegacyMaterial();

        if (slotIndex == 0)
        {
            if (!materialAssetId.IsValid())
            {
                if (registry.HasComponent<Scene::MaterialComponent>(entity))
                {
                    registry.RemoveComponent<Scene::MaterialComponent>(entity);
                    if (!refreshMeshPointer())
                    {
                        return;
                    }
                }
                return;
            }

            if (!registry.HasComponent<Scene::MaterialComponent>(entity))
            {
                registry.AddComponent<Scene::MaterialComponent>(entity);
                if (!refreshMeshPointer())
                {
                    return;
                }
            }

            if (auto* material = registry.TryGetComponent<Scene::MaterialComponent>(entity))
            {
                if (!TryLoadDroppedMaterial(assetDatabase, projectRoot, materialAssetId, *material))
                {
                    GEN_LOG_WARN(Core::Log::Category::Editor,
                                 "[Inspector] Assigned material slot 0 but failed to load .gmat data");
                }
            }
        }
    };

    auto removeSlot = [&](u32 slotIndex)
    {
        if (slotIndex >= mesh->materialSlots.size())
        {
            return;
        }

        mesh->materialSlots.erase(mesh->materialSlots.begin() + slotIndex);
        if (slotIndex < mesh->subMeshCastShadows.size())
        {
            mesh->subMeshCastShadows.erase(mesh->subMeshCastShadows.begin() + slotIndex);
        }
        if (slotIndex < mesh->subMeshEnableCollisions.size())
        {
            mesh->subMeshEnableCollisions.erase(mesh->subMeshEnableCollisions.begin() + slotIndex);
        }

        trimTrailingEmptySlots();
        syncLegacyMaterial();

        const Asset::AssetID slot0Material =
            (!mesh->materialSlots.empty()) ? mesh->materialSlots[0] : Asset::AssetID::Invalid();

        if (!slot0Material.IsValid())
        {
            if (registry.HasComponent<Scene::MaterialComponent>(entity))
            {
                registry.RemoveComponent<Scene::MaterialComponent>(entity);
                if (!refreshMeshPointer())
                {
                    return;
                }
            }
            return;
        }

        if (!registry.HasComponent<Scene::MaterialComponent>(entity))
        {
            registry.AddComponent<Scene::MaterialComponent>(entity);
            if (!refreshMeshPointer())
            {
                return;
            }
        }

        if (auto* material = registry.TryGetComponent<Scene::MaterialComponent>(entity))
        {
            static_cast<void>(TryLoadDroppedMaterial(assetDatabase, projectRoot, slot0Material, *material));
        }
    };

    if (mesh->materialSlots.empty() && mesh->materialAssetId.IsValid())
    {
        mesh->materialSlots.resize(1, Asset::AssetID::Invalid());
        mesh->materialSlots[0] = mesh->materialAssetId;
    }

    const std::string projectRootKey = (projectRoot != nullptr) ? std::string(projectRoot) : std::string();
    const bool shouldRefreshImportedSlots =
        !s_importedSlotsCacheValid ||
        (s_cachedImportedSlotsEntity != entity) ||
        (s_cachedImportedSlotsMeshAssetId != mesh->meshAssetId) ||
        (s_cachedImportedSlotsAssetDatabase != assetDatabase) ||
        (s_cachedImportedSlotsProjectRoot != projectRootKey);

    if (shouldRefreshImportedSlots)
    {
        s_cachedImportedSlots = GatherImportedMaterialSlots(assetDatabase, projectRoot, mesh->meshAssetId);
        s_cachedImportedSlotLookup.clear();
        s_cachedImportedSlotCount = 0;

        for (i32 i = 0; i < static_cast<i32>(s_cachedImportedSlots.size()); ++i)
        {
            const ImportedMaterialSlot& slot = s_cachedImportedSlots[static_cast<usize>(i)];
            const usize lookupSize = static_cast<usize>(slot.slotIndex) + 1u;
            if (s_cachedImportedSlotLookup.size() < lookupSize)
            {
                s_cachedImportedSlotLookup.resize(lookupSize, -1);
            }

            s_cachedImportedSlotLookup[slot.slotIndex] = i;
            const u32 candidateSlotCount = slot.slotIndex + 1;
            if (candidateSlotCount > s_cachedImportedSlotCount)
            {
                s_cachedImportedSlotCount = candidateSlotCount;
            }

            if (!slot.assetId.IsValid())
            {
                continue;
            }

            bool needsAssign = false;
            if (slot.slotIndex >= mesh->materialSlots.size())
            {
                needsAssign = true;
            }
            else if (!mesh->materialSlots[slot.slotIndex].IsValid())
            {
                needsAssign = true;
            }
            else if (mesh->materialSlots[slot.slotIndex] != slot.assetId)
            {
                needsAssign = true;
            }

            if (needsAssign)
            {
                assignSlotMaterial(slot.slotIndex, slot.assetId);
            }
        }

        s_cachedImportedSlotsEntity = entity;
        s_cachedImportedSlotsMeshAssetId = mesh->meshAssetId;
        s_cachedImportedSlotsAssetDatabase = assetDatabase;
        s_cachedImportedSlotsProjectRoot = projectRootKey;
        s_importedSlotsCacheValid = true;
    }

    const std::vector<ImportedMaterialSlot>& importedSlots = s_cachedImportedSlots;
    const u32 importedSlotCount = s_cachedImportedSlotCount;

    u32 slotCountToShow = static_cast<u32>(mesh->materialSlots.size());
    if (importedSlotCount > slotCountToShow)
    {
        slotCountToShow = importedSlotCount;
    }
    if (slotCountToShow == 0 && mesh->meshAssetId.IsValid())
    {
        slotCountToShow = 1;
    }

    const bool hasSelectedSubMesh =
        (state.selectedEntity == entity) &&
        (state.selectedSubMeshIndex != EditorState::kInvalidSubMeshIndex);
    const u32 selectedSubMeshIndex = hasSelectedSubMesh ? state.selectedSubMeshIndex : 0u;
    const bool showSubMeshContextOnly = hasSelectedSubMesh && !s_showAllMaterialSlots;
    u32 focusedSlotIndex = 0u;
    if (slotCountToShow > 0)
    {
        focusedSlotIndex = slotCountToShow - 1u;
        if (hasSelectedSubMesh
            && s_cachedSubMeshMaterialMap.valid
            && selectedSubMeshIndex < s_cachedSubMeshMaterialMap.subMeshToMaterialSlot.size())
        {
            const u32 resolvedSlot = s_cachedSubMeshMaterialMap.subMeshToMaterialSlot[selectedSubMeshIndex];
            focusedSlotIndex = (resolvedSlot < slotCountToShow) ? resolvedSlot : (slotCountToShow - 1u);
        }
        else if (selectedSubMeshIndex < slotCountToShow)
        {
            focusedSlotIndex = selectedSubMeshIndex;
        }
    }
    static ECS::Entity s_lastFocusedEntity = ECS::Entity::Invalid();
    static u32 s_lastFocusedSubMesh = EditorState::kInvalidSubMeshIndex;
    const bool focusChanged =
        hasSelectedSubMesh &&
        ((s_lastFocusedEntity != entity) || (s_lastFocusedSubMesh != selectedSubMeshIndex));
    if (focusChanged)
    {
        s_lastFocusedEntity = entity;
        s_lastFocusedSubMesh = selectedSubMeshIndex;
    }

    if (ImGui::TreeNodeEx("Materials", ImGuiTreeNodeFlags_DefaultOpen))
    {
        if (ImGui::SmallButton("Refresh Imported Slots"))
        {
            invalidateImportedSlotsCache();
            invalidateSubMeshMaterialMapCache();
        }

        if (hasSelectedSubMesh)
        {
            ImGui::Text("Selected SubMesh: %u", selectedSubMeshIndex);
        }

        ImGui::Checkbox("Show All Material Slots", &s_showAllMaterialSlots);
        if (showSubMeshContextOnly)
        {
            ImGui::Text("Filtered to selected submesh slot.");
        }

        if (ImGui::Button("Add Slot"))
        {
            mesh->materialSlots.push_back(Asset::AssetID::Invalid());
            mesh->subMeshCastShadows.push_back(1u);
            mesh->subMeshEnableCollisions.push_back(1u);
            syncLegacyMaterial();
            slotCountToShow = static_cast<u32>(mesh->materialSlots.size());
        }
        ImGui::SameLine();

        if (!mesh->materialSlots.empty())
        {
            if (ImGui::Button("Remove Last Slot"))
            {
                removeSlot(static_cast<u32>(mesh->materialSlots.size() - 1u));
                slotCountToShow = static_cast<u32>(mesh->materialSlots.size());
            }
        }

        if (slotCountToShow == 0)
        {
            ImGui::TextDisabled("No material slots. Click 'Add Slot' to create one.");
        }
        else
        {
            const u32 firstSlotToDraw = showSubMeshContextOnly ? focusedSlotIndex : 0u;
            const u32 slotDrawCount = showSubMeshContextOnly ? 1u : slotCountToShow;
            for (u32 drawIndex = 0; drawIndex < slotDrawCount; ++drawIndex)
            {
                const u32 slotIndex = firstSlotToDraw + drawIndex;
                const ImportedMaterialSlot* importedSlotInfo = nullptr;
                if (slotIndex < s_cachedImportedSlotLookup.size())
                {
                    const i32 importedIndex = s_cachedImportedSlotLookup[slotIndex];
                    if (importedIndex >= 0)
                    {
                        importedSlotInfo = &importedSlots[static_cast<usize>(importedIndex)];
                    }
                }

                char nodeLabel[256] = {};
                std::snprintf(nodeLabel,
                              sizeof(nodeLabel),
                              "Slot %u##MaterialSlot_%u",
                              slotIndex,
                              slotIndex);

                ImGuiTreeNodeFlags slotNodeFlags = 0;
                if (hasSelectedSubMesh && slotIndex == focusedSlotIndex)
                {
                    slotNodeFlags |= ImGuiTreeNodeFlags_Selected;
                    if (focusChanged)
                    {
                        ImGui::SetNextItemOpen(true, ImGuiCond_Always);
                    }
                }

                if (ImGui::TreeNodeEx(nodeLabel, slotNodeFlags))
                {
                    bool slotCastShadows = mesh->GetSubMeshCastShadows(slotIndex);
                    char castShadowLabel[96] = {};
                    std::snprintf(castShadowLabel,
                                  sizeof(castShadowLabel),
                                  "Enable Shadows##MaterialSlotShadow_%u",
                                  slotIndex);
                    if (ImGui::Checkbox(castShadowLabel, &slotCastShadows))
                    {
                        mesh->SetSubMeshCastShadows(slotIndex, slotCastShadows);
                    }

                    bool slotEnableCollisions = mesh->GetSubMeshEnableCollisions(slotIndex);
                    char collisionsLabel[96] = {};
                    std::snprintf(collisionsLabel,
                                  sizeof(collisionsLabel),
                                  "Enable Collisions##MaterialSlotCollision_%u",
                                  slotIndex);
                    if (ImGui::Checkbox(collisionsLabel, &slotEnableCollisions))
                    {
                        mesh->SetSubMeshEnableCollisions(slotIndex, slotEnableCollisions);
                    }

                    if (importedSlotInfo != nullptr)
                    {
                        ImGui::TextUnformatted(importedSlotInfo->fileName.c_str());
                    }

                    Asset::AssetID assignedId = Asset::AssetID::Invalid();
                    if (slotIndex < mesh->materialSlots.size())
                    {
                        assignedId = mesh->materialSlots[slotIndex];
                    }

                    char assignedLabel[256] = {};
                    if (!ResolveAssetDisplayName(assetDatabase, assignedId, assignedLabel, sizeof(assignedLabel)))
                    {
                        std::snprintf(assignedLabel, sizeof(assignedLabel), "Drop Material Here");
                    }

                    char dropButtonId[64] = {};
                    std::snprintf(dropButtonId, sizeof(dropButtonId), "%s##DropSlot%u", assignedLabel, slotIndex);
                    ImGui::Button(dropButtonId, ImVec2(ImGui::GetContentRegionAvail().x, 30.0f));
                    if (ImGui::BeginDragDropTarget())
                    {
                        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kAssetDragDropPayloadType))
                        {
                            if (payload->DataSize == sizeof(AssetDragDropPayload))
                            {
                                const auto* dropped = static_cast<const AssetDragDropPayload*>(payload->Data);
                                if (AcceptsPayloadType(assetDatabase, *dropped, Asset::GenaAssetType::Material))
                                {
                                    assignSlotMaterial(slotIndex, dropped->assetId);
                                }
                            }
                        }
                        ImGui::EndDragDropTarget();
                    }

                    char popupId[64] = {};
                    std::snprintf(popupId, sizeof(popupId), "PickMaterialSlotAssetPopup_%u", slotIndex);
                    char browseLabel[64] = {};
                    std::snprintf(browseLabel, sizeof(browseLabel), "Browse##MaterialSlot%u", slotIndex);
                    Asset::AssetID browseSelection = assignedId;
                    if (DrawAssetPickerDialogButton(
                            browseLabel,
                            popupId,
                            assetDatabase,
                            Asset::GenaAssetType::Material,
                            browseSelection))
                    {
                        assignSlotMaterial(slotIndex, browseSelection);
                    }

                    ImGui::SameLine();
                    char clearLabel[64] = {};
                    std::snprintf(clearLabel, sizeof(clearLabel), "Clear##MaterialSlot%u", slotIndex);
                    if (ImGui::Button(clearLabel))
                    {
                        assignSlotMaterial(slotIndex, Asset::AssetID::Invalid());
                    }

                    ImGui::SameLine();
                    char deleteLabel[64] = {};
                    std::snprintf(deleteLabel, sizeof(deleteLabel), "Delete Slot##MaterialSlot%u", slotIndex);
                    if (ImGui::Button(deleteLabel))
                    {
                        removeSlot(slotIndex);
                        ImGui::TreePop();
                        break;
                    }

                    ImGui::SameLine();
                    char editLabel[64] = {};
                    std::snprintf(editLabel, sizeof(editLabel), "Edit##MaterialSlot%u", slotIndex);
                    if (ImGui::Button(editLabel))
                    {
                        if (pMaterialEditorPanel != nullptr)
                        {
                            bool openedStandalone = false;

                            if (assignedId.IsValid() && assetDatabase != nullptr)
                            {
                                char materialPath[1024] = {};
                                if (Scene::ResolveMaterialSourcePath(
                                        assetDatabase,
                                        projectRoot,
                                        assignedId,
                                        materialPath,
                                        sizeof(materialPath)))
                                {
                                    openedStandalone = pMaterialEditorPanel->OpenMaterialAssetFromPath(
                                        materialPath,
                                        projectRoot);
                                }
                            }

                            if (!openedStandalone)
                            {
                                pMaterialEditorPanel->UseSelectedEntityMaterial();
                            }
                        }

                        if (!registry.HasComponent<Scene::MaterialComponent>(entity))
                        {
                            registry.AddComponent<Scene::MaterialComponent>(entity);
                            if (!refreshMeshPointer())
                            {
                                ImGui::TreePop();
                                break;
                            }
                        }

                        if (auto* material = registry.TryGetComponent<Scene::MaterialComponent>(entity))
                        {
                            if (assignedId.IsValid())
                            {
                                static_cast<void>(TryLoadDroppedMaterial(assetDatabase,
                                                                         projectRoot,
                                                                         assignedId,
                                                                         *material));
                            }
                        }

                        if (pShowMaterialEditor != nullptr)
                        {
                            *pShowMaterialEditor = true;
                        }
                    }

                    ImGui::TreePop();
                }
            }
        }

        ImGui::TreePop();
    }

}

// ── DirectionalLight ────────────────────────────────────────────────────────

void InspectorPanel::DrawDirectionalLightComponent(ECS::Entity entity,
                                                   ECS::Registry& registry,
                                                   UndoRedoSystem& undoRedo)
{
    auto* directional = registry.TryGetComponent<Scene::DirectionalLightComponent>(entity);
    if (directional == nullptr)
    {
        return;
    }

    bool removeRequested = false;
    const bool open = BeginOrderedComponentSection(entity,
                                                   registry,
                                                   ComponentSection::DirectionalLight,
                                                   ICON_TEXT(ICON_FA_LIGHTBULB, "Directional Light"),
                                                   true,
                                                   &removeRequested);
    if (removeRequested)
    {
        auto* cmd = new RemoveDirectionalLightComponentCommand();
        cmd->registry = &registry;
        cmd->entity = entity;
        undoRedo.Execute(cmd);
        RemoveComponentSectionState(entity, ComponentSection::DirectionalLight);
        return;
    }

    if (!open)
    {
        return;
    }

    if (ImGui::DragFloat3("Direction", &directional->direction.x, 0.01f, -1.0f, 1.0f))
    {
        f32 len = directional->direction.Length();
        if (len > 0.0001f)
        {
            directional->direction = directional->direction / len;
        }
        else
        {
            directional->direction = Vec3(0.0f, -1.0f, 0.0f);
        }
    }
    ImGui::ColorEdit3("Color", &directional->color.x);
    ImGui::DragFloat("Intensity", &directional->intensity, 0.05f, 0.0f, 100.0f);
    ImGui::Checkbox("Cast Shadows", &directional->castShadows);

    if (directional->castShadows)
    {
        ImGui::DragFloat("Shadow Bias", &directional->shadowBias, 0.0001f, 0.0f, 0.05f, "%.4f");
        ImGui::DragFloat("Normal Bias", &directional->shadowNormalBias, 0.001f, 0.0f, 0.1f, "%.3f");
        ImGui::DragFloat("Cascade Lambda", &directional->cascadeSplitLambda, 0.01f, 0.0f, 1.0f);
        ImGui::DragFloat("Shadow Distance", &directional->shadowDistance, 0.5f, 1.0f, 500.0f);
        ImGui::DragFloat("RT Max Distance (0=Auto)", &directional->rtShadowMaxDistanceOverride, 1.0f, 0.0f, 2000.0f);
        ImGui::Checkbox("Dynamic Distance Scaling", &directional->dynamicShadowDistanceScaling);
    }
}

void InspectorPanel::DrawPointLightComponent(ECS::Entity entity,
                                             ECS::Registry& registry,
                                             UndoRedoSystem& undoRedo)
{
    auto* point = registry.TryGetComponent<Scene::PointLightComponent>(entity);
    if (point == nullptr)
    {
        return;
    }

    bool removeRequested = false;
    const bool open = BeginOrderedComponentSection(entity,
                                                   registry,
                                                   ComponentSection::PointLight,
                                                   ICON_TEXT(ICON_FA_LIGHTBULB, "Point Light"),
                                                   true,
                                                   &removeRequested);
    if (removeRequested)
    {
        auto* cmd = new RemovePointLightComponentCommand();
        cmd->registry = &registry;
        cmd->entity = entity;
        undoRedo.Execute(cmd);
        RemoveComponentSectionState(entity, ComponentSection::PointLight);
        return;
    }

    if (!open)
    {
        return;
    }

    ImGui::ColorEdit3("Point Color", &point->color.x);
    ImGui::DragFloat("Point Intensity", &point->intensity, 0.05f, 0.0f, 200.0f);
    ImGui::DragFloat("Radius", &point->radius, 0.1f, 0.01f, 500.0f);
    ImGui::Checkbox("Point Cast Shadows", &point->castShadows);
    if (point->castShadows)
    {
        ImGui::DragFloat("Point Shadow Bias", &point->shadowBias, 0.0001f, 0.0f, 0.05f, "%.4f");
        ImGui::TextDisabled("Point-light shadows are reserved for a future pass.");
    }
}

void InspectorPanel::DrawSpotLightComponent(ECS::Entity entity,
                                            ECS::Registry& registry,
                                            UndoRedoSystem& undoRedo)
{
    auto* spot = registry.TryGetComponent<Scene::SpotLightComponent>(entity);
    if (spot == nullptr)
    {
        return;
    }

    bool removeRequested = false;
    const bool open = BeginOrderedComponentSection(entity,
                                                   registry,
                                                   ComponentSection::SpotLight,
                                                   ICON_TEXT(ICON_FA_LIGHTBULB, "Spot Light"),
                                                   true,
                                                   &removeRequested);
    if (removeRequested)
    {
        auto* cmd = new RemoveSpotLightComponentCommand();
        cmd->registry = &registry;
        cmd->entity = entity;
        undoRedo.Execute(cmd);
        RemoveComponentSectionState(entity, ComponentSection::SpotLight);
        return;
    }

    if (!open)
    {
        return;
    }

    if (ImGui::DragFloat3("Spot Direction", &spot->direction.x, 0.01f, -1.0f, 1.0f))
    {
        const f32 len = spot->direction.Length();
        if (len > 0.0001f)
        {
            spot->direction = spot->direction / len;
        }
        else
        {
            spot->direction = Vec3(0.0f, -1.0f, 0.0f);
        }
    }
    ImGui::ColorEdit3("Spot Color", &spot->color.x);
    ImGui::DragFloat("Spot Intensity", &spot->intensity, 0.05f, 0.0f, 200.0f);
    ImGui::DragFloat("Spot Range", &spot->range, 0.1f, 0.01f, 500.0f);

    f32 innerDeg = RadToDeg(spot->innerAngle);
    f32 outerDeg = RadToDeg(spot->outerAngle);
    if (ImGui::DragFloat("Inner Angle (deg)", &innerDeg, 0.5f, 0.5f, 89.0f))
    {
        spot->innerAngle = DegToRad(innerDeg);
    }
    if (ImGui::DragFloat("Outer Angle (deg)", &outerDeg, 0.5f, 1.0f, 89.5f))
    {
        spot->outerAngle = DegToRad(outerDeg);
    }
    if (spot->outerAngle <= spot->innerAngle)
    {
        spot->outerAngle = spot->innerAngle + DegToRad(0.5f);
    }

    ImGui::Checkbox("Spot Cast Shadows", &spot->castShadows);
    if (spot->castShadows)
    {
        ImGui::DragFloat("Spot Shadow Bias", &spot->shadowBias, 0.0001f, 0.0f, 0.05f, "%.4f");
        ImGui::TextDisabled("Spot-light shadows are reserved for a future pass.");
    }
}

void InspectorPanel::DrawSkylightComponent(ECS::Entity entity,
                                           ECS::Registry& registry,
                                           UndoRedoSystem& undoRedo)
{
    auto* skylight = registry.TryGetComponent<Scene::SkylightComponent>(entity);
    if (skylight == nullptr)
    {
        return;
    }

    bool removeRequested = false;
    const bool open = BeginOrderedComponentSection(entity,
                                                   registry,
                                                   ComponentSection::Skylight,
                                                   ICON_TEXT(ICON_FA_LIGHTBULB, "Skylight"),
                                                   true,
                                                   &removeRequested);
    if (removeRequested)
    {
        auto* cmd = new RemoveSkylightComponentCommand();
        cmd->registry = &registry;
        cmd->entity = entity;
        undoRedo.Execute(cmd);
        RemoveComponentSectionState(entity, ComponentSection::Skylight);
        return;
    }

    if (!open)
    {
        return;
    }

    const char* sourceItems[] = { "Capture Scene", "Specified Cubemap" };
    i32 sourceMode = static_cast<i32>(static_cast<u32>(skylight->sourceType));
    sourceMode = std::clamp(sourceMode, 0, 1);
    if (ImGui::Combo("Source", &sourceMode, sourceItems, 2))
    {
        skylight->sourceType = static_cast<Scene::SkylightComponent::SourceType>(static_cast<u32>(sourceMode));
    }

    ImGui::Checkbox("Real-time Recapture", &skylight->realTimeRecapture);
    if (!skylight->realTimeRecapture)
    {
        if (ImGui::Button("Recapture Now"))
        {
            ++skylight->captureRevision;
        }
        ImGui::SameLine();
        ImGui::TextDisabled("Revision: %u", skylight->captureRevision);
    }

    if (skylight->sourceType == Scene::SkylightComponent::SourceType::SpecifiedCubemap)
    {
        ImGui::Text("Cubemap face texture indices (bindless slots)");
        ImGui::InputScalar("Skylight +X", ImGuiDataType_U32, &skylight->specifiedCubemapTextureIndices[0]);
        ImGui::InputScalar("Skylight -X", ImGuiDataType_U32, &skylight->specifiedCubemapTextureIndices[1]);
        ImGui::InputScalar("Skylight +Y", ImGuiDataType_U32, &skylight->specifiedCubemapTextureIndices[2]);
        ImGui::InputScalar("Skylight -Y", ImGuiDataType_U32, &skylight->specifiedCubemapTextureIndices[3]);
        ImGui::InputScalar("Skylight +Z", ImGuiDataType_U32, &skylight->specifiedCubemapTextureIndices[4]);
        ImGui::InputScalar("Skylight -Z", ImGuiDataType_U32, &skylight->specifiedCubemapTextureIndices[5]);
    }

    ImGui::ColorEdit3("Skylight Color", &skylight->color.x);
    ImGui::DragFloat("Skylight Intensity", &skylight->intensity, 0.01f, 0.0f, 10.0f);
}

void InspectorPanel::DrawSkyboxComponent(ECS::Entity entity,
                                         ECS::Registry& registry,
                                         UndoRedoSystem& undoRedo)
{
    auto* skybox = registry.TryGetComponent<Scene::SkyboxComponent>(entity);
    if (skybox == nullptr)
    {
        return;
    }

    bool removeRequested = false;
    const bool open = BeginOrderedComponentSection(entity,
                                                   registry,
                                                   ComponentSection::Skybox,
                                                   "Skybox",
                                                   true,
                                                   &removeRequested);
    if (removeRequested)
    {
        auto* cmd = new RemoveSkyboxComponentCommand();
        cmd->registry = &registry;
        cmd->entity = entity;
        undoRedo.Execute(cmd);
        RemoveComponentSectionState(entity, ComponentSection::Skybox);
        return;
    }

    if (!open)
    {
        return;
    }

    const char* modeItems[] = { "Gradient", "Cubemap" };
    i32 mode = static_cast<i32>(static_cast<u32>(skybox->mode));
    mode = std::clamp(mode, 0, 1);
    if (ImGui::Combo("Mode", &mode, modeItems, 2))
    {
        skybox->mode = static_cast<Scene::SkyboxMode>(static_cast<u32>(mode));
    }

    if (skybox->mode == Scene::SkyboxMode::Gradient)
    {
        ImGui::ColorEdit3("Top Color", &skybox->gradientTopColor.x);
        ImGui::ColorEdit3("Horizon Color", &skybox->gradientHorizonColor.x);
        ImGui::ColorEdit3("Bottom Color", &skybox->gradientBottomColor.x);
        ImGui::DragFloat("Gradient Exponent", &skybox->gradientExponent, 0.01f, 0.01f, 8.0f, "%.2f");
    }
    else
    {
        ImGui::Text("Cubemap face texture indices (bindless slots)");
        ImGui::InputScalar("+X", ImGuiDataType_U32, &skybox->cubemapTextureIndices[0]);
        ImGui::InputScalar("-X", ImGuiDataType_U32, &skybox->cubemapTextureIndices[1]);
        ImGui::InputScalar("+Y", ImGuiDataType_U32, &skybox->cubemapTextureIndices[2]);
        ImGui::InputScalar("-Y", ImGuiDataType_U32, &skybox->cubemapTextureIndices[3]);
        ImGui::InputScalar("+Z", ImGuiDataType_U32, &skybox->cubemapTextureIndices[4]);
        ImGui::InputScalar("-Z", ImGuiDataType_U32, &skybox->cubemapTextureIndices[5]);
        ImGui::ColorEdit3("Cubemap Tint", &skybox->cubemapTint.x);
        ImGui::DragFloat("Cubemap Exposure", &skybox->cubemapExposure, 0.01f, 0.0f, 16.0f, "%.2f");
    }

    ImGui::Separator();
    ImGui::ColorEdit3("Ambient Fallback Color", &skybox->ambientColor.x);
    ImGui::DragFloat("Ambient Fallback Intensity", &skybox->ambientIntensity, 0.01f, 0.0f, 8.0f, "%.2f");
}

// ── Camera ──────────────────────────────────────────────────────────────────

void InspectorPanel::DrawCameraComponent(ECS::Entity entity,
                                          ECS::Registry& registry,
                                          UndoRedoSystem& undoRedo)
{
    auto* cam = registry.TryGetComponent<Scene::CameraComponent>(entity);
    if (cam == nullptr)
    {
        return;
    }

    bool removeRequested = false;
    const bool open = BeginOrderedComponentSection(entity,
                                                   registry,
                                                   ComponentSection::Camera,
                                                   ICON_TEXT(ICON_FA_CAMERA, "Camera"),
                                                   true,
                                                   &removeRequested);
    if (removeRequested)
    {
        auto* cmd = new RemoveCameraComponentCommand();
        cmd->registry = &registry;
        cmd->entity = entity;
        undoRedo.Execute(cmd);
        RemoveComponentSectionState(entity, ComponentSection::Camera);
        return;
    }

    if (!open)
    {
        return;
    }

    f32 fovDeg = RadToDeg(cam->camera.fovY);
    if (ImGui::DragFloat("FOV (degrees)", &fovDeg, 0.5f, 1.0f, 179.0f))
    {
        cam->camera.fovY = DegToRad(fovDeg);
    }

    ImGui::DragFloat("Near Plane", &cam->camera.nearPlane, 0.01f, 0.001f, 100.0f);
    ImGui::DragFloat("Far Plane", &cam->camera.farPlane, 1.0f, 1.0f, 100000.0f);
    ImGui::Checkbox("Active", &cam->isActive);

}

void InspectorPanel::DrawAnimationPlayerComponent(ECS::Entity entity,
                                                   ECS::Registry& registry,
                                                   UndoRedoSystem& undoRedo,
                                                   const PanelDrawContext& ctx)
{
    (void)undoRedo;
    const Asset::AssetDatabase* assetDatabase = ctx.assetDatabase;

    auto* player = registry.TryGetComponent<Scene::AnimationPlayerComponent>(entity);
    if (player == nullptr)
    {
        return;
    }

    bool removeRequested = false;
    const bool open = BeginOrderedComponentSection(entity,
                                                   registry,
                                                   ComponentSection::AnimationPlayer,
                                                   "Animation Player",
                                                   true,
                                                   &removeRequested);
    if (removeRequested)
    {
        RestoreEntityBindPose(registry, entity);
        registry.RemoveComponent<Scene::AnimationPlayerComponent>(entity);
        RemoveComponentSectionState(entity, ComponentSection::AnimationPlayer);
        return;
    }

    if (!open)
    {
        return;
    }

    const Scene::SkeletalMeshComponent* skeletalMesh = registry.TryGetComponent<Scene::SkeletalMeshComponent>(entity);
    const Scene::SkeletalPoseComponent* skeletalPose = registry.TryGetComponent<Scene::SkeletalPoseComponent>(entity);
    const i32 maxBoneIndex = (skeletalMesh != nullptr
        && skeletalMesh->skeleton != nullptr
        && skeletalMesh->skeleton->BoneCount() > 0)
        ? static_cast<i32>(skeletalMesh->skeleton->BoneCount()) - 1
        : -1;

    ImGui::Checkbox("Playing", &player->playing);
    ImGui::DragFloat("Speed", &player->speed, 0.01f, -4.0f, 4.0f, "%.2f");
    ImGui::Checkbox("Freeze Bind Pose", &player->debugFreezeBindPose);
    ImGui::Checkbox("Draw Skeleton", &player->debugDrawSkeleton);

    i32 debugSoloBoneIndex = player->debugSoloBoneIndex;
    if (ImGui::InputInt("Solo Bone Index", &debugSoloBoneIndex))
    {
        debugSoloBoneIndex = std::max(debugSoloBoneIndex, -1);
        if (maxBoneIndex >= 0)
        {
            debugSoloBoneIndex = std::min(debugSoloBoneIndex, maxBoneIndex);
        }
        player->debugSoloBoneIndex = debugSoloBoneIndex;
    }
    if (maxBoneIndex >= 0)
    {
        ImGui::Text("Skeleton Bones: %d", maxBoneIndex + 1);
    }

    char assignedAnimationLabel[256] = {};
    if (!ResolveAssetDisplayName(
            assetDatabase,
            player->animationAssetId,
            assignedAnimationLabel,
            sizeof(assignedAnimationLabel)))
    {
        std::snprintf(assignedAnimationLabel, sizeof(assignedAnimationLabel), "Use Mesh Embedded Clips");
    }

    ImGui::Button("Animation Source", ImVec2(130.0f, 0.0f));
    ImGui::SameLine();
    ImGui::Button(assignedAnimationLabel, ImVec2(ImGui::GetContentRegionAvail().x, 0.0f));
    if (ImGui::BeginDragDropTarget())
    {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kAssetDragDropPayloadType))
        {
            if (payload->DataSize == sizeof(AssetDragDropPayload))
            {
                const auto* dropped = static_cast<const AssetDragDropPayload*>(payload->Data);
                if (AcceptsPayloadType(assetDatabase, *dropped, Asset::GenaAssetType::Animation))
                {
                    player->animationAssetId = dropped->assetId;
                    player->currentClip = nullptr;
                    player->nextClip = nullptr;
                    player->currentTime = 0.0f;
                    player->blendTime = 0.0f;
                    player->blendDuration = 0.0f;
                }
            }
        }
        ImGui::EndDragDropTarget();
    }

    if (DrawAssetPickerDialogButton(
            "Browse Animation Asset",
            "PickAnimationAssetPopup",
            assetDatabase,
            Asset::GenaAssetType::Animation,
            player->animationAssetId))
    {
        player->currentClip = nullptr;
        player->nextClip = nullptr;
        player->currentTime = 0.0f;
        player->blendTime = 0.0f;
        player->blendDuration = 0.0f;
    }
    ImGui::SameLine();
    if (ImGui::Button("Clear Animation Source"))
    {
        player->animationAssetId = Asset::AssetID::Invalid();
        player->currentClip = nullptr;
        player->nextClip = nullptr;
        player->currentTime = 0.0f;
        player->blendTime = 0.0f;
        player->blendDuration = 0.0f;
    }

    i32 selectedClipIndex = player->selectedClipIndex;
    if (ImGui::InputInt("Selected Clip Index", &selectedClipIndex))
    {
        player->selectedClipIndex = std::max(selectedClipIndex, 0);
    }

    ImGui::DragFloat("Time", &player->currentTime, 0.01f, 0.0f, 3600.0f, "%.3f");
    if (ImGui::Button("Restart Clip"))
    {
        player->currentTime = 0.0f;
        player->nextClip = nullptr;
        player->blendTime = 0.0f;
        player->blendDuration = 0.0f;
        player->playing = true;
    }

    const char* clipName = (player->currentClip != nullptr && !player->currentClip->name.empty())
        ? player->currentClip->name.c_str()
        : "<none>";
    ImGui::Text("Current Clip: %s", clipName);
    ImGui::Text("Blending: %s", player->IsBlending() ? "yes" : "no");

    if (ImGui::Button("Print First Bone Matrix"))
    {
        if (skeletalPose != nullptr && skeletalPose->poseValid && !skeletalPose->finalBoneMatrices.empty())
        {
            LogBoneMatrix(skeletalPose->finalBoneMatrices.front());
        }
        else
        {
            GEN_LOG_WARN(Core::Log::Category::Editor,
                "[AnimationDebug] Cannot print first bone matrix: skeletal pose is not available yet");
        }
    }

}

void InspectorPanel::DrawAnimatorComponent(ECS::Entity entity,
                                            ECS::Registry& registry,
                                            UndoRedoSystem& undoRedo,
                                            const PanelDrawContext& ctx)
{
    (void)undoRedo;
    const Asset::AssetDatabase* assetDatabase = ctx.assetDatabase;
    const char* projectRoot = ctx.projectRoot;

    auto* animator = registry.TryGetComponent<Scene::AnimatorComponent>(entity);
    if (animator == nullptr)
    {
        return;
    }

    bool removeRequested = false;
    const bool open = BeginOrderedComponentSection(entity,
                                                   registry,
                                                   ComponentSection::Animator,
                                                   "Animator",
                                                   true,
                                                   &removeRequested);
    if (removeRequested)
    {
        registry.RemoveComponent<Scene::AnimatorComponent>(entity);
        RemoveComponentSectionState(entity, ComponentSection::Animator);
        return;
    }

    if (!open)
    {
        return;
    }

    if (!registry.HasComponent<Scene::AnimationPlayerComponent>(entity))
    {
        ImGui::TextDisabled("Animator requires Animation Player output.");
        if (ImGui::Button("Add Animation Player##Animator"))
        {
            registry.AddComponent<Scene::AnimationPlayerComponent>(entity);
        }
        ImGui::Separator();
    }

    const i32 stateCount = static_cast<i32>(animator->stateMachine.states.size());
    const i32 transitionCount = static_cast<i32>(animator->stateMachine.transitions.size());
    const i32 parameterCount = static_cast<i32>(animator->parameters.size());
    ImGui::Text("States: %d  Transitions: %d  Parameters: %d", stateCount, transitionCount, parameterCount);
    ImGui::Text("Current State Index: %d", animator->currentStateIndex);
    ImGui::Text("Transitioning: %s", animator->transitioning ? "yes" : "no");

    ImGui::SeparatorText("Animator File");
    char animatorAssetLabel[192] = "<none>";
    if (animator->controllerAssetId.IsValid())
    {
        if (!ResolveAssetDisplayName(assetDatabase,
                                     animator->controllerAssetId,
                                     animatorAssetLabel,
                                     sizeof(animatorAssetLabel)))
        {
            std::snprintf(animatorAssetLabel,
                          sizeof(animatorAssetLabel),
                          "AssetID %llu:%llu",
                          static_cast<unsigned long long>(animator->controllerAssetId.high),
                          static_cast<unsigned long long>(animator->controllerAssetId.low));
        }
    }

    ImGui::SetNextItemWidth(300.0f);
    static_cast<void>(ImGui::InputText("Animator Asset##Animator",
                                       animatorAssetLabel,
                                       sizeof(animatorAssetLabel),
                                       ImGuiInputTextFlags_ReadOnly));
    if (ImGui::BeginDragDropTarget())
    {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kAssetDragDropPayloadType))
        {
            if (payload->DataSize == sizeof(AssetDragDropPayload))
            {
                const auto* dropped = static_cast<const AssetDragDropPayload*>(payload->Data);
                if (AcceptsPayloadType(assetDatabase, *dropped, Asset::GenaAssetType::Animator))
                {
                    animator->controllerAssetId = dropped->assetId;
                    static_cast<void>(Scene::HydrateAnimatorFromControllerAsset(assetDatabase,
                                                                               projectRoot,
                                                                               *animator,
                                                                               false));
                }
            }
        }
        ImGui::EndDragDropTarget();
    }

    ImGui::SameLine();
    if (ImGui::Button("Clear##AnimatorAsset"))
    {
        animator->controllerAssetId = Asset::AssetID::Invalid();
    }

    i32 defaultStateIndex = animator->stateMachine.defaultStateIndex;
    if (ImGui::InputInt("Default State Index", &defaultStateIndex))
    {
        if (stateCount <= 0)
        {
            animator->stateMachine.defaultStateIndex = 0;
        }
        else
        {
            animator->stateMachine.defaultStateIndex = std::clamp(defaultStateIndex, 0, stateCount - 1);
        }
    }

    if (ImGui::Button("Reset Runtime State##Animator"))
    {
        animator->initialized = false;
        animator->transitioning = false;
        animator->stateTime = 0.0f;
        animator->transitionTime = 0.0f;
        animator->transitionDuration = 0.0f;
        animator->currentStateIndex = -1;
        animator->sourceStateIndex = -1;
        animator->targetStateIndex = -1;
    }

    if (ImGui::CollapsingHeader("Parameters##AnimatorInspector", ImGuiTreeNodeFlags_DefaultOpen))
    {
        auto buildUniqueParameterName = [&]()
        {
            i32 suffix = static_cast<i32>(animator->parameters.size());
            while (true)
            {
                char candidate[64]{};
                std::snprintf(candidate, sizeof(candidate), "Param%d", suffix);
                bool found = false;
                for (const Scene::AnimatorParameter& parameter : animator->parameters)
                {
                    if (parameter.name == candidate)
                    {
                        found = true;
                        break;
                    }
                }
                if (!found)
                {
                    return std::string(candidate);
                }
                ++suffix;
            }
        };

        i32 parameterToRemove = -1;
        for (i32 i = 0; i < static_cast<i32>(animator->parameters.size()); ++i)
        {
            Scene::AnimatorParameter& parameter = animator->parameters[static_cast<usize>(i)];
            ImGui::PushID(i);

            const char* typeLabel = "Float";
            switch (parameter.type)
            {
                case Scene::AnimatorParameterType::Float: typeLabel = "Float"; break;
                case Scene::AnimatorParameterType::Int: typeLabel = "Int"; break;
                case Scene::AnimatorParameterType::Bool: typeLabel = "Bool"; break;
                case Scene::AnimatorParameterType::Trigger: typeLabel = "Trigger"; break;
                default: break;
            }

            char headerLabel[160]{};
            std::snprintf(headerLabel,
                          sizeof(headerLabel),
                          "%s (%s)",
                          parameter.name.empty() ? "<unnamed>" : parameter.name.c_str(),
                          typeLabel);

            if (ImGui::TreeNodeEx("##AnimatorInspectorParameterNode", ImGuiTreeNodeFlags_None, "%s", headerLabel))
            {
                char nameBuffer[128]{};
                std::snprintf(nameBuffer, sizeof(nameBuffer), "%s", parameter.name.c_str());
                if (ImGui::InputText("Name", nameBuffer, sizeof(nameBuffer)))
                {
                    parameter.name = nameBuffer;
                }

                int type = static_cast<int>(parameter.type);
                if (ImGui::Combo("Type", &type, "Float\0Int\0Bool\0Trigger\0"))
                {
                    parameter.type = static_cast<Scene::AnimatorParameterType>(std::clamp(type, 0, 3));
                }

                switch (parameter.type)
                {
                    case Scene::AnimatorParameterType::Float:
                        ImGui::DragFloat("Float Value", &parameter.floatValue, 0.01f, -10000.0f, 10000.0f, "%.3f");
                        break;
                    case Scene::AnimatorParameterType::Int:
                        ImGui::InputInt("Int Value", &parameter.intValue);
                        break;
                    case Scene::AnimatorParameterType::Bool:
                        ImGui::Checkbox("Bool Value", &parameter.boolValue);
                        break;
                    case Scene::AnimatorParameterType::Trigger:
                        ImGui::Checkbox("Armed", &parameter.triggerArmed);
                        ImGui::SameLine();
                        if (ImGui::Button("Fire"))
                        {
                            parameter.triggerArmed = true;
                        }
                        break;
                    default:
                        break;
                }

                if (ImGui::Button("Remove Parameter##Animator"))
                {
                    parameterToRemove = i;
                }

                ImGui::TreePop();
            }

            ImGui::PopID();
        }

        if (parameterToRemove >= 0)
        {
            animator->parameters.erase(animator->parameters.begin() + parameterToRemove);
        }

        if (ImGui::Button("Add Parameter##Animator"))
        {
            Scene::AnimatorParameter parameter{};
            parameter.name = buildUniqueParameterName();
            parameter.type = Scene::AnimatorParameterType::Float;
            animator->parameters.push_back(static_cast<Scene::AnimatorParameter&&>(parameter));
        }
    }

}

void InspectorPanel::DrawCharacterControllerComponent(ECS::Entity entity,
                                                      ECS::Registry& registry,
                                                      UndoRedoSystem& undoRedo)
{
    (void)undoRedo;

    auto* controller = registry.TryGetComponent<Gameplay::CharacterControllerComponent>(entity);
    if (controller == nullptr)
    {
        return;
    }

    bool removeRequested = false;
    const bool open = BeginOrderedComponentSection(entity,
                                                   registry,
                                                   ComponentSection::CharacterController,
                                                   ICON_TEXT(ICON_FA_USER, "Character Controller"),
                                                   true,
                                                   &removeRequested);
    if (removeRequested)
    {
        if (registry.HasComponent<Gameplay::CharacterControllerComponent>(entity))
        {
            registry.RemoveComponent<Gameplay::CharacterControllerComponent>(entity);
        }
        RemoveComponentSectionState(entity, ComponentSection::CharacterController);
        return;
    }

    if (!open)
    {
        return;
    }

    auto* collider = registry.TryGetComponent<Physics::ColliderComponent>(entity);
    if (collider == nullptr)
    {
        ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.25f, 1.0f), "Requires ColliderComponent (Capsule)");
        if (ImGui::Button("Add Capsule Collider"))
        {
            Physics::ColliderComponent newCollider{};
            newCollider.type = Physics::ColliderType::Capsule;
            newCollider.radius = 0.4f;
            newCollider.height = 1.8f;
            newCollider.isTrigger = false;
            registry.AddComponent<Physics::ColliderComponent>(entity, newCollider);
        }
        return;
    }

    if (collider->type != Physics::ColliderType::Capsule)
    {
        ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.25f, 1.0f), "Character Controller requires Capsule collider type");
        if (ImGui::Button("Convert Collider To Capsule"))
        {
            collider->type = Physics::ColliderType::Capsule;
            collider->radius = std::max(collider->radius, 0.4f);
            collider->height = std::max(collider->height, 1.8f);
            collider->isTrigger = false;
            collider->dirty = true;
        }
    }

    ImGui::DragFloat("Move Speed", &controller->moveSpeed, 0.05f, 0.0f, 50.0f, "%.2f");
    ImGui::DragFloat("Jump Velocity", &controller->jumpVelocity, 0.05f, 0.0f, 50.0f, "%.2f");
    ImGui::DragFloat("Gravity", &controller->gravity, 0.05f, 0.0f, 100.0f, "%.2f");
    ImGui::DragFloat("Look Sensitivity", &controller->lookSensitivity, 0.00005f, 0.0f, 0.01f, "%.5f");
    ImGui::DragFloat("Look Pitch Limit (deg)", &controller->lookPitchLimitDegrees, 0.1f, 1.0f, 89.0f, "%.1f");

    ImGui::Text("Velocity: (%.2f, %.2f, %.2f)",
                controller->velocity.x,
                controller->velocity.y,
                controller->velocity.z);
    ImGui::Checkbox("Grounded", &controller->grounded);

    controller->moveSpeed = std::max(controller->moveSpeed, 0.0f);
    controller->jumpVelocity = std::max(controller->jumpVelocity, 0.0f);
    controller->gravity = std::max(controller->gravity, 0.0f);
    controller->lookSensitivity = std::max(controller->lookSensitivity, 0.0f);
    controller->lookPitchLimitDegrees = std::clamp(controller->lookPitchLimitDegrees, 1.0f, 89.0f);

}

void InspectorPanel::DrawOrbitCameraComponent(ECS::Entity entity,
                                              ECS::Registry& registry,
                                              UndoRedoSystem& undoRedo)
{
    (void)undoRedo;

    auto* orbit = registry.TryGetComponent<Gameplay::OrbitCameraComponent>(entity);
    if (orbit == nullptr)
    {
        return;
    }

    bool removeRequested = false;
    const bool open = BeginOrderedComponentSection(entity,
                                                   registry,
                                                   ComponentSection::OrbitCamera,
                                                   "Orbit Camera",
                                                   true,
                                                   &removeRequested);
    if (removeRequested)
    {
        if (registry.HasComponent<Gameplay::OrbitCameraComponent>(entity))
        {
            registry.RemoveComponent<Gameplay::OrbitCameraComponent>(entity);
        }
        RemoveComponentSectionState(entity, ComponentSection::OrbitCamera);
        return;
    }

    if (!open)
    {
        return;
    }

    i32 targetIndex = orbit->target.IsValid() ? static_cast<i32>(orbit->target.index) : -1;
    i32 targetGeneration = orbit->target.IsValid() ? static_cast<i32>(orbit->target.generation) : 0;
    bool targetEdited = false;
    targetEdited |= ImGui::InputInt("Target Entity Index", &targetIndex);
    targetEdited |= ImGui::InputInt("Target Entity Generation", &targetGeneration);
    if (targetEdited)
    {
        if (targetIndex < 0)
        {
            orbit->target = ECS::Entity::Invalid();
        }
        else
        {
            orbit->target.index = static_cast<u32>(targetIndex);
            orbit->target.generation = static_cast<u32>(std::max(targetGeneration, 0));
        }
    }

    if (orbit->target.IsValid() && !registry.IsAlive(orbit->target))
    {
        ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.2f, 1.0f), "Target entity handle is not currently alive");
    }

    if (auto* tx = registry.TryGetComponent<Scene::TransformComponent>(entity);
        tx != nullptr && tx->parent.IsValid() && registry.IsAlive(tx->parent))
    {
        if (ImGui::Button("Use Parent As Target"))
        {
            orbit->target = tx->parent;
        }
        ImGui::SameLine();
    }
    if (ImGui::Button("Clear Target"))
    {
        orbit->target = ECS::Entity::Invalid();
    }

    ImGui::DragFloat("Distance", &orbit->distance, 0.05f, 0.0f, 100.0f, "%.2f");

    ImGui::DragFloat("Yaw", &orbit->yaw, 0.5f, -100000.0f, 100000.0f, "%.2f");
    ImGui::DragFloat("Pitch", &orbit->pitch, 0.5f, -89.0f, 89.0f, "%.2f");
    ImGui::DragFloat("Min Pitch", &orbit->minPitch, 0.5f, -89.0f, 89.0f, "%.2f");
    ImGui::DragFloat("Max Pitch", &orbit->maxPitch, 0.5f, -89.0f, 89.0f, "%.2f");

    ImGui::Checkbox("Enable Collision", &orbit->enableCollision);
    ImGui::Checkbox("Enable Lag", &orbit->enableLag);
    ImGui::DragFloat("Lag Speed", &orbit->lagSpeed, 0.1f, 0.0f, 100.0f, "%.2f");
    ImGui::DragFloat("Look Smoothing", &orbit->lookSmoothingSharpness, 0.1f, 0.0f, 100.0f, "%.2f");

    orbit->distance = std::max(orbit->distance, 0.0f);

    orbit->minPitch = std::clamp(orbit->minPitch, -89.0f, 89.0f);
    orbit->maxPitch = std::clamp(orbit->maxPitch, orbit->minPitch, 89.0f);
    orbit->pitch = std::clamp(orbit->pitch, orbit->minPitch, orbit->maxPitch);
    orbit->lagSpeed = std::max(orbit->lagSpeed, 0.0f);
    orbit->lookSmoothingSharpness = std::max(orbit->lookSmoothingSharpness, 0.0f);

    ImGui::Text("Current Position: (%.2f, %.2f, %.2f)",
                orbit->currentPosition.x,
                orbit->currentPosition.y,
                orbit->currentPosition.z);

}

void InspectorPanel::DrawPhysicsBodyComponent(ECS::Entity entity,
                                              ECS::Registry& registry,
                                              UndoRedoSystem& undoRedo)
{
    (void)undoRedo;

    auto* body = registry.TryGetComponent<Physics::PhysicsBodyComponent>(entity);
    if (body == nullptr)
    {
        return;
    }

    bool removeRequested = false;
    const bool open = BeginOrderedComponentSection(entity,
                                                   registry,
                                                   ComponentSection::PhysicsBody,
                                                   "Physics Body",
                                                   true,
                                                   &removeRequested);
    if (removeRequested)
    {
        if (registry.HasComponent<Physics::PhysicsBodyComponent>(entity))
        {
            registry.RemoveComponent<Physics::PhysicsBodyComponent>(entity);
        }
        RemoveComponentSectionState(entity, ComponentSection::PhysicsBody);
        return;
    }

    if (!open)
    {
        return;
    }

    const bool hasCollider = registry.HasComponent<Physics::ColliderComponent>(entity);
    if (!hasCollider)
    {
        ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.25f, 1.0f), "Requires ColliderComponent");
    }

    bool changed = false;
    const char* bodyTypeNames[] = { "Static", "Dynamic", "Kinematic" };
    const char* interpolationNames[] = { "None", "Interpolate", "Extrapolate" };
    i32 bodyTypeIndex = static_cast<i32>(body->bodyType);
    bodyTypeIndex = std::clamp(bodyTypeIndex, 0, 2);
    if (ImGui::Combo("Body Type", &bodyTypeIndex, bodyTypeNames, 3))
    {
        body->bodyType = static_cast<Physics::BodyType>(bodyTypeIndex);
        changed = true;
    }

    i32 interpolationIndex = static_cast<i32>(body->interpolation);
    interpolationIndex = std::clamp(interpolationIndex, 0, 2);
    if (ImGui::Combo("Interpolation", &interpolationIndex, interpolationNames, 3))
    {
        body->interpolation = static_cast<Physics::BodyInterpolation>(interpolationIndex);
        body->interpolationStateInitialized = false;
        body->presentationApplied = false;
        changed = true;
    }

    changed |= ImGui::Checkbox("Use Gravity", &body->useGravity);

    if (body->bodyType != Physics::BodyType::Dynamic)
    {
        ImGui::BeginDisabled();
    }

    changed |= ImGui::DragFloat("Mass", &body->mass, 0.05f, 0.001f, 100000.0f, "%.3f");
    changed |= ImGui::DragFloat("Friction", &body->friction, 0.01f, 0.0f, 2.0f, "%.3f");
    changed |= ImGui::DragFloat("Linear Damping", &body->linearDamping, 0.001f, 0.0f, 10.0f, "%.3f");
    changed |= ImGui::DragFloat("Angular Damping", &body->angularDamping, 0.001f, 0.0f, 10.0f, "%.3f");
    changed |= ImGui::DragFloat3("Velocity", &body->velocity.x, 0.01f, -10000.0f, 10000.0f, "%.3f");
    changed |= ImGui::DragFloat3("Angular Velocity", &body->angularVelocity.x, 0.01f, -10000.0f, 10000.0f, "%.3f");

    if (body->bodyType != Physics::BodyType::Dynamic)
    {
        ImGui::EndDisabled();
    }

    body->mass = std::max(body->mass, 0.0f);
    body->friction = std::max(body->friction, 0.0f);
    body->linearDamping = std::max(body->linearDamping, 0.0f);
    body->angularDamping = std::max(body->angularDamping, 0.0f);

    Physics::UpdateInverseMass(*body);
    ImGui::Text("Inverse Mass: %.6f", body->inverseMass);

    if (changed && body->bodyType != Physics::BodyType::Dynamic)
    {
        body->velocity = glm::vec3(0.0f);
        body->angularVelocity = glm::vec3(0.0f);
        body->isSleeping = false;
        body->sleepTimer = 0.0f;
    }

}

void InspectorPanel::DrawGameplayTagSetComponent(ECS::Entity entity,
                                                 ECS::Registry& registry,
                                                 UndoRedoSystem& undoRedo,
                                                 bool includeHeader)
{
    (void)undoRedo;

    auto* tagSet = registry.TryGetComponent<Gameplay::GameplayTagSetComponent>(entity);
    if (tagSet == nullptr)
    {
        return;
    }

    if (includeHeader && !ImGui::CollapsingHeader("Gameplay Tag Set", ImGuiTreeNodeFlags_DefaultOpen))
    {
        return;
    }

    if (!includeHeader)
    {
        ImGui::TextUnformatted("Tags");
    }

    Gameplay::GameplayTagRegistry& tagRegistry = Gameplay::GameplayTagRegistry::Get();
    static char newTagName[128] = {};

    ImGui::InputTextWithHint("New Tag Name", "Character.Player", newTagName, sizeof(newTagName));
    ImGui::SameLine();
    if (ImGui::Button("Register + Add"))
    {
        const Gameplay::GameplayTag newTag = tagRegistry.Register(newTagName);
        if (newTag.IsValid())
        {
            static_cast<void>(tagSet->AddTag(newTag));
            newTagName[0] = '\0';
        }
    }

    u32 tagCount = std::min(tagSet->tagCount, Gameplay::GameplayTagSetComponent::kMaxTags);
    for (u32 i = 0; i < tagCount; ++i)
    {
        ImGui::PushID(static_cast<int>(i));

        static_cast<void>(DrawGameplayTagSelector("Tag", tagSet->tags[i]));
        ImGui::SameLine();
        if (ImGui::Button("Remove"))
        {
            const u32 last = tagSet->tagCount - 1u;
            tagSet->tags[i] = tagSet->tags[last];
            tagSet->tags[last] = Gameplay::GameplayTag{};
            --tagSet->tagCount;
            ImGui::PopID();
            break;
        }
        ImGui::PopID();
    }

    if (tagSet->tagCount < Gameplay::GameplayTagSetComponent::kMaxTags)
    {
        if (ImGui::Button("Add Tag"))
        {
            tagSet->tags[tagSet->tagCount++] = Gameplay::GameplayTag{};
        }
    }

    ImGui::Spacing();
    if (ImGui::Button("Remove Component##GameplayTagSet"))
    {
        registry.RemoveComponent<Gameplay::GameplayTagSetComponent>(entity);
        return;
    }
}

void InspectorPanel::DrawAbilityComponent(ECS::Entity entity,
                                          ECS::Registry& registry,
                                          UndoRedoSystem& undoRedo)
{
    (void)undoRedo;

    auto* ability = registry.TryGetComponent<Gameplay::AbilityComponent>(entity);
    if (ability == nullptr)
    {
        return;
    }

    bool removeRequested = false;
    const bool open = BeginOrderedComponentSection(entity,
                                                   registry,
                                                   ComponentSection::Ability,
                                                   "Ability",
                                                   true,
                                                   &removeRequested);
    if (removeRequested)
    {
        registry.RemoveComponent<Gameplay::AbilityComponent>(entity);
        RemoveComponentSectionState(entity, ComponentSection::Ability);
        return;
    }

    if (!open)
    {
        return;
    }

    ImGui::Checkbox("Enabled", &ability->enabled);

    i32 slotCount = static_cast<i32>(ability->slotCount);
    if (ImGui::InputInt("Slot Count", &slotCount))
    {
        slotCount = std::clamp(slotCount, 0, static_cast<i32>(Gameplay::AbilityComponent::kMaxAbilities));
        ability->slotCount = static_cast<u32>(slotCount);
    }

    const u32 clampedCount = std::min(ability->slotCount, Gameplay::AbilityComponent::kMaxAbilities);
    for (u32 i = 0; i < clampedCount; ++i)
    {
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::CollapsingHeader("Slot", ImGuiTreeNodeFlags_DefaultOpen))
        {
            Gameplay::AbilitySlot& slot = ability->slots[i];
            const Gameplay::AbilityRuntimeState& runtime = ability->runtime[i];

            u64 abilityTagHash = slot.abilityTag.GetHash();
            if (ImGui::InputScalar("Ability Tag Hash", ImGuiDataType_U64, &abilityTagHash))
            {
                slot.abilityTag = StringId::FromHash(abilityTagHash);
            }

            u64 inputActionHash = slot.inputAction.GetHash();
            if (ImGui::InputScalar("Input Action Hash", ImGuiDataType_U64, &inputActionHash))
            {
                slot.inputAction = StringId::FromHash(inputActionHash);
            }

            ImGui::DragFloat("Cooldown", &slot.cooldownSeconds, 0.01f, 0.0f, 60.0f, "%.2f");
            ImGui::DragFloat("Duration", &slot.durationSeconds, 0.01f, 0.0f, 60.0f, "%.2f");
            ImGui::Checkbox("Activate On Pressed", &slot.activateOnPressed);
            ImGui::Checkbox("Activate On Held", &slot.activateOnHeld);
            ImGui::Checkbox("End On Release", &slot.endOnRelease);
            ImGui::Checkbox("Auto Activate On BeginPlay", &slot.autoActivateOnBeginPlay);

            static_cast<void>(DrawGameplayTagSelector("Required Tag", slot.requiredTag));
            static_cast<void>(DrawGameplayTagSelector("Blocked Tag", slot.blockedTag));
            static_cast<void>(DrawGameplayTagSelector("Grant Tag While Active", slot.grantTagWhileActive));

            ImGui::Text("Runtime Active: %s", runtime.active ? "yes" : "no");
            ImGui::Text("Runtime Elapsed: %.2f", runtime.activeElapsed);
            ImGui::Text("Runtime Cooldown: %.2f", runtime.cooldownRemaining);
        }
        ImGui::PopID();
    }

}

void InspectorPanel::DrawParticleSystemComponent(ECS::Entity entity,
                                                  ECS::Registry& registry,
                                                  UndoRedoSystem& undoRedo,
                                                  const PanelDrawContext& ctx)
{
    (void)undoRedo;
    const Asset::AssetDatabase* assetDatabase = ctx.assetDatabase;

    auto* particle = registry.TryGetComponent<Scene::ParticleSystemComponent>(entity);
    if (particle == nullptr)
    {
        return;
    }

    bool removeRequested = false;
    const bool open = BeginOrderedComponentSection(entity,
                                                   registry,
                                                   ComponentSection::ParticleSystem,
                                                   "Particle System",
                                                   true,
                                                   &removeRequested);
    if (removeRequested)
    {
        registry.RemoveComponent<Scene::ParticleSystemComponent>(entity);
        RemoveComponentSectionState(entity, ComponentSection::ParticleSystem);
        return;
    }

    if (!open)
    {
        return;
    }

    if (ImGui::CollapsingHeader("Simulation", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::Checkbox("Playing", &particle->playing);
        ImGui::Checkbox("Looping", &particle->looping);
        ImGui::Checkbox("World Space", &particle->worldSpace);

        i32 maxParticles = static_cast<i32>(particle->maxParticles);
        if (ImGui::InputInt("Max Particles", &maxParticles))
        {
            maxParticles = std::clamp(maxParticles, 1, 1000000);
            particle->maxParticles = static_cast<u32>(maxParticles);
        }

        ImGui::DragFloat("Emission Rate", &particle->emissionRate, 0.1f, 0.0f, 100000.0f, "%.2f");
        ImGui::DragFloat("Duration", &particle->duration, 0.05f, 0.0f, 600.0f, "%.2f");
        ImGui::DragFloat("Lifetime Min", &particle->lifetimeMin, 0.01f, 0.001f, 60.0f, "%.3f");
        ImGui::DragFloat("Lifetime Max", &particle->lifetimeMax, 0.01f, 0.001f, 60.0f, "%.3f");
        ImGui::DragFloat("Start Speed", &particle->startSpeed, 0.05f, 0.0f, 500.0f, "%.2f");
        ImGui::DragFloat("Speed Randomness", &particle->speedRandomness, 0.01f, 0.0f, 100.0f, "%.3f");
        ImGui::DragFloat3("Gravity", &particle->gravity.x, 0.05f, -100.0f, 100.0f, "%.2f");
    }

    if (ImGui::CollapsingHeader("Appearance", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::ColorEdit4("Start Color", &particle->startColor.x);
        ImGui::ColorEdit4("End Color", &particle->endColor.x);
        ImGui::DragFloat("Start Size", &particle->startSize, 0.005f, 0.0f, 100.0f, "%.3f");
        ImGui::DragFloat("End Size", &particle->endSize, 0.005f, 0.0f, 100.0f, "%.3f");
    }

    if (ImGui::CollapsingHeader("Shape", ImGuiTreeNodeFlags_DefaultOpen))
    {
        static const char* kParticleShapeNames[] = { "Cone", "Sphere", "Box", "Cylinder", "Hemisphere" };
        i32 shapeType = static_cast<i32>(particle->shapeType);
        shapeType = std::clamp(shapeType, 0, 4);
        if (ImGui::Combo("Shape Type", &shapeType, kParticleShapeNames, 5))
        {
            particle->shapeType = static_cast<Scene::ParticleShapeType>(shapeType);
        }

        switch (particle->shapeType)
        {
            case Scene::ParticleShapeType::Cone:
                ImGui::DragFloat("Cone Radius", &particle->coneRadius, 0.01f, 0.001f, 100.0f, "%.3f");
                ImGui::DragFloat("Cone Length", &particle->coneLength, 0.01f, 0.001f, 100.0f, "%.3f");
                ImGui::DragFloat("Cone Angle", &particle->coneAngleDegrees, 0.25f, 0.0f, 89.0f, "%.2f deg");
                ImGui::Checkbox("Cone Emit From Volume", &particle->coneEmitFromVolume);
                break;
            case Scene::ParticleShapeType::Sphere:
                ImGui::DragFloat("Sphere Radius", &particle->sphereRadius, 0.01f, 0.001f, 100.0f, "%.3f");
                ImGui::Checkbox("Sphere Emit From Volume", &particle->sphereEmitFromVolume);
                break;
            case Scene::ParticleShapeType::Box:
                ImGui::DragFloat3("Box Extents", &particle->boxExtents.x, 0.01f, 0.0f, 100.0f, "%.3f");
                break;
            case Scene::ParticleShapeType::Cylinder:
                ImGui::DragFloat("Cylinder Radius", &particle->cylinderRadius, 0.01f, 0.001f, 100.0f, "%.3f");
                ImGui::DragFloat("Cylinder Height", &particle->cylinderHeight, 0.01f, 0.001f, 100.0f, "%.3f");
                ImGui::Checkbox("Cylinder Emit From Volume", &particle->cylinderEmitFromVolume);
                break;
            case Scene::ParticleShapeType::Hemisphere:
                ImGui::DragFloat("Hemisphere Radius", &particle->hemisphereRadius, 0.01f, 0.001f, 100.0f, "%.3f");
                ImGui::Checkbox("Hemisphere Emit From Volume", &particle->hemisphereEmitFromVolume);
                break;
            default:
                break;
        }
    }

    if (ImGui::CollapsingHeader("Renderer", ImGuiTreeNodeFlags_DefaultOpen))
    {
        static const char* kParticleRenderNames[] = { "Billboard", "Mesh" };
        i32 renderType = static_cast<i32>(particle->renderType);
        renderType = std::clamp(renderType, 0, 1);
        if (ImGui::Combo("Render Type", &renderType, kParticleRenderNames, 2))
        {
            particle->renderType = static_cast<Scene::ParticleRenderType>(renderType);
        }

        if (particle->renderType == Scene::ParticleRenderType::Mesh)
        {
            i32 geometryType = static_cast<i32>(particle->meshGeometryType);
            geometryType = std::clamp(geometryType, 0, static_cast<i32>(kGeometryCount) - 1);
            if (ImGui::Combo("Mesh Primitive", &geometryType, kGeometryNames, static_cast<i32>(kGeometryCount)))
            {
                particle->meshGeometryType = static_cast<Scene::MeshGeometryType>(geometryType);
            }
        }
        else
        {
            char assignedLabel[256] = {};
            if (!ResolveAssetDisplayName(
                    assetDatabase,
                    particle->spriteMaterialAssetId,
                    assignedLabel,
                    sizeof(assignedLabel)))
            {
                std::snprintf(assignedLabel, sizeof(assignedLabel), "Drop Sprite Material Here");
            }

            ImGui::Button("Sprite Material", ImVec2(120.0f, 0.0f));
            ImGui::SameLine();
            ImGui::Button(assignedLabel, ImVec2(ImGui::GetContentRegionAvail().x, 0.0f));
            if (ImGui::BeginDragDropTarget())
            {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kAssetDragDropPayloadType))
                {
                    if (payload->DataSize == sizeof(AssetDragDropPayload))
                    {
                        const auto* dropped = static_cast<const AssetDragDropPayload*>(payload->Data);
                        if (AcceptsPayloadType(assetDatabase, *dropped, Asset::GenaAssetType::Material))
                        {
                            particle->spriteMaterialAssetId = dropped->assetId;
                        }
                    }
                }
                ImGui::EndDragDropTarget();
            }

            if (DrawAssetPickerDialogButton(
                    "Browse Sprite Material",
                    "PickParticleSpriteMaterialPopup",
                    assetDatabase,
                    Asset::GenaAssetType::Material,
                    particle->spriteMaterialAssetId))
            {
            }
            ImGui::SameLine();
            if (ImGui::Button("Clear Sprite Material"))
            {
                particle->spriteMaterialAssetId = Asset::AssetID::Invalid();
            }
        }
    }

    if (ImGui::CollapsingHeader("Advanced"))
    {
        i32 randomSeed = static_cast<i32>(particle->randomSeed);
        if (ImGui::InputInt("Random Seed", &randomSeed))
        {
            randomSeed = std::max(randomSeed, 0);
            particle->randomSeed = static_cast<u32>(randomSeed);
        }
    }

    particle->maxParticles = std::max(particle->maxParticles, 1u);
    particle->emissionRate = std::max(particle->emissionRate, 0.0f);
    particle->duration = std::max(particle->duration, 0.0f);
    particle->lifetimeMin = std::max(particle->lifetimeMin, 0.001f);
    particle->lifetimeMax = std::max(particle->lifetimeMax, particle->lifetimeMin);
    particle->startSpeed = std::max(particle->startSpeed, 0.0f);
    particle->speedRandomness = std::max(particle->speedRandomness, 0.0f);
    particle->startSize = std::max(particle->startSize, 0.0f);
    particle->endSize = std::max(particle->endSize, 0.0f);

    particle->coneRadius = std::max(particle->coneRadius, 0.001f);
    particle->coneLength = std::max(particle->coneLength, 0.001f);
    particle->coneAngleDegrees = std::max(0.0f, std::min(particle->coneAngleDegrees, 89.0f));
    particle->sphereRadius = std::max(particle->sphereRadius, 0.001f);
    particle->boxExtents.x = std::max(particle->boxExtents.x, 0.0f);
    particle->boxExtents.y = std::max(particle->boxExtents.y, 0.0f);
    particle->boxExtents.z = std::max(particle->boxExtents.z, 0.0f);
    particle->cylinderRadius = std::max(particle->cylinderRadius, 0.001f);
    particle->cylinderHeight = std::max(particle->cylinderHeight, 0.001f);
    particle->hemisphereRadius = std::max(particle->hemisphereRadius, 0.001f);

    if (static_cast<u32>(particle->shapeType) > static_cast<u32>(Scene::ParticleShapeType::Hemisphere))
    {
        particle->shapeType = Scene::ParticleShapeType::Cone;
    }
    if (static_cast<u32>(particle->renderType) > static_cast<u32>(Scene::ParticleRenderType::Mesh))
    {
        particle->renderType = Scene::ParticleRenderType::Billboard;
    }
    if (static_cast<u32>(particle->meshGeometryType) > static_cast<u32>(Scene::MeshGeometryType::Capsule))
    {
        particle->meshGeometryType = Scene::MeshGeometryType::Sphere;
    }

}

void InspectorPanel::DrawScriptComponent(ECS::Entity entity,
                                          ECS::Registry& registry,
                                          UndoRedoSystem& undoRedo,
                                          const PanelDrawContext& ctx)
{
    (void)undoRedo;
    const Asset::AssetDatabase* assetDatabase = ctx.assetDatabase;
    const char* projectRoot = ctx.projectRoot;

    auto* script = registry.TryGetComponent<Gameplay::ScriptComponent>(entity);
    if (script == nullptr)
    {
        return;
    }

    bool removeRequested = false;
    const bool open = BeginOrderedComponentSection(entity,
                                                   registry,
                                                   ComponentSection::Script,
                                                   "Script",
                                                   true,
                                                   &removeRequested);
    if (removeRequested)
    {
        registry.RemoveComponent<Gameplay::ScriptComponent>(entity);
        RemoveComponentSectionState(entity, ComponentSection::Script);
        return;
    }

    if (!open)
    {
        return;
    }

    auto resetRuntimeState = [&](Gameplay::ScriptComponent::ScriptInstance& scriptSlot)
    {
        scriptSlot.chunkRef = Gameplay::ScriptComponent::kLuaNoRef;
        scriptSlot.onCreateRef = Gameplay::ScriptComponent::kLuaNoRef;
        scriptSlot.onUpdateRef = Gameplay::ScriptComponent::kLuaNoRef;
        scriptSlot.onEventRef = Gameplay::ScriptComponent::kLuaNoRef;
        scriptSlot.stateRef = Gameplay::ScriptComponent::kLuaNoRef;
        scriptSlot.lastWriteTimeToken = 0;
        scriptSlot.loaded = false;
        scriptSlot.createdCalled = false;
    };

    if (ImGui::Button("Add Script"))
    {
        script->scripts.emplace_back();
    }

    if (script->scripts.empty())
    {
        ImGui::TextDisabled("No scripts assigned.");
    }

    bool removedAnyScript = false;
    for (usize scriptIndex = 0; scriptIndex < script->scripts.size(); ++scriptIndex)
    {
        Gameplay::ScriptComponent::ScriptInstance& scriptSlot = script->scripts[scriptIndex];

        ImGui::PushID(static_cast<int>(scriptIndex));
        ImGui::Separator();

        std::string scriptHeader = "Script " + std::to_string(static_cast<unsigned int>(scriptIndex + 1u));
        if (!scriptSlot.scriptPath.empty())
        {
            const std::string scriptFileName = std::filesystem::path(scriptSlot.scriptPath).filename().string();
            if (!scriptFileName.empty())
            {
                scriptHeader += " - ";
                scriptHeader += scriptFileName;
            }
        }
        else
        {
            scriptHeader += " - <unassigned>";
        }

        const ImGuiTreeNodeFlags scriptHeaderFlags =
            (scriptIndex == 0) ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None;
        if (!ImGui::CollapsingHeader(scriptHeader.c_str(), scriptHeaderFlags))
        {
            ImGui::PopID();
            continue;
        }

        char scriptPathBuffer[1024] = {};
        std::snprintf(scriptPathBuffer, sizeof(scriptPathBuffer), "%s", scriptSlot.scriptPath.c_str());
        NormalizePathSlashes(scriptPathBuffer);
        ImGui::InputText("Path", scriptPathBuffer, sizeof(scriptPathBuffer), ImGuiInputTextFlags_ReadOnly);

        auto tryAssignScriptPath = [&](const char* candidatePath) -> bool
        {
            if (candidatePath == nullptr || candidatePath[0] == '\0' || !IsLuaFilePath(candidatePath))
            {
                return false;
            }

            if (!scriptSlot.scriptPath.empty())
            {
                return false;
            }

            char relativePath[1024] = {};
            if (IsAbsolutePath(candidatePath) && TryMakeProjectRelativePath(projectRoot,
                                                                            candidatePath,
                                                                            relativePath,
                                                                            sizeof(relativePath)))
            {
                scriptSlot.scriptPath = relativePath;
            }
            else
            {
                scriptSlot.scriptPath = candidatePath;
                for (char& c : scriptSlot.scriptPath)
                {
                    if (c == '\\')
                    {
                        c = '/';
                    }
                }
            }

            resetRuntimeState(scriptSlot);
            scriptSlot.numericState.clear();
            scriptSlot.privateNumericState.clear();
            scriptSlot.publicAnimatorAssets.clear();
            scriptSlot.editorVariablesDiscovered = false;
            return true;
        };

        const char* dropLabel = scriptSlot.scriptPath.empty()
            ? "Drop .lua asset from Asset Browser"
            : "Script already assigned";
        ImGui::Button(dropLabel, ImVec2(ImGui::GetContentRegionAvail().x, 28.0f));
        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kAssetDragDropPayloadType))
            {
                if (payload->DataSize == sizeof(AssetDragDropPayload))
                {
                    const auto* dropped = static_cast<const AssetDragDropPayload*>(payload->Data);

                    const char* droppedPath = nullptr;
                    if (assetDatabase != nullptr && dropped->assetId.IsValid())
                    {
                        if (const Asset::AssetDescriptor* descriptor = assetDatabase->FindByID(dropped->assetId))
                        {
                            if (descriptor->sourcePath[0] != '\0')
                            {
                                droppedPath = descriptor->sourcePath;
                            }
                        }
                    }

                    if (droppedPath == nullptr && dropped->runtimePath[0] != '\0')
                    {
                        droppedPath = dropped->runtimePath;
                    }

                    if (droppedPath != nullptr && IsLuaFilePath(droppedPath))
                    {
                        static_cast<void>(tryAssignScriptPath(droppedPath));
                    }
                }
            }
            ImGui::EndDragDropTarget();
        }

        if (ImGui::Button("Browse Lua..."))
        {
            char pickedPath[1024] = {};
            if (OpenLuaScriptDialog(projectRoot, pickedPath, sizeof(pickedPath)))
            {
                static_cast<void>(tryAssignScriptPath(pickedPath));
            }
        }

        ImGui::SameLine();
        if (ImGui::Button("Clear Script"))
        {
            scriptSlot.scriptPath.clear();
            resetRuntimeState(scriptSlot);
            scriptSlot.numericState.clear();
            scriptSlot.privateNumericState.clear();
            scriptSlot.publicAnimatorAssets.clear();
            scriptSlot.editorVariablesDiscovered = false;
        }

        ImGui::SameLine();
        if (ImGui::Button("Refresh Variables") && !scriptSlot.scriptPath.empty())
        {
            scriptSlot.editorVariablesDiscovered = false;
        }

        ImGui::SameLine();
        if (ImGui::Button("Remove Script"))
        {
            script->scripts.erase(script->scripts.begin() + scriptIndex);
            removedAnyScript = true;
            ImGui::PopID();
            break;
        }

        if (!scriptSlot.scriptPath.empty() && !scriptSlot.editorVariablesDiscovered)
        {
            static_cast<void>(Runtime::LuaScriptSystem::DiscoverScriptVariables(scriptSlot.scriptPath, scriptSlot));
            scriptSlot.editorVariablesDiscovered = true;
        }

        ImGui::Text("Loaded: %s", scriptSlot.loaded ? "yes" : "no");
        ImGui::Text("OnCreate Called: %s", scriptSlot.createdCalled ? "yes" : "no");

        if (!scriptSlot.numericState.empty())
        {
            if (ImGui::TreeNode("Public Variables"))
            {
                for (auto& [name, value] : scriptSlot.numericState)
                {
                    f32 numericValue = static_cast<f32>(value);
                    if (ImGui::DragFloat(name.c_str(), &numericValue, 0.05f))
                    {
                        value = static_cast<f64>(numericValue);
                    }
                }
                ImGui::TreePop();
            }
        }
        else
        {
            ImGui::TextDisabled("No public variables discovered yet.");
        }

        if (!scriptSlot.publicAnimatorAssets.empty())
        {
            if (ImGui::TreeNode("Public Animator Assets"))
            {
                for (auto& [name, pathValue] : scriptSlot.publicAnimatorAssets)
                {
                    ImGui::PushID(name.c_str());
                    ImGui::TextUnformatted(name.c_str());

                    char pathBuffer[1024] = {};
                    std::snprintf(pathBuffer, sizeof(pathBuffer), "%s", pathValue.c_str());
                    NormalizePathSlashes(pathBuffer);
                    ImGui::InputText("Path", pathBuffer, sizeof(pathBuffer), ImGuiInputTextFlags_ReadOnly);

                    const char* dropText = pathValue.empty()
                        ? "Drop .ganimator asset from Asset Browser"
                        : "Drop .ganimator asset to replace";
                    ImGui::Button(dropText, ImVec2(ImGui::GetContentRegionAvail().x, 0.0f));
                    if (ImGui::BeginDragDropTarget())
                    {
                        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kAssetDragDropPayloadType))
                        {
                            if (payload->DataSize == sizeof(AssetDragDropPayload))
                            {
                                const auto* dropped = static_cast<const AssetDragDropPayload*>(payload->Data);
                                if (AcceptsPayloadType(assetDatabase, *dropped, Asset::GenaAssetType::Animator))
                                {
                                    const char* droppedPath = nullptr;
                                    if (assetDatabase != nullptr && dropped->assetId.IsValid())
                                    {
                                        if (const Asset::AssetDescriptor* descriptor = assetDatabase->FindByID(dropped->assetId))
                                        {
                                            if (descriptor->sourcePath[0] != '\0')
                                            {
                                                droppedPath = descriptor->sourcePath;
                                            }
                                        }
                                    }

                                    if (droppedPath == nullptr && dropped->runtimePath[0] != '\0')
                                    {
                                        droppedPath = dropped->runtimePath;
                                    }

                                    if (droppedPath != nullptr)
                                    {
                                        char relativePath[1024] = {};
                                        if (IsAbsolutePath(droppedPath)
                                            && TryMakeProjectRelativePath(projectRoot,
                                                                          droppedPath,
                                                                          relativePath,
                                                                          sizeof(relativePath)))
                                        {
                                            pathValue = relativePath;
                                        }
                                        else
                                        {
                                            pathValue = droppedPath;
                                        }

                                        for (char& c : pathValue)
                                        {
                                            if (c == '\\')
                                            {
                                                c = '/';
                                            }
                                        }
                                    }
                                }
                            }
                        }
                        ImGui::EndDragDropTarget();
                    }

                    if (!pathValue.empty())
                    {
                        if (ImGui::Button("Clear Animator"))
                        {
                            pathValue.clear();
                        }
                    }

                    ImGui::PopID();
                }
                ImGui::TreePop();
            }
        }
        else
        {
            ImGui::TextDisabled("No public animator variables discovered yet.");
        }

        if (!scriptSlot.privateNumericState.empty())
        {
            if (ImGui::TreeNode("Private Variables"))
            {
                for (const auto& [name, value] : scriptSlot.privateNumericState)
                {
                    ImGui::Text("%s = %.4f", name.c_str(), static_cast<double>(value));
                }
                ImGui::TreePop();
            }
        }
        else
        {
            ImGui::TextDisabled("No private variables discovered yet.");
        }

        ImGui::PopID();
    }

    if (removedAnyScript && script->scripts.empty())
    {
        ImGui::TextDisabled("No scripts assigned.");
    }

}

void InspectorPanel::DrawColliderComponent(ECS::Entity entity,
                                           ECS::Registry& registry,
                                           UndoRedoSystem& undoRedo,
                                           bool includeLayerControls)
{
    (void)undoRedo;

    auto* collider = registry.TryGetComponent<Physics::ColliderComponent>(entity);
    if (collider == nullptr)
    {
        return;
    }

    bool removeRequested = false;
    const bool open = BeginOrderedComponentSection(entity,
                                                   registry,
                                                   ComponentSection::Collider,
                                                   "Collider",
                                                   true,
                                                   &removeRequested);
    if (removeRequested)
    {
        if (registry.HasComponent<Physics::ColliderComponent>(entity))
        {
            registry.RemoveComponent<Physics::ColliderComponent>(entity);
        }
        RemoveComponentSectionState(entity, ComponentSection::Collider);
        return;
    }

    if (!open)
    {
        return;
    }

    const char* typeNames[] = { "Box", "Sphere", "Capsule", "Plane", "Mesh" };
    i32 colliderType = static_cast<i32>(collider->type);
    colliderType = std::clamp(colliderType, 0, 4);
    bool colliderChanged = false;
    if (ImGui::Combo("Type", &colliderType, typeNames, 5))
    {
        collider->type = static_cast<Physics::ColliderType>(colliderType);
        if (collider->type == Physics::ColliderType::Mesh)
        {
            collider->useMeshBounds = true;
        }
        colliderChanged = true;
    }

    colliderChanged |= ImGui::Checkbox("Is Trigger", &collider->isTrigger);

    if (includeLayerControls)
    {
        colliderChanged |= DrawColliderLayerControls(*collider);
    }

    colliderChanged |= ImGui::DragFloat3("Center Offset", &collider->centerOffset.x, 0.01f);

    switch (collider->type)
    {
        case Physics::ColliderType::Box:
            colliderChanged |= ImGui::DragFloat3("Half Extents", &collider->halfExtents.x, 0.01f, 0.01f, 1000.0f, "%.2f");
            colliderChanged |= ImGui::Checkbox("Use Mesh Bounds", &collider->useMeshBounds);
            if (collider->useMeshBounds)
            {
                colliderChanged |= ImGui::DragFloat3("Mesh Bounds Half Extents", &collider->meshBoundsHalfExtents.x,
                                  0.01f, 0.01f, 1000.0f, "%.2f");
            }
            break;
        case Physics::ColliderType::Sphere:
            colliderChanged |= ImGui::DragFloat("Radius", &collider->radius, 0.01f, 0.01f, 1000.0f, "%.2f");
            break;
        case Physics::ColliderType::Capsule:
            colliderChanged |= ImGui::DragFloat("Radius", &collider->radius, 0.01f, 0.01f, 1000.0f, "%.2f");
            colliderChanged |= ImGui::DragFloat("Height", &collider->height, 0.01f, 0.02f, 1000.0f, "%.2f");
            ImGui::Text("Min Height = 2 * Radius (%.3f)", std::max(collider->radius * 2.0f, 0.0f));
            break;
        case Physics::ColliderType::Plane:
            colliderChanged |= ImGui::DragFloat3("Plane Extents", &collider->planeExtents.x, 0.01f, 0.01f, 10000.0f, "%.2f");
            break;
        case Physics::ColliderType::Mesh:
            collider->useMeshBounds = true;
            ImGui::Text("Mesh collider uses imported local mesh bounds.");
            colliderChanged |= ImGui::DragFloat3("Mesh Bounds Half Extents", &collider->meshBoundsHalfExtents.x,
                              0.01f, 0.01f, 1000.0f, "%.2f");
            break;
        default:
            break;
    }

    collider->halfExtents = Vec3::Max(collider->halfExtents, Vec3(0.001f));
    collider->meshBoundsHalfExtents = Vec3::Max(collider->meshBoundsHalfExtents, Vec3(0.001f));
    collider->planeExtents = Vec3::Max(collider->planeExtents, Vec3(0.001f));
    collider->radius = std::max(collider->radius, 0.001f);
    collider->height = std::max(collider->height, collider->radius * 2.0f + 0.001f);

    if (colliderChanged)
    {
        collider->dirty = true;
    }

}

// ── Flow Script ───────────────────────────────────────────────────────────

void InspectorPanel::DrawVisualScriptComponent(ECS::Entity entity,
                                               ECS::Registry& registry,
                                               UndoRedoSystem& undoRedo,
                                               const PanelDrawContext& ctx)
{
    (void)undoRedo;

    auto* visualScript = registry.TryGetComponent<Scene::VisualScriptComponent>(entity);
    if (visualScript == nullptr)
    {
        return;
    }

    bool removeRequested = false;
    const bool open = BeginOrderedComponentSection(entity,
                                                   registry,
                                                   ComponentSection::VisualScript,
                                                    "Flow Script",
                                                   true,
                                                   &removeRequested);
    if (removeRequested)
    {
        registry.RemoveComponent<Scene::VisualScriptComponent>(entity);
        RemoveComponentSectionState(entity, ComponentSection::VisualScript);
        return;
    }

    if (!open)
    {
        return;
    }

    // Asset reference field
    const Asset::AssetDatabase* assetDatabase = ctx.assetDatabase;
    const char* projectRoot = ctx.projectRoot;

    auto resolveScriptPath = [&]() -> std::filesystem::path
    {
        if (visualScript->scriptAssetPath[0] == '\0')
        {
            return {};
        }

        std::filesystem::path path(visualScript->scriptAssetPath);
        if (!path.is_absolute() && projectRoot != nullptr && projectRoot[0] != '\0')
        {
            path = std::filesystem::path(projectRoot) / path;
        }

        return path.lexically_normal();
    };

    auto loadGraphForInspector = [&]() -> bool
    {
        visualScript->graph = Scene::FlowScriptGraph{};

        const std::filesystem::path graphPath = resolveScriptPath();
        if (graphPath.empty())
        {
            return false;
        }

        const std::string graphPathString = graphPath.string();
        if (!Scene::LoadFlowScriptGraph(visualScript->graph, graphPathString.c_str()))
        {
            GEN_LOG_WARN(Core::Log::Category::Editor,
                         "[InspectorPanel] Failed to load Flow Script graph: %s",
                         graphPathString.c_str());
            return false;
        }

        return true;
    };

    char displayPath[512] = {};
    if (visualScript->scriptAssetId.IsValid())
    {
        if (assetDatabase != nullptr)
        {
            const Asset::AssetDescriptor* desc = assetDatabase->FindByID(visualScript->scriptAssetId);
            if (desc != nullptr)
            {
                std::snprintf(displayPath, sizeof(displayPath), "%s", desc->sourcePath);
            }
        }
    }
    if (displayPath[0] == '\0' && visualScript->scriptAssetPath[0] != '\0')
    {
        std::snprintf(displayPath, sizeof(displayPath), "%s", visualScript->scriptAssetPath);
    }

    ImGui::InputText("Script Asset", displayPath, sizeof(displayPath), ImGuiInputTextFlags_ReadOnly);

    auto tryAssignScriptAsset = [&](const char* candidateAbsolutePath) -> bool
    {
        if (candidateAbsolutePath == nullptr || candidateAbsolutePath[0] == '\0')
        {
            return false;
        }

        if (std::strstr(candidateAbsolutePath, ".gscript") == nullptr)
        {
            return false;
        }

        char relativePath[512] = {};
        if (!TryMakeProjectRelativePath(projectRoot, candidateAbsolutePath, relativePath, sizeof(relativePath)))
        {
            return false;
        }

        if (assetDatabase != nullptr)
        {
            const Asset::AssetDescriptor* desc = assetDatabase->FindBySourcePath(StringView(relativePath));
            if (desc != nullptr)
            {
                visualScript->scriptAssetId = desc->assetId;
            }
        }

        std::snprintf(visualScript->scriptAssetPath, sizeof(visualScript->scriptAssetPath), "%s", relativePath);
        static_cast<void>(loadGraphForInspector());
        return true;
    };

    if (ImGui::BeginDragDropTarget())
    {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kAssetDragDropPayloadType))
        {
            if (payload->DataSize == sizeof(AssetDragDropPayload))
            {
                const auto* dropped = static_cast<const AssetDragDropPayload*>(payload->Data);

                const char* candidatePath = nullptr;
                if (assetDatabase != nullptr && dropped->assetId.IsValid())
                {
                    const Asset::AssetDescriptor* desc = assetDatabase->FindByID(dropped->assetId);
                    if (desc != nullptr && desc->sourcePath[0] != '\0')
                    {
                        candidatePath = desc->sourcePath;
                    }
                }
                if (candidatePath == nullptr && dropped->runtimePath[0] != '\0')
                {
                    candidatePath = dropped->runtimePath;
                }
                if (candidatePath == nullptr && dropped->sourcePath[0] != '\0')
                {
                    candidatePath = dropped->sourcePath;
                }

                static_cast<void>(tryAssignScriptAsset(candidatePath));
            }
        }
        ImGui::EndDragDropTarget();
    }

    if (ImGui::Button("Browse..."))
    {
        char pickedPath[1024] = {};
        if (OpenGScriptDialog(projectRoot, pickedPath, sizeof(pickedPath)))
        {
            static_cast<void>(tryAssignScriptAsset(pickedPath));
        }
    }

    bool hasScript = visualScript->scriptAssetId.IsValid() || visualScript->scriptAssetPath[0] != '\0';
    if (hasScript)
    {
        ImGui::SameLine();
        if (ImGui::Button("Open in Flow Graph"))
        {
            EditorState& state = ctx.editorState;
            state.requestOpenFlowGraph = true;
            state.flowGraphAssetPath[0] = '\0';
            if (assetDatabase != nullptr && visualScript->scriptAssetId.IsValid())
            {
                const Asset::AssetDescriptor* desc = assetDatabase->FindByID(visualScript->scriptAssetId);
                if (desc != nullptr)
                {
                    std::snprintf(state.flowGraphAssetPath, sizeof(state.flowGraphAssetPath), "%s", desc->sourcePath);
                }
            }
            if (state.flowGraphAssetPath[0] == '\0' && visualScript->scriptAssetPath[0] != '\0')
            {
                std::snprintf(state.flowGraphAssetPath, sizeof(state.flowGraphAssetPath), "%s", visualScript->scriptAssetPath);
            }
        }

        ImGui::SameLine();
        if (ImGui::Button("Clear"))
        {
            visualScript->scriptAssetId = Asset::AssetID::Invalid();
            visualScript->scriptAssetPath[0] = '\0';
            visualScript->graph = Scene::FlowScriptGraph{};
            hasScript = false;
        }
    }

    bool inspectorGraphReady = false;
    if (hasScript)
    {
        inspectorGraphReady = !visualScript->graph.graph.nodes.empty();
        if (!inspectorGraphReady)
        {
            inspectorGraphReady = loadGraphForInspector();
        }
    }

    if (!hasScript)
    {
        ImGui::TextDisabled("No Flow Graph assigned.");
    }
    else if (!inspectorGraphReady)
    {
        ImGui::TextDisabled("Flow Graph could not be loaded.");
    }
    else
    {
        ImGui::TextDisabled("Reloads when Play starts.");
    }

    ImGui::Separator();
    ImGui::Text("Variable Overrides:");

    if (visualScript->graph.variables.empty())
    {
        ImGui::TextDisabled("No variables defined in graph.");
    }

    for (Scene::FlowScriptVariable& variable : visualScript->graph.variables)
    {
        ImGui::PushID(variable.name.c_str());
        switch (variable.type)
        {
            case Scene::GraphPinType::Float:
            {
                f32 value = variable.defaultFloat;
                if (ImGui::DragFloat(variable.name.c_str(), &value, 0.1f))
                {
                    variable.defaultFloat = value;
                }
                break;
            }
            case Scene::GraphPinType::Bool:
            {
                bool value = variable.defaultBool;
                if (ImGui::Checkbox(variable.name.c_str(), &value))
                {
                    variable.defaultBool = value;
                }
                break;
            }
            case Scene::GraphPinType::Int:
            {
                i32 value = static_cast<i32>(variable.defaultInt);
                if (ImGui::DragInt(variable.name.c_str(), &value))
                {
                    variable.defaultInt = static_cast<i32>(value);
                }
                break;
            }
            default:
                ImGui::Text("%s (type not editable)", variable.name.c_str());
                break;
        }
        ImGui::PopID();
    }
}

} // namespace Genesis::Editor
