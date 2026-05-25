#pragma once

/// @file AnimationGraphPanel.h
/// @brief ImGui panel that visualizes animator states and transitions as a node graph.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/Vec2.h>
#include <Genesis/Asset/AssetID.h>
#include <Genesis/ECS/Entity.h>
#include <Genesis/Editor/Graph/GraphEditor.h>
#include <Genesis/Editor/PanelDrawContext.h>
#include <Genesis/Editor/UndoRedo.h>
#include <Genesis/Scene/SkeletalAnimationComponent.h>

#include <vector>

namespace Genesis::Asset { class AssetDatabase; }

namespace Genesis::Editor
{

class AnimationGraphPanel
{
public:
    AnimationGraphPanel() = default;
    ~AnimationGraphPanel() = default;

    [[nodiscard]] bool OpenAnimatorAssetFromPath(const char* assetPath,
                                                  const char* projectRoot,
                                                  const Asset::AssetDatabase* assetDatabase);
    void UseSelectedEntityAnimator();

    [[nodiscard]] bool HasStandaloneAnimator() const { return m_hasStandaloneAnimator; }
    [[nodiscard]] Scene::AnimatorComponent* GetStandaloneAnimatorMutable()
    {
        return m_hasStandaloneAnimator ? &m_standaloneAnimator : nullptr;
    }

    /// @brief Returns true when the graph canvas window currently has focus.
    [[nodiscard]] bool IsGraphCanvasFocused() const { return m_graphCanvasFocused; }

    /// @brief Applies a full animator snapshot for undo/redo.
    void ApplyUndoAnimSnapshot(const Scene::AnimatorStateMachine& sm,
                               const Scene::AnimationGraphAsset& graphAsset,
                               const std::vector<Vec2>& nodePositions);

    /// @brief Draws the animation graph panel with its own ImGui window.
    /// @return true if content was modified.
    [[nodiscard]] bool Draw(PanelDrawContext& ctx, bool* pOpen = nullptr);

    /// @brief Draws content into an existing ImGui window (for embedding).
    /// Caller owns Begin/End.
    void DrawContent(PanelDrawContext& ctx);

private:
    u32 m_layoutOwnerIndex = kInvalidIndex;
    u32 m_layoutOwnerGeneration = 0;

    std::vector<Vec2> m_stateNodePositions{};
    std::vector<Asset::AssetID> m_graphBreadcrumb{};
    GraphEditor       m_nodeGraphEditor{};
    GraphEditorState  m_nodeGraphEditorState{};
    Vec2              m_canvasPan = Vec2::Zero();
    Vec2              m_canvasContextSpawnGraphPos = Vec2::Zero();
    f32               m_canvasZoom = 1.0f;

    // -2 = no pending transition source, -1 = Any State, >=0 = state index.
    i32 m_pendingTransitionFromState = -2;
    i32 m_selectedStateIndex = 0;
    i32 m_selectedTransitionIndex = -1;

    bool m_hasStandaloneAnimator = false;
    bool m_pendingStandaloneControllerSync = false;
    char m_standaloneAnimatorPath[1024] = {};
    Scene::AnimatorComponent m_standaloneAnimator{};

    UndoRedoSystem m_undoRedo{};
    bool m_undoInhibit = false;
    bool m_graphCanvasFocused = false;
    ECS::Registry* m_cachedRegistry = nullptr;
    ECS::Entity m_cachedEntity{};

    void DrawParametersSidebar(Scene::AnimatorComponent& animator);
    void DrawPoseSourceInspectorStrip(Scene::AnimatorComponent& animator,
                                      Scene::PoseSourceNode& poseSourceNode,
                                      const Asset::AssetDatabase* assetDatabase);
    void DrawStateInspectorStrip(Scene::AnimatorComponent& animator);
    void DrawTransitionInspectorStrip(Scene::AnimatorComponent& animator);
};

} // namespace Genesis::Editor
