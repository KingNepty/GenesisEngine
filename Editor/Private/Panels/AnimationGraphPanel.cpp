/// @file AnimationGraphPanel.cpp
/// @brief Animator graph visualization panel implementation.

#include <Genesis/Editor/Panels/AnimationGraphPanel.h>

#include <Genesis/Editor/EditorState.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/Scene/SkeletalAnimationComponent.h>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace Genesis::Editor
{

namespace
{

[[nodiscard]] const char* ResolveStateName(const std::vector<Scene::AnimatorState>& states, i32 index)
{
    if (index < 0 || static_cast<usize>(index) >= states.size())
    {
        return "<invalid>";
    }

    const Scene::AnimatorState& state = states[static_cast<usize>(index)];
    return state.name.empty() ? "<unnamed>" : state.name.c_str();
}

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

[[nodiscard]] i32 CountOutgoingTransitions(const Scene::AnimatorComponent& animator, i32 stateIndex)
{
    i32 count = 0;
    for (const Scene::AnimatorTransition& transition : animator.stateMachine.transitions)
    {
        if (transition.fromStateIndex == stateIndex)
        {
            ++count;
        }
    }

    return count;
}

[[nodiscard]] i32 CountIncomingTransitions(const Scene::AnimatorComponent& animator, i32 stateIndex)
{
    i32 count = 0;
    for (const Scene::AnimatorTransition& transition : animator.stateMachine.transitions)
    {
        if (transition.toStateIndex == stateIndex)
        {
            ++count;
        }
    }

    return count;
}

[[nodiscard]] i32 CountAnyStateTransitions(const Scene::AnimatorComponent& animator)
{
    i32 count = 0;
    for (const Scene::AnimatorTransition& transition : animator.stateMachine.transitions)
    {
        if (transition.fromStateIndex == -1)
        {
            ++count;
        }
    }

    return count;
}

} // namespace

void AnimationGraphPanel::Draw(EditorState& state, ECS::Registry& registry, bool* pOpen)
{
    if (!ImGui::Begin("Animation Graph", pOpen))
    {
        ImGui::End();
        return;
    }

    if (!state.HasSelection() || !registry.IsAlive(state.selectedEntity))
    {
        ImGui::TextDisabled("Select an entity to view its animation graph.");
        ImGui::End();
        return;
    }

    const ECS::Entity entity = state.selectedEntity;
    Scene::AnimatorComponent* animator = registry.TryGetComponent<Scene::AnimatorComponent>(entity);
    if (animator == nullptr)
    {
        ImGui::TextDisabled("Selected entity has no AnimatorComponent.");
        if (ImGui::Button("Add Animator Component##AnimationGraph"))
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

    const i32 runtimeStateIndex = animator->initialized ? animator->currentStateIndex : -1;
    ImGui::Text("States: %u   Transitions: %u", static_cast<u32>(animator->stateMachine.states.size()), static_cast<u32>(animator->stateMachine.transitions.size()));
    if (runtimeStateIndex >= 0)
    {
        ImGui::Text("Runtime State: %s", ResolveStateName(animator->stateMachine.states, runtimeStateIndex));
    }
    else
    {
        ImGui::TextDisabled("Runtime State: <not initialized>");
    }

    static_cast<void>(DrawStateCombo("Focus State", m_selectedStateIndex, animator->stateMachine.states));

    const float graphHeight = std::max(220.0f, std::min(380.0f, ImGui::GetContentRegionAvail().y * 0.6f));
    if (ImGui::BeginChild("AnimationGraphCanvas", ImVec2(0.0f, graphHeight), true, ImGuiWindowFlags_NoScrollbar))
    {
        const ImVec2 canvasOrigin = ImGui::GetCursorScreenPos();
        const ImVec2 canvasSize = ImGui::GetContentRegionAvail();
        const float gridStep = 32.0f;

        ImGui::InvisibleButton("AnimationGraphCanvasSurface", canvasSize);

        ImDrawList* drawList = ImGui::GetWindowDrawList();
        for (float x = std::fmod(canvasOrigin.x, gridStep); x < canvasOrigin.x + canvasSize.x; x += gridStep)
        {
            drawList->AddLine(
                ImVec2(x, canvasOrigin.y),
                ImVec2(x, canvasOrigin.y + canvasSize.y),
                IM_COL32(65, 65, 70, 60),
                1.0f);
        }

        for (float y = std::fmod(canvasOrigin.y, gridStep); y < canvasOrigin.y + canvasSize.y; y += gridStep)
        {
            drawList->AddLine(
                ImVec2(canvasOrigin.x, y),
                ImVec2(canvasOrigin.x + canvasSize.x, y),
                IM_COL32(65, 65, 70, 60),
                1.0f);
        }

        const float nodeWidth = 180.0f;
        const float nodeHeight = 72.0f;
        const float spacingX = 220.0f;
        const float spacingY = 124.0f;
        const i32 columns = std::max(1, static_cast<i32>((canvasSize.x - 24.0f) / spacingX));

        std::vector<ImVec2> nodePositions{};
        nodePositions.resize(animator->stateMachine.states.size(), canvasOrigin);

        for (i32 i = 0; i < static_cast<i32>(animator->stateMachine.states.size()); ++i)
        {
            const i32 row = i / columns;
            const i32 col = i % columns;
            nodePositions[static_cast<usize>(i)] = ImVec2(
                canvasOrigin.x + 20.0f + static_cast<float>(col) * spacingX,
                canvasOrigin.y + 20.0f + static_cast<float>(row) * spacingY);
        }

        i32 anyStateLane = 0;
        for (const Scene::AnimatorTransition& transition : animator->stateMachine.transitions)
        {
            if (transition.toStateIndex < 0 || static_cast<usize>(transition.toStateIndex) >= nodePositions.size())
            {
                continue;
            }

            ImVec2 start = ImVec2(canvasOrigin.x + 10.0f, canvasOrigin.y + 28.0f + static_cast<float>(anyStateLane) * 18.0f);
            if (transition.fromStateIndex >= 0 && static_cast<usize>(transition.fromStateIndex) < nodePositions.size())
            {
                const ImVec2 fromPos = nodePositions[static_cast<usize>(transition.fromStateIndex)];
                start = ImVec2(fromPos.x + nodeWidth, fromPos.y + nodeHeight * 0.5f);
            }
            else
            {
                ++anyStateLane;
            }

            const ImVec2 toPos = nodePositions[static_cast<usize>(transition.toStateIndex)];
            const ImVec2 end = ImVec2(toPos.x, toPos.y + nodeHeight * 0.5f);
            const ImVec2 cp1 = ImVec2(start.x + 70.0f, start.y);
            const ImVec2 cp2 = ImVec2(end.x - 70.0f, end.y);

            const ImU32 edgeColor = transition.canInterrupt ? IM_COL32(245, 207, 90, 220) : IM_COL32(120, 182, 255, 220);
            drawList->AddBezierCubic(start, cp1, cp2, end, edgeColor, 2.0f);

            char edgeLabel[64]{};
            std::snprintf(edgeLabel, sizeof(edgeLabel), "%.2fs", transition.duration);
            const ImVec2 labelPos = ImVec2((cp1.x + cp2.x) * 0.5f - 14.0f, (cp1.y + cp2.y) * 0.5f - 8.0f);
            drawList->AddText(labelPos, IM_COL32(230, 230, 230, 220), edgeLabel);
        }

        for (i32 i = 0; i < static_cast<i32>(animator->stateMachine.states.size()); ++i)
        {
            const Scene::AnimatorState& node = animator->stateMachine.states[static_cast<usize>(i)];
            const ImVec2 nodeMin = nodePositions[static_cast<usize>(i)];
            const ImVec2 nodeMax = ImVec2(nodeMin.x + nodeWidth, nodeMin.y + nodeHeight);

            const bool isSelected = (m_selectedStateIndex == i);
            const bool isCurrent = (runtimeStateIndex == i);
            const bool isDefault = (animator->stateMachine.defaultStateIndex == i);

            ImU32 fill = IM_COL32(44, 50, 60, 235);
            if (isCurrent)
            {
                fill = IM_COL32(52, 102, 66, 245);
            }
            else if (isSelected)
            {
                fill = IM_COL32(58, 86, 134, 245);
            }

            const ImU32 border = isDefault ? IM_COL32(236, 192, 86, 255) : IM_COL32(180, 180, 185, 240);

            drawList->AddRectFilled(nodeMin, nodeMax, fill, 6.0f);
            drawList->AddRect(nodeMin, nodeMax, border, 6.0f, 0, 2.0f);

            const char* nodeName = node.name.empty() ? "<unnamed>" : node.name.c_str();
            drawList->AddText(ImVec2(nodeMin.x + 8.0f, nodeMin.y + 8.0f), IM_COL32(245, 245, 245, 255), nodeName);
            drawList->AddText(
                ImVec2(nodeMin.x + 8.0f, nodeMin.y + 30.0f),
                IM_COL32(210, 210, 210, 255),
                BlendTreeTypeLabel(node.blendTree.type));

            if (isDefault)
            {
                drawList->AddText(ImVec2(nodeMin.x + 8.0f, nodeMin.y + 50.0f), IM_COL32(246, 210, 120, 255), "Default");
            }

            ImGui::PushID(i);
            ImGui::SetCursorScreenPos(nodeMin);
            if (ImGui::InvisibleButton("AnimationGraphStateNode", ImVec2(nodeWidth, nodeHeight)))
            {
                m_selectedStateIndex = i;
            }
            if (ImGui::IsItemHovered())
            {
                ImGui::BeginTooltip();
                ImGui::Text("State: %s", ResolveStateName(animator->stateMachine.states, i));
                ImGui::Text("Outgoing: %d", CountOutgoingTransitions(*animator, i));
                ImGui::Text("Incoming: %d", CountIncomingTransitions(*animator, i));
                ImGui::EndTooltip();
            }
            ImGui::PopID();
        }

        if (CountAnyStateTransitions(*animator) > 0)
        {
            drawList->AddText(
                ImVec2(canvasOrigin.x + 8.0f, canvasOrigin.y + 6.0f),
                IM_COL32(240, 210, 110, 255),
                "Any State");
        }
    }
    ImGui::EndChild();

    Scene::AnimatorState& selectedState = animator->stateMachine.states[static_cast<usize>(m_selectedStateIndex)];

    ImGui::SeparatorText("State Details");
    char stateNameBuffer[128]{};
    std::snprintf(stateNameBuffer, sizeof(stateNameBuffer), "%s", selectedState.name.c_str());
    if (ImGui::InputText("State Name##AnimationGraph", stateNameBuffer, sizeof(stateNameBuffer)))
    {
        selectedState.name = stateNameBuffer;
    }

    ImGui::DragFloat("Speed Multiplier##AnimationGraph", &selectedState.speedMultiplier, 0.01f, 0.0f, 10.0f, "%.3f");
    ImGui::Checkbox("Loop##AnimationGraph", &selectedState.loop);

    if (ImGui::Button("Set As Default##AnimationGraph"))
    {
        animator->stateMachine.defaultStateIndex = m_selectedStateIndex;
    }

    ImGui::SameLine();
    if (ImGui::Button("Reset Runtime State##AnimationGraph"))
    {
        animator->initialized = false;
        animator->transitioning = false;
        animator->currentStateIndex = -1;
        animator->sourceStateIndex = -1;
        animator->targetStateIndex = -1;
        animator->stateTime = 0.0f;
        animator->transitionTime = 0.0f;
        animator->transitionDuration = 0.0f;
    }

    ImGui::SeparatorText("Transitions For Focus State");
    bool foundTransition = false;
    for (const Scene::AnimatorTransition& transition : animator->stateMachine.transitions)
    {
        if (transition.fromStateIndex != m_selectedStateIndex && transition.fromStateIndex != -1)
        {
            continue;
        }

        char line[256]{};
        std::snprintf(
            line,
            sizeof(line),
            "%s -> %s | %.2fs | Conditions: %u",
            transition.fromStateIndex == -1 ? "Any" : ResolveStateName(animator->stateMachine.states, transition.fromStateIndex),
            ResolveStateName(animator->stateMachine.states, transition.toStateIndex),
            transition.duration,
            static_cast<u32>(transition.conditions.size()));
        ImGui::BulletText("%s", line);
        foundTransition = true;
    }

    if (!foundTransition)
    {
        ImGui::TextDisabled("No transitions from this state.");
    }

    ImGui::End();
}

} // namespace Genesis::Editor
