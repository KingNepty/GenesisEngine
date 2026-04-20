/// @file AnimatorBlendTreePanel.cpp
/// @brief Animator blend-tree authoring panel implementation.

#include <Genesis/Editor/Panels/AnimatorBlendTreePanel.h>

#include <Genesis/Editor/EditorState.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/Scene/SkeletalAnimationComponent.h>

#include <imgui.h>

#include <algorithm>
#include <cstdio>

namespace Genesis::Editor
{

namespace
{

[[nodiscard]] const char* BlendTreeTypeLabel(Scene::AnimatorBlendTreeType type)
{
    switch (type)
    {
        case Scene::AnimatorBlendTreeType::DirectClip: return "Direct Clip";
        case Scene::AnimatorBlendTreeType::Blend1D: return "Blend 1D";
        case Scene::AnimatorBlendTreeType::Blend2D: return "Blend 2D";
        default: return "Unknown";
    }
}

[[nodiscard]] const char* ResolveStateName(const std::vector<Scene::AnimatorState>& states, i32 index)
{
    if (index < 0 || static_cast<usize>(index) >= states.size())
    {
        return "<invalid>";
    }

    const Scene::AnimatorState& state = states[static_cast<usize>(index)];
    if (state.name.empty())
    {
        return "<unnamed>";
    }

    return state.name.c_str();
}

[[nodiscard]] bool DrawStateCombo(const char* label, i32& ioIndex, const std::vector<Scene::AnimatorState>& states)
{
    const char* preview = ResolveStateName(states, ioIndex);
    if (!ImGui::BeginCombo(label, preview))
    {
        return false;
    }

    bool changed = false;
    for (i32 i = 0; i < static_cast<i32>(states.size()); ++i)
    {
        char labelText[160]{};
        const Scene::AnimatorState& state = states[static_cast<usize>(i)];
        if (state.name.empty())
        {
            std::snprintf(labelText, sizeof(labelText), "State %d", i);
        }
        else
        {
            std::snprintf(labelText, sizeof(labelText), "%d: %s", i, state.name.c_str());
        }

        const bool selected = (ioIndex == i);
        if (ImGui::Selectable(labelText, selected))
        {
            ioIndex = i;
            changed = true;
        }
        if (selected)
        {
            ImGui::SetItemDefaultFocus();
        }
    }

    ImGui::EndCombo();
    return changed;
}

[[nodiscard]] const char* ResolveClipName(const Scene::AnimatorComponent& animator, i32 clipIndex)
{
    if (clipIndex < 0 || static_cast<usize>(clipIndex) >= animator.clipLibrary.size())
    {
        return "<none>";
    }

    const Scene::AnimationClip* clip = animator.clipLibrary[static_cast<usize>(clipIndex)];
    if (clip == nullptr || clip->name.empty())
    {
        return "<unnamed clip>";
    }

    return clip->name.c_str();
}

[[nodiscard]] bool DrawClipCombo(const char* label, const Scene::AnimatorComponent& animator, i32& ioClipIndex)
{
    char preview[192]{};
    if (ioClipIndex < 0)
    {
        std::snprintf(preview, sizeof(preview), "<none>");
    }
    else
    {
        std::snprintf(preview,
                      sizeof(preview),
                      "%d: %s",
                      ioClipIndex,
                      ResolveClipName(animator, ioClipIndex));
    }

    if (!ImGui::BeginCombo(label, preview))
    {
        return false;
    }

    bool changed = false;
    if (ImGui::Selectable("<none>", ioClipIndex < 0))
    {
        ioClipIndex = -1;
        changed = true;
    }

    for (i32 i = 0; i < static_cast<i32>(animator.clipLibrary.size()); ++i)
    {
        char clipLabel[256]{};
        std::snprintf(clipLabel, sizeof(clipLabel), "%d: %s", i, ResolveClipName(animator, i));

        const bool selected = (ioClipIndex == i);
        if (ImGui::Selectable(clipLabel, selected))
        {
            ioClipIndex = i;
            changed = true;
        }
        if (selected)
        {
            ImGui::SetItemDefaultFocus();
        }
    }

    ImGui::EndCombo();
    return changed;
}

[[nodiscard]] bool DrawParameterCombo(const char* label,
                                      const Scene::AnimatorComponent& animator,
                                      std::string& ioParameterName)
{
    const char* preview = ioParameterName.empty() ? "<none>" : ioParameterName.c_str();
    if (!ImGui::BeginCombo(label, preview))
    {
        return false;
    }

    bool changed = false;
    if (ImGui::Selectable("<none>", ioParameterName.empty()))
    {
        ioParameterName.clear();
        changed = true;
    }

    for (const Scene::AnimatorParameter& parameter : animator.parameters)
    {
        const bool selected = (ioParameterName == parameter.name);
        if (ImGui::Selectable(parameter.name.c_str(), selected))
        {
            ioParameterName = parameter.name;
            changed = true;
        }
        if (selected)
        {
            ImGui::SetItemDefaultFocus();
        }
    }

    ImGui::EndCombo();
    return changed;
}

} // namespace

void AnimatorBlendTreePanel::Draw(EditorState& state, ECS::Registry& registry, bool* pOpen)
{
    if (!ImGui::Begin("Animator Blend Tree", pOpen))
    {
        ImGui::End();
        return;
    }

    if (!state.HasSelection() || !registry.IsAlive(state.selectedEntity))
    {
        ImGui::TextDisabled("Select an entity to edit blend trees.");
        ImGui::End();
        return;
    }

    const ECS::Entity entity = state.selectedEntity;
    Scene::AnimatorComponent* animator = registry.TryGetComponent<Scene::AnimatorComponent>(entity);
    if (animator == nullptr)
    {
        ImGui::TextDisabled("Selected entity has no AnimatorComponent.");
        if (ImGui::Button("Add Animator Component"))
        {
            registry.AddComponent<Scene::AnimatorComponent>(entity);
            if (!registry.HasComponent<Scene::AnimationPlayerComponent>(entity))
            {
                registry.AddComponent<Scene::AnimationPlayerComponent>(entity);
            }
        }

        ImGui::End();
        return;
    }

    if (animator->stateMachine.states.empty())
    {
        ImGui::TextDisabled("No states available. Add states in Animator State Machine panel.");
        ImGui::End();
        return;
    }

    m_selectedStateIndex = std::clamp(m_selectedStateIndex, 0, static_cast<i32>(animator->stateMachine.states.size()) - 1);
    static_cast<void>(DrawStateCombo("Editing State", m_selectedStateIndex, animator->stateMachine.states));

    Scene::AnimatorState& stateEntry = animator->stateMachine.states[static_cast<usize>(m_selectedStateIndex)];
    Scene::AnimatorBlendTree& tree = stateEntry.blendTree;

    ImGui::Text("State: %s", ResolveStateName(animator->stateMachine.states, m_selectedStateIndex));
    ImGui::Text("Clip Library Size: %u", static_cast<u32>(animator->clipLibrary.size()));

    int type = static_cast<int>(tree.type);
    if (ImGui::Combo("Blend Tree Type", &type, "Direct Clip\0Blend 1D\0Blend 2D\0"))
    {
        tree.type = static_cast<Scene::AnimatorBlendTreeType>(std::clamp(type, 0, 2));
    }

    ImGui::SeparatorText(BlendTreeTypeLabel(tree.type));
    switch (tree.type)
    {
        case Scene::AnimatorBlendTreeType::DirectClip:
        {
            static_cast<void>(DrawClipCombo("Clip", *animator, tree.clipIndex));
            break;
        }
        case Scene::AnimatorBlendTreeType::Blend1D:
        {
            static_cast<void>(DrawParameterCombo("Blend Parameter", *animator, tree.parameterX));

            i32 pointToRemove = -1;
            for (i32 i = 0; i < static_cast<i32>(tree.points1D.size()); ++i)
            {
                Scene::AnimatorBlendTree1DPoint& point = tree.points1D[static_cast<usize>(i)];
                ImGui::PushID(i);
                ImGui::Separator();
                ImGui::Text("Point %d", i);
                ImGui::DragFloat("Threshold", &point.threshold, 0.01f, -1000.0f, 1000.0f, "%.3f");
                static_cast<void>(DrawClipCombo("Clip", *animator, point.clipIndex));
                if (ImGui::Button("Remove Point"))
                {
                    pointToRemove = i;
                }
                ImGui::PopID();
            }

            if (pointToRemove >= 0)
            {
                tree.points1D.erase(tree.points1D.begin() + pointToRemove);
            }

            if (ImGui::Button("Add 1D Point"))
            {
                Scene::AnimatorBlendTree1DPoint point{};
                point.threshold = static_cast<f32>(tree.points1D.size());
                point.clipIndex = -1;
                tree.points1D.push_back(point);
            }

            ImGui::SameLine();
            if (ImGui::Button("Sort By Threshold"))
            {
                std::sort(tree.points1D.begin(),
                          tree.points1D.end(),
                          [](const Scene::AnimatorBlendTree1DPoint& a, const Scene::AnimatorBlendTree1DPoint& b)
                {
                    return a.threshold < b.threshold;
                });
            }

            break;
        }
        case Scene::AnimatorBlendTreeType::Blend2D:
        {
            static_cast<void>(DrawParameterCombo("Blend Parameter X", *animator, tree.parameterX));
            static_cast<void>(DrawParameterCombo("Blend Parameter Y", *animator, tree.parameterY));

            i32 pointToRemove = -1;
            for (i32 i = 0; i < static_cast<i32>(tree.points2D.size()); ++i)
            {
                Scene::AnimatorBlendTree2DPoint& point = tree.points2D[static_cast<usize>(i)];
                ImGui::PushID(i);
                ImGui::Separator();
                ImGui::Text("Point %d", i);
                ImGui::DragFloat2("Position", &point.position.x, 0.01f, -1000.0f, 1000.0f, "%.3f");
                static_cast<void>(DrawClipCombo("Clip", *animator, point.clipIndex));
                if (ImGui::Button("Remove Point"))
                {
                    pointToRemove = i;
                }
                ImGui::PopID();
            }

            if (pointToRemove >= 0)
            {
                tree.points2D.erase(tree.points2D.begin() + pointToRemove);
            }

            if (ImGui::Button("Add 2D Point"))
            {
                Scene::AnimatorBlendTree2DPoint point{};
                point.position = Vec2::Zero();
                point.clipIndex = -1;
                tree.points2D.push_back(point);
            }

            break;
        }
        default:
            break;
    }

    ImGui::SeparatorText("Runtime Preview");
    const Scene::AnimationPlayerComponent* player =
        registry.TryGetComponent<Scene::AnimationPlayerComponent>(entity);
    if (player == nullptr)
    {
        ImGui::TextDisabled("AnimationPlayerComponent missing.");
    }
    else
    {
        const char* currentName =
            (player->currentClip != nullptr && !player->currentClip->name.empty())
                ? player->currentClip->name.c_str()
                : "<none>";
        const char* nextName =
            (player->nextClip != nullptr && !player->nextClip->name.empty())
                ? player->nextClip->name.c_str()
                : "<none>";

        ImGui::Text("Current Clip: %s", currentName);
        ImGui::Text("Next Clip: %s", nextName);
        ImGui::Text("Blend Alpha: %.3f", player->BlendAlpha());
        ImGui::Text("Manual Blend: %s", player->manualBlend ? "yes" : "no");
    }

    ImGui::End();
}

} // namespace Genesis::Editor
