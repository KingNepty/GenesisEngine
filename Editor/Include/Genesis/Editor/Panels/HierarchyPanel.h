#pragma once

/// @file HierarchyPanel.h
/// @brief Scene hierarchy tree panel — entity tree, create/delete/reparent.

#include <Genesis/Core/Types.h>
#include <Genesis/ECS/Entity.h>

namespace Genesis::ECS { class Registry; }
namespace Genesis::Runtime { struct EngineContext; }

namespace Genesis::Editor
{

struct EditorState;
class UndoRedoSystem;

/// @brief ImGui panel displaying the entity hierarchy as a tree.
///
/// Supports:
/// - TreeNode per entity with expand/collapse
/// - Click to select, right-click context menu
/// - Create/delete entities
/// - Drag-drop for reparenting
/// - Create primitives (Cube, Sphere, etc.)
class HierarchyPanel
{
public:
    HierarchyPanel() = default;
    ~HierarchyPanel() = default;

    /// @brief Draws the hierarchy panel.
    /// @param state    Editor state for selection tracking.
    /// @param ctx      Engine context for registry access.
    /// @param undoRedo Undo/redo system for recording changes.
    void Draw(EditorState& state,
              Runtime::EngineContext& ctx,
              UndoRedoSystem& undoRedo,
              bool* pOpen = nullptr);

    /// @brief Consumes deferred "create prefab from selected entity" request.
    [[nodiscard]] bool ConsumeCreatePrefabRequest();

private:
    void DrawEntityNode(ECS::Entity entity,
                        EditorState& state,
                        ECS::Registry& registry,
                        Runtime::EngineContext& ctx);

    void BeginRenameEntity(ECS::Entity entity, ECS::Registry& registry);
    void DrawRenamePopup(ECS::Registry& registry);

    void DrawContextMenu(EditorState& state,
                         Runtime::EngineContext& ctx,
                         UndoRedoSystem& undoRedo);

    static constexpr usize kRenameBufferSize = 128;
    bool m_requestDelete = false;
    bool m_requestCreatePrefab = false;
    bool m_openRenamePopup = false;
    ECS::Entity m_dragSource = ECS::Entity::Invalid();
    ECS::Entity m_renameEntity = ECS::Entity::Invalid();
    char m_renameBuffer[kRenameBufferSize] = {};
};

} // namespace Genesis::Editor
