#pragma once

/// @file AnimatorStateMachinePanel.h
/// @brief ImGui panel for animator parameters, states, and transitions.

namespace Genesis::ECS { class Registry; }

namespace Genesis::Editor
{

struct EditorState;

class AnimatorStateMachinePanel
{
public:
    AnimatorStateMachinePanel() = default;
    ~AnimatorStateMachinePanel() = default;

    void Draw(EditorState& state, ECS::Registry& registry, bool* pOpen = nullptr);
    void DrawContent(EditorState& state, ECS::Registry& registry);
};

} // namespace Genesis::Editor
