#pragma once

/// @file AnimatorBlendTreePanel.h
/// @brief ImGui panel for editing per-state blend tree settings.

#include <Genesis/Core/Types.h>

namespace Genesis::ECS { class Registry; }
namespace Genesis::Asset { class AssetDatabase; }

namespace Genesis::Editor
{

struct EditorState;

class AnimatorBlendTreePanel
{
public:
    AnimatorBlendTreePanel() = default;
    ~AnimatorBlendTreePanel() = default;

    void Draw(EditorState& state,
              ECS::Registry& registry,
              const Asset::AssetDatabase* assetDatabase,
              bool* pOpen = nullptr);
    void DrawContent(EditorState& state,
                     ECS::Registry& registry,
                     const Asset::AssetDatabase* assetDatabase);

private:
    i32 m_selectedStateIndex = 0;
};

} // namespace Genesis::Editor
