#pragma once

/// @file InspectorPanel.h
/// @brief Component inspector panel — edit transforms, materials, lights, etc.

#include <Genesis/Core/Types.h>
#include <Genesis/ECS/Entity.h>

namespace Genesis::ECS { class Registry; }
namespace Genesis::Asset { class AssetDatabase; }
namespace Genesis::Editor { class MaterialEditorPanel; }

namespace Genesis::Editor
{

struct EditorState;
class UndoRedoSystem;

/// @brief ImGui panel for editing components of the selected entity.
///
/// Provides property drawers for known component types:
/// - TransformComponent: DragFloat3 for position, rotation, scale
/// - MeshComponent: geometry type, mesh/material asset assignment, visibility
/// - Directional/Point/Spot light components: shape-specific lighting controls
/// - CameraComponent: FOV, near/far, active toggle
class InspectorPanel
{
public:
    InspectorPanel() = default;
    ~InspectorPanel() = default;

    /// @brief Draws the inspector panel for the selected entity.
    /// @param state    Editor state (selected entity).
    /// @param registry ECS registry.
    /// @param undoRedo Undo/redo system.
    void Draw(EditorState& state,
              ECS::Registry& registry,
              UndoRedoSystem& undoRedo,
              const Asset::AssetDatabase* assetDatabase = nullptr,
              const char* projectRoot = nullptr,
              MaterialEditorPanel* pMaterialEditorPanel = nullptr,
              bool* pShowMaterialEditor = nullptr,
              bool* pOpen = nullptr);

private:
    void DrawAddComponentUI(ECS::Entity entity,
                            ECS::Registry& registry,
                            UndoRedoSystem& undoRedo);

    void DrawTransformComponent(ECS::Entity entity,
                                ECS::Registry& registry,
                                UndoRedoSystem& undoRedo);

    void DrawMeshComponent(ECS::Entity entity,
                           EditorState& state,
                           ECS::Registry& registry,
                           UndoRedoSystem& undoRedo,
                           const Asset::AssetDatabase* assetDatabase,
                           const char* projectRoot,
                           MaterialEditorPanel* pMaterialEditorPanel,
                           bool* pShowMaterialEditor);

    void DrawLightComponent(ECS::Entity entity,
                            ECS::Registry& registry,
                            UndoRedoSystem& undoRedo);

    void DrawCameraComponent(ECS::Entity entity,
                             ECS::Registry& registry,
                             UndoRedoSystem& undoRedo);

    void DrawAnimationPlayerComponent(ECS::Entity entity,
                                      ECS::Registry& registry,
                                      UndoRedoSystem& undoRedo,
                                      const Asset::AssetDatabase* assetDatabase);

    void DrawAnimatorComponent(ECS::Entity entity,
                               ECS::Registry& registry,
                               UndoRedoSystem& undoRedo,
                               const Asset::AssetDatabase* assetDatabase,
                               const char* projectRoot);

    void DrawCharacterControllerComponent(ECS::Entity entity,
                                          ECS::Registry& registry,
                                          UndoRedoSystem& undoRedo);

    void DrawOrbitCameraComponent(ECS::Entity entity,
                                  ECS::Registry& registry,
                                  UndoRedoSystem& undoRedo);

    void DrawPhysicsBodyComponent(ECS::Entity entity,
                                  ECS::Registry& registry,
                                  UndoRedoSystem& undoRedo);

    void DrawGameplayTagSetComponent(ECS::Entity entity,
                                     ECS::Registry& registry,
                                     UndoRedoSystem& undoRedo,
                                     bool includeHeader = true);

    void DrawAbilityComponent(ECS::Entity entity,
                              ECS::Registry& registry,
                              UndoRedoSystem& undoRedo);

    void DrawParticleSystemComponent(ECS::Entity entity,
                                     ECS::Registry& registry,
                                     UndoRedoSystem& undoRedo,
                                     const Asset::AssetDatabase* assetDatabase);

    void DrawScriptComponent(ECS::Entity entity,
                             ECS::Registry& registry,
                             UndoRedoSystem& undoRedo,
                             const Asset::AssetDatabase* assetDatabase,
                             const char* projectRoot);

    void DrawColliderComponent(ECS::Entity entity,
                               ECS::Registry& registry,
                               UndoRedoSystem& undoRedo,
                               bool includeLayerControls = true);
};

} // namespace Genesis::Editor
