#pragma once

/// @file AnimationGraphPanel.h
/// @brief ImGui panel that visualizes animator states and transitions as a node graph.

#include <Genesis/Core/Types.h>

namespace Genesis::ECS { class Registry; }

namespace Genesis::Editor
{

struct EditorState;

class AnimationGraphPanel
{
public:
    AnimationGraphPanel() = default;
    ~AnimationGraphPanel() = default;

    void Draw(EditorState& state, ECS::Registry& registry, bool* pOpen = nullptr);

private:
    i32 m_selectedStateIndex = 0;
};

} // namespace Genesis::Editor
