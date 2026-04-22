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

[[nodiscard]] const char* ParameterTypeLabel(Scene::AnimatorParameterType type)
{
    switch (type)
    {
        case Scene::AnimatorParameterType::Float: return "Float";
        case Scene::AnimatorParameterType::Int: return "Int";
        case Scene::AnimatorParameterType::Bool: return "Bool";
        case Scene::AnimatorParameterType::Trigger: return "Trigger";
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

[[nodiscard]] ImVec2 GraphToScreen(const Vec2& graphPosition,
                                   const ImVec2& canvasOrigin,
                                   const Vec2& pan,
                                   f32 zoom)
{
    return ImVec2(
        canvasOrigin.x + (graphPosition.x + pan.x) * zoom,
        canvasOrigin.y + (graphPosition.y + pan.y) * zoom);
}

[[nodiscard]] Vec2 ScreenToGraph(const ImVec2& screenPosition,
                                 const ImVec2& canvasOrigin,
                                 const Vec2& pan,
                                 f32 zoom)
{
    const f32 safeZoom = std::max(zoom, 0.001f);
    return Vec2(
        ((screenPosition.x - canvasOrigin.x) / safeZoom) - pan.x,
        ((screenPosition.y - canvasOrigin.y) / safeZoom) - pan.y);
}

[[nodiscard]] bool TransitionExists(const Scene::AnimatorComponent& animator, i32 fromState, i32 toState)
{
    for (const Scene::AnimatorTransition& transition : animator.stateMachine.transitions)
    {
        if (transition.fromStateIndex == fromState && transition.toStateIndex == toState)
        {
            return true;
        }
    }

    return false;
}

void RemoveStateAndFixTransitions(Scene::AnimatorComponent& animator, i32 removeIndex)
{
    if (removeIndex < 0 || static_cast<usize>(removeIndex) >= animator.stateMachine.states.size())
    {
        return;
    }

    animator.stateMachine.states.erase(animator.stateMachine.states.begin() + removeIndex);

    std::vector<Scene::AnimatorTransition> remappedTransitions{};
    remappedTransitions.reserve(animator.stateMachine.transitions.size());
    for (const Scene::AnimatorTransition& transition : animator.stateMachine.transitions)
    {
        if (transition.toStateIndex == removeIndex || transition.fromStateIndex == removeIndex)
        {
            continue;
        }

        Scene::AnimatorTransition remapped = transition;
        if (remapped.fromStateIndex > removeIndex)
        {
            --remapped.fromStateIndex;
        }
        if (remapped.toStateIndex > removeIndex)
        {
            --remapped.toStateIndex;
        }

        remappedTransitions.push_back(remapped);
    }
    animator.stateMachine.transitions = std::move(remappedTransitions);

    auto remapStateIndex = [removeIndex](i32& ioStateIndex)
    {
        if (ioStateIndex == removeIndex)
        {
            ioStateIndex = -1;
        }
        else if (ioStateIndex > removeIndex)
        {
            --ioStateIndex;
        }
    };

    remapStateIndex(animator.currentStateIndex);
    remapStateIndex(animator.sourceStateIndex);
    remapStateIndex(animator.targetStateIndex);

    if (animator.stateMachine.states.empty())
    {
        animator.stateMachine.defaultStateIndex = 0;
        animator.initialized = false;
        animator.transitioning = false;
    }
    else
    {
        if (animator.stateMachine.defaultStateIndex == removeIndex)
        {
            animator.stateMachine.defaultStateIndex = 0;
        }
        else if (animator.stateMachine.defaultStateIndex > removeIndex)
        {
            --animator.stateMachine.defaultStateIndex;
        }

        animator.stateMachine.defaultStateIndex =
            std::clamp(animator.stateMachine.defaultStateIndex,
                       0,
                       static_cast<i32>(animator.stateMachine.states.size()) - 1);
    }
}

[[nodiscard]] const Scene::AnimatorParameter* FindParameterByName(const Scene::AnimatorComponent& animator,
                                                                   const std::string& parameterName)
{
    if (parameterName.empty())
    {
        return nullptr;
    }

    for (const Scene::AnimatorParameter& parameter : animator.parameters)
    {
        if (parameter.name == parameterName)
        {
            return &parameter;
        }
    }

    return nullptr;
}

[[nodiscard]] bool TryGetNumericParameterValue(const Scene::AnimatorComponent& animator,
                                               const std::string& parameterName,
                                               f32& outValue)
{
    const Scene::AnimatorParameter* parameter = FindParameterByName(animator, parameterName);
    if (parameter == nullptr)
    {
        return false;
    }

    switch (parameter->type)
    {
        case Scene::AnimatorParameterType::Float:
            outValue = parameter->floatValue;
            return true;
        case Scene::AnimatorParameterType::Int:
            outValue = static_cast<f32>(parameter->intValue);
            return true;
        case Scene::AnimatorParameterType::Bool:
            outValue = parameter->boolValue ? 1.0f : 0.0f;
            return true;
        case Scene::AnimatorParameterType::Trigger:
            outValue = parameter->triggerArmed ? 1.0f : 0.0f;
            return true;
        default:
            break;
    }

    return false;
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

    const bool ownerChanged =
        m_layoutOwnerIndex != entity.index || m_layoutOwnerGeneration != entity.generation;
    if (ownerChanged)
    {
        m_layoutOwnerIndex = entity.index;
        m_layoutOwnerGeneration = entity.generation;
        m_stateNodePositions.clear();
        m_canvasPan = Vec2::Zero();
        m_canvasZoom = 1.0f;
        m_pendingTransitionFromState = -2;
        m_selectedStateIndex = 0;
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

    if (m_pendingTransitionFromState != -2)
    {
        const char* sourceLabel = (m_pendingTransitionFromState == -1)
                                    ? "Any State"
                                    : ResolveStateName(animator->stateMachine.states, m_pendingTransitionFromState);
        ImGui::TextColored(ImVec4(0.90f, 0.80f, 0.40f, 1.0f),
                           "Transition creation: source = %s. Click a target state.",
                           sourceLabel);
        ImGui::SameLine();
        if (ImGui::SmallButton("Cancel##PendingTransition"))
        {
            m_pendingTransitionFromState = -2;
        }
    }

    if (ImGui::Button("Create Any State Transition"))
    {
        m_pendingTransitionFromState = -1;
    }

    const float graphHeight = std::max(220.0f, std::min(380.0f, ImGui::GetContentRegionAvail().y * 0.6f));
    if (ImGui::BeginChild("AnimationGraphCanvas", ImVec2(0.0f, graphHeight), true, ImGuiWindowFlags_NoScrollbar))
    {
        const ImVec2 canvasOrigin = ImGui::GetCursorScreenPos();
        const ImVec2 canvasSize = ImGui::GetContentRegionAvail();
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        const ImVec2 canvasMax = ImVec2(canvasOrigin.x + canvasSize.x, canvasOrigin.y + canvasSize.y);

        ImGui::InvisibleButton("AnimationGraphCanvasSurface", canvasSize);
        const bool canvasHovered = ImGui::IsItemHovered();

        ImGuiIO& io = ImGui::GetIO();
        if (canvasHovered && io.MouseWheel != 0.0f)
        {
            const f32 previousZoom = m_canvasZoom;
            m_canvasZoom = std::clamp(m_canvasZoom + io.MouseWheel * 0.1f, 0.45f, 2.25f);

            const Vec2 graphUnderMouse = ScreenToGraph(io.MousePos, canvasOrigin, m_canvasPan, previousZoom);
            m_canvasPan.x = ((io.MousePos.x - canvasOrigin.x) / m_canvasZoom) - graphUnderMouse.x;
            m_canvasPan.y = ((io.MousePos.y - canvasOrigin.y) / m_canvasZoom) - graphUnderMouse.y;
        }

        if (canvasHovered && ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0.0f))
        {
            m_canvasPan.x += io.MouseDelta.x / std::max(0.001f, m_canvasZoom);
            m_canvasPan.y += io.MouseDelta.y / std::max(0.001f, m_canvasZoom);
        }

        if (ImGui::BeginPopupContextWindow("AnimationGraphCanvasContext", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems))
        {
            if (ImGui::MenuItem("Reset Graph View"))
            {
                m_canvasPan = Vec2::Zero();
                m_canvasZoom = 1.0f;
            }

            if (ImGui::MenuItem("Cancel Pending Transition", nullptr, false, m_pendingTransitionFromState != -2))
            {
                m_pendingTransitionFromState = -2;
            }

            ImGui::EndPopup();
        }

        const float nodeWidth = 180.0f;
        const float nodeHeight = 84.0f;
        const float spacingX = 220.0f;
        const float spacingY = 136.0f;
        const float visibleWidthInGraphUnits = canvasSize.x / std::max(0.001f, m_canvasZoom);
        const i32 columns = std::max(1, static_cast<i32>((visibleWidthInGraphUnits - 24.0f) / spacingX));

        if (m_stateNodePositions.size() != animator->stateMachine.states.size())
        {
            const usize previousSize = m_stateNodePositions.size();
            m_stateNodePositions.resize(animator->stateMachine.states.size(), Vec2::Zero());

            for (usize i = previousSize; i < m_stateNodePositions.size(); ++i)
            {
                const i32 idx = static_cast<i32>(i);
                const i32 row = idx / columns;
                const i32 col = idx % columns;
                m_stateNodePositions[i] = Vec2(
                    24.0f + static_cast<f32>(col) * spacingX,
                    24.0f + static_cast<f32>(row) * spacingY);
            }
        }

        drawList->PushClipRect(canvasOrigin, canvasMax, true);

        const float gridStep = 40.0f;
        const float firstGridX = std::floor((-m_canvasPan.x) / gridStep) * gridStep;
        for (float gridX = firstGridX;; gridX += gridStep)
        {
            const float x = canvasOrigin.x + (gridX + m_canvasPan.x) * m_canvasZoom;
            if (x > canvasMax.x)
            {
                break;
            }
            if (x >= canvasOrigin.x)
            {
                drawList->AddLine(ImVec2(x, canvasOrigin.y), ImVec2(x, canvasMax.y), IM_COL32(65, 65, 70, 60), 1.0f);
            }
        }

        const float firstGridY = std::floor((-m_canvasPan.y) / gridStep) * gridStep;
        for (float gridY = firstGridY;; gridY += gridStep)
        {
            const float y = canvasOrigin.y + (gridY + m_canvasPan.y) * m_canvasZoom;
            if (y > canvasMax.y)
            {
                break;
            }
            if (y >= canvasOrigin.y)
            {
                drawList->AddLine(ImVec2(canvasOrigin.x, y), ImVec2(canvasMax.x, y), IM_COL32(65, 65, 70, 60), 1.0f);
            }
        }

        i32 anyStateLane = 0;
        for (const Scene::AnimatorTransition& transition : animator->stateMachine.transitions)
        {
            if (transition.toStateIndex < 0 || static_cast<usize>(transition.toStateIndex) >= m_stateNodePositions.size())
            {
                continue;
            }

            ImVec2 start = GraphToScreen(
                Vec2(-24.0f, 28.0f + static_cast<float>(anyStateLane) * 18.0f),
                canvasOrigin,
                m_canvasPan,
                m_canvasZoom);
            if (transition.fromStateIndex >= 0 && static_cast<usize>(transition.fromStateIndex) < m_stateNodePositions.size())
            {
                const Vec2& fromPos = m_stateNodePositions[static_cast<usize>(transition.fromStateIndex)];
                start = GraphToScreen(
                    Vec2(fromPos.x + nodeWidth, fromPos.y + nodeHeight * 0.5f),
                    canvasOrigin,
                    m_canvasPan,
                    m_canvasZoom);
            }
            else
            {
                ++anyStateLane;
            }

            const Vec2& toPos = m_stateNodePositions[static_cast<usize>(transition.toStateIndex)];
            const ImVec2 end = GraphToScreen(
                Vec2(toPos.x, toPos.y + nodeHeight * 0.5f),
                canvasOrigin,
                m_canvasPan,
                m_canvasZoom);
            const f32 tangent = 80.0f * m_canvasZoom;
            const ImVec2 cp1 = ImVec2(start.x + tangent, start.y);
            const ImVec2 cp2 = ImVec2(end.x - tangent, end.y);

            const bool isActiveEdge =
                animator->transitioning
                && transition.fromStateIndex == animator->sourceStateIndex
                && transition.toStateIndex == animator->targetStateIndex;

            ImU32 edgeColor = transition.canInterrupt ? IM_COL32(245, 207, 90, 220) : IM_COL32(120, 182, 255, 220);
            if (isActiveEdge)
            {
                edgeColor = IM_COL32(125, 255, 180, 245);
            }
            drawList->AddBezierCubic(start, cp1, cp2, end, edgeColor, 2.0f);

            char edgeLabel[64]{};
            std::snprintf(edgeLabel, sizeof(edgeLabel), "%.2fs | %u", transition.duration, static_cast<u32>(transition.conditions.size()));
            const ImVec2 labelPos = ImVec2((cp1.x + cp2.x) * 0.5f - 14.0f, (cp1.y + cp2.y) * 0.5f - 8.0f);
            drawList->AddText(labelPos, IM_COL32(230, 230, 230, 220), edgeLabel);
        }

        i32 deleteStateIndex = -1;
        const f32 transitionAlpha =
            (animator->transitioning && animator->transitionDuration > 0.0f)
                ? std::clamp(animator->transitionTime / animator->transitionDuration, 0.0f, 1.0f)
                : 0.0f;

        for (i32 i = 0; i < static_cast<i32>(animator->stateMachine.states.size()); ++i)
        {
            const Scene::AnimatorState& node = animator->stateMachine.states[static_cast<usize>(i)];
            const Vec2& nodeGraphPos = m_stateNodePositions[static_cast<usize>(i)];
            const ImVec2 nodeMin = GraphToScreen(nodeGraphPos, canvasOrigin, m_canvasPan, m_canvasZoom);
            const ImVec2 nodeSize = ImVec2(nodeWidth * m_canvasZoom, nodeHeight * m_canvasZoom);
            const ImVec2 nodeMax = ImVec2(nodeMin.x + nodeSize.x, nodeMin.y + nodeSize.y);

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

            if (animator->transitioning && animator->transitionDuration > 0.0f)
            {
                bool drawProgress = false;
                f32 progress = 0.0f;
                ImU32 progressColor = IM_COL32(120, 210, 255, 240);

                if (animator->sourceStateIndex == i)
                {
                    drawProgress = true;
                    progress = 1.0f - transitionAlpha;
                    progressColor = IM_COL32(230, 170, 95, 240);
                }
                else if (animator->targetStateIndex == i)
                {
                    drawProgress = true;
                    progress = transitionAlpha;
                    progressColor = IM_COL32(125, 230, 155, 240);
                }

                if (drawProgress)
                {
                    const ImVec2 barMin = ImVec2(nodeMin.x + 8.0f, nodeMax.y - 14.0f);
                    const ImVec2 barMax = ImVec2(nodeMax.x - 8.0f, nodeMax.y - 8.0f);
                    drawList->AddRectFilled(barMin, barMax, IM_COL32(40, 40, 45, 220), 2.0f);

                    const f32 fillWidth = (barMax.x - barMin.x) * std::clamp(progress, 0.0f, 1.0f);
                    drawList->AddRectFilled(barMin,
                                            ImVec2(barMin.x + fillWidth, barMax.y),
                                            progressColor,
                                            2.0f);
                }
            }

            ImGui::PushID(i);
            ImGui::SetCursorScreenPos(nodeMin);
            if (ImGui::InvisibleButton("AnimationGraphStateNode", nodeSize))
            {
                if (m_pendingTransitionFromState != -2 && m_pendingTransitionFromState != i)
                {
                    if (!TransitionExists(*animator, m_pendingTransitionFromState, i))
                    {
                        Scene::AnimatorTransition transition{};
                        transition.fromStateIndex = m_pendingTransitionFromState;
                        transition.toStateIndex = i;
                        transition.duration = 0.15f;
                        transition.hasExitTime = false;
                        transition.exitTime = 0.0f;
                        transition.canInterrupt = false;
                        animator->stateMachine.transitions.push_back(transition);
                    }

                    m_pendingTransitionFromState = -2;
                }

                m_selectedStateIndex = i;
            }

            if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f))
            {
                m_stateNodePositions[static_cast<usize>(i)].x += io.MouseDelta.x / std::max(0.001f, m_canvasZoom);
                m_stateNodePositions[static_cast<usize>(i)].y += io.MouseDelta.y / std::max(0.001f, m_canvasZoom);
            }

            if (ImGui::BeginPopupContextItem("AnimationGraphStateNodeContext"))
            {
                if (ImGui::MenuItem("Create Transition From This State"))
                {
                    m_pendingTransitionFromState = i;
                }

                if (ImGui::MenuItem("Create Transition From Any State"))
                {
                    m_pendingTransitionFromState = -1;
                }

                if (ImGui::MenuItem("Set As Default"))
                {
                    animator->stateMachine.defaultStateIndex = i;
                }

                if (ImGui::MenuItem("Delete State"))
                {
                    deleteStateIndex = i;
                }

                ImGui::EndPopup();
            }

            if (ImGui::IsItemHovered())
            {
                ImGui::BeginTooltip();
                ImGui::Text("State: %s", ResolveStateName(animator->stateMachine.states, i));
                ImGui::Text("Outgoing: %d", CountOutgoingTransitions(*animator, i));
                ImGui::Text("Incoming: %d", CountIncomingTransitions(*animator, i));
                if (m_pendingTransitionFromState != -2)
                {
                    ImGui::Separator();
                    ImGui::TextUnformatted("Left-click to assign target.");
                }
                ImGui::EndTooltip();
            }
            ImGui::PopID();
        }

        if (deleteStateIndex >= 0)
        {
            RemoveStateAndFixTransitions(*animator, deleteStateIndex);
            if (static_cast<usize>(deleteStateIndex) < m_stateNodePositions.size())
            {
                m_stateNodePositions.erase(m_stateNodePositions.begin() + deleteStateIndex);
            }

            if (m_pendingTransitionFromState == deleteStateIndex)
            {
                m_pendingTransitionFromState = -2;
            }
            else if (m_pendingTransitionFromState > deleteStateIndex)
            {
                --m_pendingTransitionFromState;
            }

            if (!animator->stateMachine.states.empty())
            {
                m_selectedStateIndex =
                    std::clamp(m_selectedStateIndex,
                               0,
                               static_cast<i32>(animator->stateMachine.states.size()) - 1);
            }
        }

        if (CountAnyStateTransitions(*animator) > 0)
        {
            drawList->AddText(
                ImVec2(canvasOrigin.x + 8.0f, canvasOrigin.y + 6.0f),
                IM_COL32(240, 210, 110, 255),
                "Any State");
        }

        drawList->PopClipRect();
    }
    ImGui::EndChild();

    if (animator->stateMachine.states.empty())
    {
        ImGui::TextDisabled("No states remain. Add states in Animator State Machine panel.");
        ImGui::End();
        return;
    }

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
    i32 removeTransitionIndex = -1;
    for (i32 i = 0; i < static_cast<i32>(animator->stateMachine.transitions.size()); ++i)
    {
        const Scene::AnimatorTransition& transition = animator->stateMachine.transitions[static_cast<usize>(i)];
        if (transition.fromStateIndex != m_selectedStateIndex && transition.fromStateIndex != -1)
        {
            continue;
        }

        ImGui::PushID(i);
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
        ImGui::SameLine();
        if (ImGui::SmallButton("Remove##TransitionLine"))
        {
            removeTransitionIndex = i;
        }

        ImGui::PopID();
        foundTransition = true;
    }

    if (removeTransitionIndex >= 0 && static_cast<usize>(removeTransitionIndex) < animator->stateMachine.transitions.size())
    {
        animator->stateMachine.transitions.erase(animator->stateMachine.transitions.begin() + removeTransitionIndex);
    }

    if (!foundTransition)
    {
        ImGui::TextDisabled("No transitions from this state.");
    }

    ImGui::SeparatorText("Live Parameters");
    if (animator->parameters.empty())
    {
        ImGui::TextDisabled("No animator parameters configured.");
    }
    else
    {
        for (i32 i = 0; i < static_cast<i32>(animator->parameters.size()); ++i)
        {
            Scene::AnimatorParameter& parameter = animator->parameters[static_cast<usize>(i)];
            const char* parameterName = parameter.name.empty() ? "<unnamed>" : parameter.name.c_str();

            ImGui::PushID(i);
            ImGui::AlignTextToFramePadding();
            ImGui::Text("%s (%s)", parameterName, ParameterTypeLabel(parameter.type));
            ImGui::SameLine();

            switch (parameter.type)
            {
                case Scene::AnimatorParameterType::Float:
                    ImGui::SetNextItemWidth(220.0f);
                    static_cast<void>(ImGui::DragFloat("##LiveFloat", &parameter.floatValue, 0.01f, -1000.0f, 1000.0f, "%.3f"));
                    break;
                case Scene::AnimatorParameterType::Int:
                    ImGui::SetNextItemWidth(220.0f);
                    static_cast<void>(ImGui::DragInt("##LiveInt", &parameter.intValue, 1.0f, -1000, 1000));
                    break;
                case Scene::AnimatorParameterType::Bool:
                    static_cast<void>(ImGui::Checkbox("##LiveBool", &parameter.boolValue));
                    break;
                case Scene::AnimatorParameterType::Trigger:
                {
                    if (ImGui::Button("Arm Trigger##LiveTrigger"))
                    {
                        parameter.triggerArmed = true;
                    }
                    ImGui::SameLine();
                    ImGui::TextDisabled(parameter.triggerArmed ? "armed" : "idle");
                    break;
                }
                default:
                    break;
            }

            ImGui::PopID();
        }
    }

    ImGui::SeparatorText("Blend Parameter Probe");
    f32 blendProbe = 0.0f;
    if (TryGetNumericParameterValue(*animator, selectedState.blendTree.parameterX, blendProbe))
    {
        ImGui::Text("%s = %.3f", selectedState.blendTree.parameterX.c_str(), blendProbe);
    }
    else if (!selectedState.blendTree.parameterX.empty())
    {
        ImGui::TextDisabled("%s parameter not available for runtime probe.", selectedState.blendTree.parameterX.c_str());
    }

    ImGui::End();
}

} // namespace Genesis::Editor
