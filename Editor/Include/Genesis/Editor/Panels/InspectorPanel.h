#pragma once

/// @file InspectorPanel.h
/// @brief Component inspector panel — edit transforms, materials, lights, etc.

#include <Genesis/Core/Types.h>
#include <Genesis/ECS/Entity.h>

#include <unordered_map>
#include <vector>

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

    enum class ComponentSection : u8
    {
        Transform,
        Mesh,
        DirectionalLight,
        PointLight,
        SpotLight,
        Skylight,
        Skybox,
        Camera,
        Animator,
        AnimationPlayer,
        CharacterController,
        OrbitCamera,
        PhysicsBody,
        Script,
        Ability,
        ParticleSystem,
        Collider,
    };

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
    void DrawOrderedComponents(ECS::Entity entity,
                               EditorState& state,
                               ECS::Registry& registry,
                               UndoRedoSystem& undoRedo,
                               const Asset::AssetDatabase* assetDatabase,
                               const char* projectRoot,
                               MaterialEditorPanel* pMaterialEditorPanel,
                               bool* pShowMaterialEditor);

    void DrawAddComponentUI(ECS::Entity entity,
                            ECS::Registry& registry,
                            UndoRedoSystem& undoRedo);

    bool BeginOrderedComponentSection(ECS::Entity entity,
                                      ECS::Registry& registry,
                                      ComponentSection section,
                                      const char* label,
                                      bool allowRemove,
                                      bool* pRemoveRequested = nullptr);

    std::vector<ComponentSection>& GetOrCreateComponentOrder(ECS::Entity entity,
                                                             ECS::Registry& registry);

    void SyncComponentOrder(std::vector<ComponentSection>& order,
                            ECS::Entity entity,
                            ECS::Registry& registry) const;

    bool HasComponentSection(ECS::Entity entity,
                             ECS::Registry& registry,
                             ComponentSection section) const;

    void MoveComponentSection(ECS::Entity entity,
                              ECS::Registry& registry,
                              ComponentSection section,
                              i32 direction);

    void RemoveComponentSectionState(ECS::Entity entity,
                                     ComponentSection section);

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

    void DrawDirectionalLightComponent(ECS::Entity entity,
                                       ECS::Registry& registry,
                                       UndoRedoSystem& undoRedo);

    void DrawPointLightComponent(ECS::Entity entity,
                                 ECS::Registry& registry,
                                 UndoRedoSystem& undoRedo);

    void DrawSpotLightComponent(ECS::Entity entity,
                                ECS::Registry& registry,
                                UndoRedoSystem& undoRedo);

    void DrawSkylightComponent(ECS::Entity entity,
                               ECS::Registry& registry,
                               UndoRedoSystem& undoRedo);

    void DrawSkyboxComponent(ECS::Entity entity,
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

    std::unordered_map<u64, std::vector<ComponentSection>> m_componentOrderByEntity;
};

} // namespace Genesis::Editor
