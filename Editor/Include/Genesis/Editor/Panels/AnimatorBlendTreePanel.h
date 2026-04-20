#pragma once

/// @file AnimatorBlendTreePanel.h
/// @brief ImGui panel for editing per-state blend tree settings.

#include <Genesis/Core/Types.h>

namespace Genesis::ECS { class Registry; }

namespace Genesis::Editor
{

struct EditorState;

class AnimatorBlendTreePanel
{
public:
    AnimatorBlendTreePanel() = default;
    ~AnimatorBlendTreePanel() = default;

    void Draw(EditorState& state, ECS::Registry& registry, bool* pOpen = nullptr);

private:
    i32 m_selectedStateIndex = 0;
};

} // namespace Genesis::Editor
