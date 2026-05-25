/// @file HierarchyPanel.cpp
/// @brief Scene hierarchy tree panel -- entity tree, create/delete/reparent.

#include <Genesis/Editor/Panels/HierarchyPanel.h>
#include <Genesis/Editor/FontAwesomeIcons.h>
#include <Genesis/Editor/EditorState.h>
#include <Genesis/Editor/UndoRedo.h>
#include <Genesis/Editor/EntityNaming.h>
#include <Genesis/Runtime/EngineContext.h>
#include <Genesis/Asset/AssetDescriptor.h>
#include <Genesis/Asset/AssetDatabase.h>
#include <Genesis/Asset/AssetRegistry.h>
#include <Genesis/Asset/GenaReader.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/Scene/TransformSystem.h>
#include <Genesis/Scene/MeshComponent.h>
#include <Genesis/Scene/LightComponent.h>
#include <Genesis/Scene/CameraComponent.h>
#include <Genesis/Scene/RenderSettingsComponent.h>
#include <Genesis/Scene/PostProcessSettingsComponent.h>
#include <Genesis/Gameplay/GameplayComponents.h>
#include <Genesis/Physics/PhysicsComponents.h>
#include <Genesis/Core/String/StringId.h>
#include <imgui.h>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace Genesis::Editor
{

bool HierarchyPanel::ConsumeCreatePrefabRequest()
{
    const bool requested = m_requestCreatePrefab;
    m_requestCreatePrefab = false;
    return requested;
}

// ── Helpers ─────────────────────────────────────────────────────────────────

static void BuildBaseEntityLabel(char* buffer, usize bufferSize,
                                 ECS::Entity entity, ECS::Registry& registry)
{
    BuildEntityDisplayName(entity, registry, buffer, bufferSize);
}

[[nodiscard]] static const char* GetEntityIcon(ECS::Entity entity, ECS::Registry& registry)
{
    if (registry.TryGetComponent<Scene::CameraComponent>(entity) != nullptr)
    {
        return ICON_FA_CAMERA;
    }

    if (registry.TryGetComponent<Scene::DirectionalLightComponent>(entity) != nullptr
        || registry.TryGetComponent<Scene::PointLightComponent>(entity) != nullptr
        || registry.TryGetComponent<Scene::SpotLightComponent>(entity) != nullptr
        || registry.TryGetComponent<Scene::SkylightComponent>(entity) != nullptr)
    {
        return ICON_FA_LIGHTBULB;
    }

    if (registry.TryGetComponent<Gameplay::CharacterControllerComponent>(entity) != nullptr)
    {
        return ICON_FA_USER;
    }

    if (registry.TryGetComponent<Scene::MeshComponent>(entity) != nullptr)
    {
        return ICON_FA_CUBE;
    }

    return ICON_FA_CUBE;
}

static void BuildEntityLabel(char* buffer, usize bufferSize,
                             ECS::Entity entity, ECS::Registry& registry)
{
    char baseLabel[128]{};
    BuildBaseEntityLabel(baseLabel, sizeof(baseLabel), entity, registry);

    const char* icon = GetEntityIcon(entity, registry);
    std::snprintf(buffer, bufferSize, "%s %s", icon, baseLabel);
}

struct ResolvedSubMeshHierarchy
{
    u32                      count = 0;
    std::vector<std::string> names{};
};

struct AssetIdKey
{
    u64 high = 0;
    u64 low = 0;

    [[nodiscard]] bool operator==(const AssetIdKey& rhs) const
    {
        return high == rhs.high && low == rhs.low;
    }
};

struct AssetIdKeyHash
{
    [[nodiscard]] usize operator()(const AssetIdKey& key) const
    {
        const u64 mixed = key.high ^ (key.low + 0x9E3779B97F4A7C15ull + (key.high << 6ull) + (key.high >> 2ull));
        return static_cast<usize>(mixed);
    }
};

struct HierarchyFrameCache
{
    std::vector<ECS::Entity> roots{};
    std::unordered_map<u64, std::vector<ECS::Entity>> childrenByParent{};
    u32 entityCount = 0;
    u32 archetypeCount = 0;
    bool valid = false;
};

[[nodiscard]] static u64 BuildEntityKey(ECS::Entity entity)
{
    return static_cast<u64>(entity.index) | (static_cast<u64>(entity.generation) << 32ull);
}

static HierarchyFrameCache g_hierarchyFrameCache{};
static std::unordered_map<AssetIdKey, ResolvedSubMeshHierarchy, AssetIdKeyHash> g_subMeshHierarchyCache{};

[[nodiscard]] static bool ShouldHideFromHierarchy(ECS::Entity entity, ECS::Registry& registry)
{
    return registry.TryGetComponent<Scene::RenderSettingsComponent>(entity) != nullptr
        || registry.TryGetComponent<Scene::PostProcessSettingsComponent>(entity) != nullptr;
}

[[nodiscard]] static std::filesystem::path ResolveRuntimePath(const char* runtimePathStr)
{
    std::filesystem::path runtimePath(runtimePathStr);
    if (runtimePathStr == nullptr || runtimePathStr[0] == '\0')
    {
        return runtimePath;
    }

    if (runtimePath.is_absolute() && std::filesystem::exists(runtimePath))
    {
        return runtimePath;
    }

    if (std::filesystem::exists(runtimePath))
    {
        return runtimePath;
    }

    std::filesystem::path probe = std::filesystem::current_path();
    for (u32 i = 0; i < 8; ++i)
    {
        const std::filesystem::path candidate = probe / runtimePath;
        if (std::filesystem::exists(candidate))
        {
            return candidate;
        }

        if (!probe.has_parent_path())
        {
            break;
        }
        probe = probe.parent_path();
    }

    return runtimePath;
}

[[nodiscard]] static Physics::ColliderComponent BuildDefaultPrimitiveCollider(Scene::MeshGeometryType type)
{
    Physics::ColliderComponent collider{};
    switch (type)
    {
        case Scene::MeshGeometryType::Cube:
            collider.type = Physics::ColliderType::Box;
            collider.halfExtents = Vec3(0.5f);
            break;
        case Scene::MeshGeometryType::Sphere:
            collider.type = Physics::ColliderType::Sphere;
            collider.radius = 0.5f;
            break;
        case Scene::MeshGeometryType::Capsule:
            collider.type = Physics::ColliderType::Capsule;
            collider.radius = 0.5f;
            collider.height = 2.0f;
            break;
        case Scene::MeshGeometryType::Plane:
            collider.type = Physics::ColliderType::Plane;
            collider.planeExtents = Vec3(0.5f, 0.05f, 0.5f);
            break;
        default:
            collider.type = Physics::ColliderType::Box;
            collider.halfExtents = Vec3(0.5f);
            break;
    }

    return collider;
}

[[nodiscard]] static ResolvedSubMeshHierarchy ResolveSubMeshHierarchy(
    const Scene::MeshComponent& mesh,
    Runtime::EngineContext& ctx)
{
    ResolvedSubMeshHierarchy out{};

    if (!mesh.meshAssetId.IsValid() || ctx.assetDatabase == nullptr || ctx.assetRegistry == nullptr)
    {
        return out;
    }

    const AssetIdKey meshKey{ mesh.meshAssetId.high, mesh.meshAssetId.low };
    const auto cached = g_subMeshHierarchyCache.find(meshKey);
    if (cached != g_subMeshHierarchyCache.end())
    {
        return cached->second;
    }

    const Asset::AssetDescriptor* desc = ctx.assetDatabase->FindByID(mesh.meshAssetId);
    if (desc == nullptr || desc->runtimePath[0] == '\0')
    {
        return out;
    }

    const usize runtimePathLen = std::strlen(desc->runtimePath);
    const Asset::AssetHandleBase handle =
        ctx.assetRegistry->FindHandleByPath(StringView(desc->runtimePath, runtimePathLen));
    if (handle.IsValid())
    {
        const auto stateResult = ctx.assetRegistry->GetState(handle);
        if (stateResult.IsOk() && stateResult.Value() == Asset::AssetLoadState::Loaded)
        {
            const auto dataResult = ctx.assetRegistry->GetBinaryData(handle);
            if (dataResult.IsOk())
            {
                const Span<const u8> data = dataResult.Value();
                if (data.Data() != nullptr && data.Size() > 0)
                {
                    std::vector<u8> bytes(data.Data(), data.Data() + data.Size());
                    const auto docResult = Asset::ParseGenaDocument(Span<const u8>(bytes.data(), bytes.size()));
                    if (docResult.IsOk())
                    {
                        const auto meshResult = Asset::ParseGenaMesh(docResult.Value());
                        if (meshResult.IsOk())
                        {
                            const Asset::GenaMeshView view = meshResult.Value();
                            if (view.subMeshCount > 0)
                            {
                                out.count = view.subMeshCount;
                                out.names.resize(out.count);

                                for (u32 i = 0; i < out.count; ++i)
                                {
                                    char nameBuffer[64] = {};
                                    const bool hasName = view.TryGetSubMeshName(i, nameBuffer, sizeof(nameBuffer));
                                    if (hasName)
                                    {
                                        out.names[i] = nameBuffer;
                                    }
                                    else
                                    {
                                        char defaultName[64] = {};
                                        std::snprintf(defaultName, sizeof(defaultName), "SubMesh %u", i);
                                        out.names[i] = defaultName;
                                    }
                                }

                                g_subMeshHierarchyCache[meshKey] = out;
                                return out;
                            }
                        }
                    }
                }
            }
        }
    }

    const std::filesystem::path runtimePath = ResolveRuntimePath(desc->runtimePath);

    std::ifstream file(runtimePath, std::ios::binary | std::ios::ate);
    if (!file.is_open())
    {
        g_subMeshHierarchyCache[meshKey] = out;
        return out;
    }

    const std::streamsize fileSize = file.tellg();
    if (fileSize <= 0)
    {
        g_subMeshHierarchyCache[meshKey] = out;
        return out;
    }

    std::vector<u8> bytes(static_cast<usize>(fileSize));
    file.seekg(0, std::ios::beg);
    if (!file.read(reinterpret_cast<char*>(bytes.data()), fileSize))
    {
        g_subMeshHierarchyCache[meshKey] = out;
        return out;
    }

    const auto docResult = Asset::ParseGenaDocument(Span<const u8>(bytes.data(), bytes.size()));
    if (docResult.IsError())
    {
        g_subMeshHierarchyCache[meshKey] = out;
        return out;
    }

    const auto meshResult = Asset::ParseGenaMesh(docResult.Value());
    if (meshResult.IsError())
    {
        g_subMeshHierarchyCache[meshKey] = out;
        return out;
    }

    const Asset::GenaMeshView view = meshResult.Value();
    if (view.subMeshCount == 0)
    {
        return out;
    }

    out.count = view.subMeshCount;
    out.names.resize(out.count);
    for (u32 i = 0; i < out.count; ++i)
    {
        char nameBuffer[64] = {};
        const bool hasName = view.TryGetSubMeshName(i, nameBuffer, sizeof(nameBuffer));
        if (hasName)
        {
            out.names[i] = nameBuffer;
        }
        else
        {
            char defaultName[64] = {};
            std::snprintf(defaultName, sizeof(defaultName), "SubMesh %u", i);
            out.names[i] = defaultName;
        }
    }

    g_subMeshHierarchyCache[meshKey] = out;
    return out;
}

/// @brief Creates a built-in mesh entity with TransformComponent + MeshComponent.
static ECS::Entity CreatePrimitive(ECS::Registry& registry, Scene::MeshGeometryType type)
{
    ECS::Entity e = registry.CreateEntity();
    registry.AddComponent<Scene::TransformComponent>(e);
    auto& mesh = registry.AddComponent<Scene::MeshComponent>(e);
    mesh.geometryType = type;
    mesh.materialSlots.push_back(Asset::AssetID::Invalid());
    mesh.subMeshCastShadows.push_back(1u);
    mesh.subMeshEnableCollisions.push_back(1u);
    registry.AddComponent<Physics::ColliderComponent>(e, BuildDefaultPrimitiveCollider(type));
    char baseName[64] = {};
    BuildDefaultEntityBaseName(e, registry, baseName, sizeof(baseName));
    AssignUniqueEntityName(e, registry, baseName);
    return e;
}

// ── HierarchyPanel::Draw ────────────────────────────────────────────────────

bool HierarchyPanel::Draw(PanelDrawContext& ctx,
                           bool* pOpen)
{
    if (!ImGui::Begin("Hierarchy", pOpen))
    {
        ImGui::End();
        return false;
    }

    ECS::Registry& registry = *ctx.registry;
    const auto& archetypes = registry.GetArchetypes();

    // Skip full rebuild if entity/architecture structure hasn't changed.
    const bool structureChanged = !g_hierarchyFrameCache.valid
        || g_hierarchyFrameCache.entityCount != registry.GetEntityCount()
        || g_hierarchyFrameCache.archetypeCount != static_cast<u32>(archetypes.Size());

    if (structureChanged)
    {
        g_hierarchyFrameCache.roots.clear();
        g_hierarchyFrameCache.childrenByParent.clear();

        for (usize ai = 0; ai < archetypes.Size(); ++ai)
        {
            ECS::Archetype* archetype = archetypes[ai];
            u32 chunkCount = archetype->GetChunkCount();

            for (u32 ci = 0; ci < chunkCount; ++ci)
            {
                const ECS::Archetype::Chunk& chunk = archetype->GetChunk(ci);
                const ECS::Entity* entities = archetype->GetEntityArray(ci);

                for (u32 row = 0; row < chunk.count; ++row)
                {
                    ECS::Entity entity = entities[row];
                    if (ShouldHideFromHierarchy(entity, registry))
                    {
                        continue;
                    }

                    auto* transform = registry.TryGetComponent<Scene::TransformComponent>(entity);
                    const bool hasValidParent =
                        (transform != nullptr)
                        && transform->parent.IsValid()
                        && registry.IsAlive(transform->parent)
                        && !ShouldHideFromHierarchy(transform->parent, registry);

                    if (hasValidParent)
                    {
                        g_hierarchyFrameCache.childrenByParent[BuildEntityKey(transform->parent)].push_back(entity);
                    }
                    else
                    {
                        g_hierarchyFrameCache.roots.push_back(entity);
                    }
                }
            }
        }

        g_hierarchyFrameCache.entityCount = registry.GetEntityCount();
        g_hierarchyFrameCache.archetypeCount = static_cast<u32>(archetypes.Size());
        g_hierarchyFrameCache.valid = true;
    }

    // Pass 2: render root entities as tree nodes.
    for (usize i = 0; i < g_hierarchyFrameCache.roots.size(); ++i)
    {
        DrawEntityNode(g_hierarchyFrameCache.roots[i], ctx);
    }

    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)
        && ctx.editorState.HasSelection()
        && registry.IsAlive(ctx.editorState.selectedEntity)
        && ctx.editorState.selectedSubMeshIndex == EditorState::kInvalidSubMeshIndex
        && ImGui::IsKeyPressed(ImGuiKey_F2, false))
    {
        BeginRenameEntity(ctx.editorState.selectedEntity, registry);
    }

    // Click on empty space to deselect.
    if (ImGui::IsMouseClicked(0) && ImGui::IsWindowHovered() && !ImGui::IsAnyItemHovered())
    {
        ctx.editorState.ClearSelection();
    }

    // Background right-click context menu.
    if (ImGui::BeginPopupContextWindow("HierarchyCtx",
            ImGuiPopupFlags_NoOpenOverItems | ImGuiPopupFlags_MouseButtonRight))
    {
        DrawContextMenu(ctx);
        ImGui::EndPopup();
    }

    DrawRenamePopup(registry);

    // Process deferred delete.
    if (m_requestDelete)
    {
        if (ctx.editorState.HasSelection() && registry.IsAlive(ctx.editorState.selectedEntity))
        {
            auto* cmd = new DeleteEntityCommand();
            cmd->registry = &registry;
            cmd->entity = ctx.editorState.selectedEntity;
            ctx.undoRedo.Execute(cmd);
            ctx.editorState.ClearSelection();
        }

        m_requestDelete = false;
    }

    ImGui::End();
    return false;
}

// ── HierarchyPanel::DrawEntityNode ──────────────────────────────────────────

void HierarchyPanel::DrawEntityNode(ECS::Entity entity,
                                     PanelDrawContext& ctx)
{
    ECS::Registry& registry = *ctx.registry;
    char label[128];
    BuildEntityLabel(label, sizeof(label), entity, registry);

    const auto entityChildrenIt = g_hierarchyFrameCache.childrenByParent.find(BuildEntityKey(entity));
    const bool hasEntityChildren =
        (entityChildrenIt != g_hierarchyFrameCache.childrenByParent.end())
        && !entityChildrenIt->second.empty();
    const Scene::MeshComponent* mesh = registry.TryGetComponent<Scene::MeshComponent>(entity);
    ResolvedSubMeshHierarchy subMeshHierarchy{};
    if (mesh != nullptr)
    {
        subMeshHierarchy = ResolveSubMeshHierarchy(*mesh, ctx.engineContext);
    }

    const u32 virtualSubMeshCount = subMeshHierarchy.count;
    const bool hasSubMeshChildren = virtualSubMeshCount > 0;
    const bool children = hasEntityChildren || hasSubMeshChildren;

    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow
                             | ImGuiTreeNodeFlags_SpanAvailWidth;

    if (!children)
    {
        flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
    }
    if (ctx.editorState.selectedEntity == entity)
    {
        flags |= ImGuiTreeNodeFlags_Selected;
    }

    bool opened = ImGui::TreeNodeEx(
        reinterpret_cast<void*>(static_cast<uintptr_t>(entity.index)),
        flags, "%s", label);

    // Click to select.
    if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
    {
        ctx.editorState.selectedEntity = entity;
        ctx.editorState.selectedSubMeshIndex = EditorState::kInvalidSubMeshIndex;
    }

    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
    {
        BeginRenameEntity(entity, registry);
    }

    // Per-entity right-click popup.
    if (ImGui::BeginPopupContextItem())
    {
        ctx.editorState.selectedEntity = entity;
        ctx.editorState.selectedSubMeshIndex = EditorState::kInvalidSubMeshIndex;
        if (ImGui::MenuItem("Rename", "F2"))
        {
            BeginRenameEntity(entity, registry);
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Create Prefab"))
        {
            m_requestCreatePrefab = true;
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Delete"))
        {
            m_requestDelete = true;
        }
        ImGui::EndPopup();
    }

    // Drag-drop source for reparenting.
    if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_None))
    {
        ImGui::SetDragDropPayload("ENTITY_DND", &entity, sizeof(ECS::Entity));
        ImGui::Text("%s", label);
        m_dragSource = entity;
        ImGui::EndDragDropSource();
    }

    // Drag-drop target for reparenting.
    if (ImGui::BeginDragDropTarget())
    {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("ENTITY_DND"))
        {
            ECS::Entity dropped = *static_cast<const ECS::Entity*>(payload->Data);
            if (dropped != entity)
            {
                auto* childXform =
                    registry.TryGetComponent<Scene::TransformComponent>(dropped);
                if (childXform != nullptr)
                {
                    childXform->parent = entity;
                    childXform->dirty = true;
                }
                else
                {
                    auto& newXform =
                        registry.AddComponent<Scene::TransformComponent>(dropped);
                    newXform.parent = entity;
                    newXform.dirty = true;
                }
            }
        }
        ImGui::EndDragDropTarget();
    }

    // Recurse into children.
    if (opened && children)
    {
        if (hasEntityChildren)
        {
            for (usize i = 0; i < entityChildrenIt->second.size(); ++i)
            {
                DrawEntityNode(entityChildrenIt->second[i], ctx);
            }
        }

        if (hasSubMeshChildren)
        {
            for (u32 subMeshIndex = 0; subMeshIndex < virtualSubMeshCount; ++subMeshIndex)
            {
                ImGuiTreeNodeFlags subFlags = ImGuiTreeNodeFlags_Leaf
                                            | ImGuiTreeNodeFlags_NoTreePushOnOpen
                                            | ImGuiTreeNodeFlags_SpanAvailWidth;
                if (ctx.editorState.selectedEntity == entity && ctx.editorState.selectedSubMeshIndex == subMeshIndex)
                {
                    subFlags |= ImGuiTreeNodeFlags_Selected;
                }
                const u64 subMeshNodeId =
                    (static_cast<u64>(entity.index) << 32ull)
                    | (0x80000000ull + static_cast<u64>(subMeshIndex));

                ImGui::TreeNodeEx(
                    reinterpret_cast<void*>(static_cast<uintptr_t>(subMeshNodeId)),
                    subFlags,
                    "%s",
                    subMeshHierarchy.names[subMeshIndex].c_str());

                if (ImGui::IsItemClicked())
                {
                    ctx.editorState.selectedEntity = entity;
                    ctx.editorState.selectedSubMeshIndex = subMeshIndex;
                }
            }
        }

        ImGui::TreePop();
    }
}

void HierarchyPanel::BeginRenameEntity(ECS::Entity entity, ECS::Registry& registry)
{
    if (!entity.IsValid() || !registry.IsAlive(entity))
    {
        return;
    }

    m_renameEntity = entity;
    BuildEntityDisplayName(entity, registry, m_renameBuffer, sizeof(m_renameBuffer));
    m_openRenamePopup = true;
}

void HierarchyPanel::DrawRenamePopup(ECS::Registry& registry)
{
    if (m_openRenamePopup)
    {
        ImGui::OpenPopup("Rename Entity");
        m_openRenamePopup = false;
    }

    if (!ImGui::BeginPopupModal("Rename Entity", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        return;
    }

    if (!m_renameEntity.IsValid() || !registry.IsAlive(m_renameEntity))
    {
        ImGui::TextDisabled("Entity no longer exists.");
        if (ImGui::Button("Close"))
        {
            m_renameEntity = ECS::Entity::Invalid();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
        return;
    }

    ImGui::TextUnformatted("New name:");
    ImGui::SetNextItemWidth(320.0f);
    if (ImGui::IsWindowAppearing())
    {
        ImGui::SetKeyboardFocusHere();
    }

    const bool submitWithEnter = ImGui::InputText(
        "##RenameEntityInput",
        m_renameBuffer,
        sizeof(m_renameBuffer),
        ImGuiInputTextFlags_EnterReturnsTrue);

    bool applyRename = submitWithEnter;
    if (ImGui::Button("OK"))
    {
        applyRename = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel"))
    {
        m_renameEntity = ECS::Entity::Invalid();
        ImGui::CloseCurrentPopup();
    }

    if (applyRename)
    {
        AssignUniqueEntityName(m_renameEntity, registry, m_renameBuffer);
        BuildEntityDisplayName(m_renameEntity, registry, m_renameBuffer, sizeof(m_renameBuffer));
        m_renameEntity = ECS::Entity::Invalid();
        ImGui::CloseCurrentPopup();
    }

    ImGui::EndPopup();
}

// ── HierarchyPanel::DrawContextMenu ─────────────────────────────────────────

void HierarchyPanel::DrawContextMenu(PanelDrawContext& ctx)
{
    ECS::Registry& registry = *ctx.registry;

    if (ImGui::MenuItem("Create Empty"))
    {
        ECS::Entity e = registry.CreateEntity();
        registry.AddComponent<Scene::TransformComponent>(e);
        AssignUniqueEntityName(e, registry, "Entity");
        ctx.editorState.selectedEntity = e;
        ctx.editorState.selectedSubMeshIndex = EditorState::kInvalidSubMeshIndex;
    }

    ImGui::Separator();

    if (ImGui::MenuItem("Create Cube"))
    {
        ctx.editorState.selectedEntity = CreatePrimitive(registry, Scene::MeshGeometryType::Cube);
        ctx.editorState.selectedSubMeshIndex = EditorState::kInvalidSubMeshIndex;
    }
    if (ImGui::MenuItem("Create Plane"))
    {
        ctx.editorState.selectedEntity = CreatePrimitive(registry, Scene::MeshGeometryType::Plane);
        ctx.editorState.selectedSubMeshIndex = EditorState::kInvalidSubMeshIndex;
    }
    if (ImGui::MenuItem("Create Sphere"))
    {
        ctx.editorState.selectedEntity = CreatePrimitive(registry, Scene::MeshGeometryType::Sphere);
        ctx.editorState.selectedSubMeshIndex = EditorState::kInvalidSubMeshIndex;
    }
    if (ImGui::MenuItem("Create Cylinder"))
    {
        ctx.editorState.selectedEntity = CreatePrimitive(registry, Scene::MeshGeometryType::Cylinder);
        ctx.editorState.selectedSubMeshIndex = EditorState::kInvalidSubMeshIndex;
    }
    if (ImGui::MenuItem("Create Cone"))
    {
        ctx.editorState.selectedEntity = CreatePrimitive(registry, Scene::MeshGeometryType::Cone);
        ctx.editorState.selectedSubMeshIndex = EditorState::kInvalidSubMeshIndex;
    }
    if (ImGui::MenuItem("Create Capsule"))
    {
        ctx.editorState.selectedEntity = CreatePrimitive(registry, Scene::MeshGeometryType::Capsule);
        ctx.editorState.selectedSubMeshIndex = EditorState::kInvalidSubMeshIndex;
    }

    if (ctx.editorState.HasSelection())
    {
        ImGui::Separator();
        if (ImGui::MenuItem("Delete"))
        {
            m_requestDelete = true;
        }
    }
}

} // namespace Genesis::Editor
