#pragma once

/// @file AnimatorBlendTreePanel.h
/// @brief ImGui panel for editing per-state blend tree settings.

#include <Genesis/Core/Types.h>
#include <Genesis/ECS/Entity.h>
#include <Genesis/Scene/SkeletalAnimationComponent.h>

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

    /// Entity-resolved overload: looks up the AnimatorComponent from the selected entity.
    void DrawContent(EditorState& state,
                     ECS::Registry& registry,
                     const Asset::AssetDatabase* assetDatabase);

    /// Direct overload: draws blend tree UI for an already-resolved animator.
    /// Pass ECS::Entity::Invalid() when there is no backing entity (standalone .ganimator).
    void DrawContent(Scene::AnimatorComponent& animator,
                     ECS::Entity entity,
                     ECS::Registry& registry,
                     const Asset::AssetDatabase* assetDatabase);

private:
    i32 m_selectedStateIndex = 0;
};

} // namespace Genesis::Editor
