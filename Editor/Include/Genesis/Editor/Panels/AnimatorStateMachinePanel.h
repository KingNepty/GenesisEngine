#pragma once

/// @file AnimatorStateMachinePanel.h
/// @brief ImGui panel for animator parameters, states, and transitions.

#include <Genesis/Editor/PanelDrawContext.h>

namespace Genesis::Editor
{

class AnimatorStateMachinePanel
{
public:
    AnimatorStateMachinePanel() = default;
    ~AnimatorStateMachinePanel() = default;

    /// @brief Draws the state machine panel with its own ImGui window.
    /// @return true if content was modified.
    [[nodiscard]] bool Draw(PanelDrawContext& ctx, bool* pOpen = nullptr);

    /// @brief Draws content into an existing ImGui window (for embedding).
    void DrawContent(PanelDrawContext& ctx);
};

} // namespace Genesis::Editor
