#pragma once

/// @file AnimationGraphPanel.h
/// @brief ImGui panel that visualizes animator states and transitions as a node graph.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/Vec2.h>
#include <Genesis/Scene/SkeletalAnimationComponent.h>

#include <vector>

namespace Genesis::ECS { class Registry; }

namespace Genesis::Editor
{

struct EditorState;

class AnimationGraphPanel
{
public:
    AnimationGraphPanel() = default;
    ~AnimationGraphPanel() = default;

    [[nodiscard]] bool OpenAnimatorAssetFromPath(const char* assetPath,
                                                 const char* projectRoot);
    void UseSelectedEntityAnimator();

    void Draw(EditorState& state, ECS::Registry& registry, bool* pOpen = nullptr);
    void DrawContent(EditorState& state, ECS::Registry& registry);

private:
    u32 m_layoutOwnerIndex = kInvalidIndex;
    u32 m_layoutOwnerGeneration = 0;

    std::vector<Vec2> m_stateNodePositions{};
    Vec2              m_canvasPan = Vec2::Zero();
    Vec2              m_canvasContextSpawnGraphPos = Vec2::Zero();
    f32               m_canvasZoom = 1.0f;

    // -2 = no pending transition source, -1 = Any State, >=0 = state index.
    i32 m_pendingTransitionFromState = -2;
    i32 m_selectedStateIndex = 0;
    i32 m_selectedTransitionIndex = -1;

    bool m_hasStandaloneAnimator = false;
    char m_standaloneAnimatorPath[1024] = {};
    Scene::AnimatorComponent m_standaloneAnimator{};
};

} // namespace Genesis::Editor
