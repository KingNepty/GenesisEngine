/// @file AnimatorStateMachinePanel.cpp
/// @brief Animator state-machine authoring panel implementation.

#include <Genesis/Editor/Panels/AnimatorStateMachinePanel.h>

#include <Genesis/Editor/ImGuiPanelHelpers.h>
#include <Genesis/Editor/EditorState.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/Scene/SkeletalAnimationComponent.h>

#include <imgui.h>

#include <algorithm>
#include <climits>
#include <cstdio>
#include <string>
#include <vector>

namespace Genesis::Editor
{

namespace
{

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

[[nodiscard]] const char* ConditionOpLabel(Scene::AnimatorConditionOp op)
{
    switch (op)
    {
        case Scene::AnimatorConditionOp::Greater: return "Greater";
        case Scene::AnimatorConditionOp::Less: return "Less";
        case Scene::AnimatorConditionOp::Equal: return "Equal";
        case Scene::AnimatorConditionOp::NotEqual: return "Not Equal";
        case Scene::AnimatorConditionOp::True: return "True";
        case Scene::AnimatorConditionOp::False: return "False";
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

[[nodiscard]] const Scene::AnimatorParameter* FindParameter(const Scene::AnimatorComponent& animator, const std::string& name)
{
    for (const Scene::AnimatorParameter& parameter : animator.parameters)
    {
        if (parameter.name == name)
        {
            return &parameter;
        }
    }

    return nullptr;
}

[[nodiscard]] bool DrawStateIndexCombo(const char* label,
                                       i32& ioIndex,
                                       const std::vector<Scene::AnimatorState>& states,
                                       bool allowAnyState)
{
    const char* preview = "<invalid>";
    if (allowAnyState && ioIndex == -1)
    {
        preview = "Any State";
    }
    else
    {
        preview = ResolveStateName(states, ioIndex);
    }

    if (!ImGui::BeginCombo(label, preview))
    {
        return false;
    }

    bool changed = false;
    if (allowAnyState)
    {
        const bool selectedAny = (ioIndex == -1);
        if (ImGui::Selectable("Any State", selectedAny))
        {
            ioIndex = -1;
            changed = true;
        }
        if (selectedAny)
        {
            ImGui::SetItemDefaultFocus();
        }
    }

    for (i32 i = 0; i < static_cast<i32>(states.size()); ++i)
    {
        char stateLabel[192]{};
        const Scene::AnimatorState& state = states[static_cast<usize>(i)];
        if (state.name.empty())
        {
            std::snprintf(stateLabel, sizeof(stateLabel), "State %d", i);
        }
        else
        {
            std::snprintf(stateLabel, sizeof(stateLabel), "%d: %s", i, state.name.c_str());
        }

        const bool selected = (ioIndex == i);
        if (ImGui::Selectable(stateLabel, selected))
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

[[nodiscard]] bool DrawParameterNameCombo(const char* label,
                                          std::string& ioName,
                                          const Scene::AnimatorComponent& animator)
{
    const char* preview = ioName.empty() ? "<none>" : ioName.c_str();
    if (!ImGui::BeginCombo(label, preview))
    {
        return false;
    }

    bool changed = false;
    const bool noneSelected = ioName.empty();
    if (ImGui::Selectable("<none>", noneSelected))
    {
        ioName.clear();
        changed = true;
    }
    if (noneSelected)
    {
        ImGui::SetItemDefaultFocus();
    }

    for (const Scene::AnimatorParameter& parameter : animator.parameters)
    {
        const bool selected = (parameter.name == ioName);
        if (ImGui::Selectable(parameter.name.c_str(), selected))
        {
            ioName = parameter.name;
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

[[nodiscard]] std::string BuildUniqueParameterName(const Scene::AnimatorComponent& animator)
{
    i32 suffix = static_cast<i32>(animator.parameters.size());
    while (true)
    {
        char candidate[64]{};
        std::snprintf(candidate, sizeof(candidate), "Param%d", suffix);

        bool found = false;
        for (const Scene::AnimatorParameter& parameter : animator.parameters)
        {
            if (parameter.name == candidate)
            {
                found = true;
                break;
            }
        }

        if (!found)
        {
            return std::string(candidate);
        }

        ++suffix;
    }
}

[[nodiscard]] std::string BuildUniqueStateName(const Scene::AnimatorComponent& animator)
{
    i32 suffix = static_cast<i32>(animator.stateMachine.states.size());
    while (true)
    {
        char candidate[64]{};
        std::snprintf(candidate, sizeof(candidate), "State%d", suffix);

        bool found = false;
        for (const Scene::AnimatorState& state : animator.stateMachine.states)
        {
            if (state.name == candidate)
            {
                found = true;
                break;
            }
        }

        if (!found)
        {
            return std::string(candidate);
        }

        ++suffix;
    }
}

void RemoveStateAndRemapTransitions(Scene::AnimatorComponent& animator, i32 removedStateIndex)
{
    if (removedStateIndex < 0 || static_cast<usize>(removedStateIndex) >= animator.stateMachine.states.size())
    {
        return;
    }

    animator.stateMachine.states.erase(animator.stateMachine.states.begin() + removedStateIndex);

    for (usize i = 0; i < animator.stateMachine.transitions.size();)
    {
        Scene::AnimatorTransition& transition = animator.stateMachine.transitions[i];

        if (transition.toStateIndex == removedStateIndex
            || transition.fromStateIndex == removedStateIndex)
        {
            animator.stateMachine.transitions.erase(animator.stateMachine.transitions.begin() + static_cast<i32>(i));
            continue;
        }

        if (transition.fromStateIndex > removedStateIndex)
        {
            --transition.fromStateIndex;
        }
        if (transition.toStateIndex > removedStateIndex)
        {
            --transition.toStateIndex;
        }

        ++i;
    }

    const i32 stateCount = static_cast<i32>(animator.stateMachine.states.size());
    if (stateCount <= 0)
    {
        animator.stateMachine.defaultStateIndex = 0;
        animator.currentStateIndex = -1;
        animator.sourceStateIndex = -1;
        animator.targetStateIndex = -1;
        animator.transitioning = false;
        animator.initialized = false;
        return;
    }

    animator.stateMachine.defaultStateIndex =
        std::clamp(animator.stateMachine.defaultStateIndex, 0, stateCount - 1);

    auto remapStateIndex = [stateCount, removedStateIndex](i32& ioIndex)
    {
        if (ioIndex < 0)
        {
            return;
        }

        if (ioIndex == removedStateIndex)
        {
            ioIndex = std::clamp(removedStateIndex, 0, stateCount - 1);
            return;
        }

        if (ioIndex > removedStateIndex)
        {
            --ioIndex;
        }

        ioIndex = std::clamp(ioIndex, 0, stateCount - 1);
    };

    remapStateIndex(animator.currentStateIndex);
    remapStateIndex(animator.sourceStateIndex);
    remapStateIndex(animator.targetStateIndex);
}

} // namespace

bool AnimatorStateMachinePanel::Draw(PanelDrawContext& ctx, bool* pOpen)
{
    if (!ImGui::Begin("Animator State Machine", pOpen))
    {
        ImGui::End();
        return false;
    }

    DrawContent(ctx);

    ImGui::End();
    return false;
}

void AnimatorStateMachinePanel::DrawContent(PanelDrawContext& ctx)
{
    EditorState& state = ctx.editorState;
    ECS::Registry& registry = *ctx.registry;

    if (!state.HasSelection() || !registry.IsAlive(state.selectedEntity))
    {
        ImGui::TextDisabled("Select an entity to edit animator state machine data.");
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
        return;
    }

    if (!registry.HasComponent<Scene::AnimationPlayerComponent>(entity))
    {
        ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f),
                           "AnimationPlayerComponent missing: AnimatorSystem will not drive this entity.");
        if (ImGui::Button("Add Animation Player Component"))
        {
            registry.AddComponent<Scene::AnimationPlayerComponent>(entity);
        }
        ImGui::Separator();
    }

    ImGui::Text("Runtime State: %s",
                (animator->currentStateIndex >= 0)
                    ? ResolveStateName(animator->stateMachine.states, animator->currentStateIndex)
                    : "<none>");
    ImGui::Text("Transitioning: %s", animator->transitioning ? "yes" : "no");
    ImGui::Text("State Time: %.3f", animator->stateTime);
    ImGui::Separator();

    if (ImGui::CollapsingHeader("Parameters", ImGuiTreeNodeFlags_DefaultOpen))
    {
        i32 parameterToRemove = -1;
        for (i32 i = 0; i < static_cast<i32>(animator->parameters.size()); ++i)
        {
            Scene::AnimatorParameter& parameter = animator->parameters[static_cast<usize>(i)];
            ImGui::PushID(i);

            char headerLabel[128]{};
            std::snprintf(headerLabel,
                          sizeof(headerLabel),
                          "%s (%s)",
                          parameter.name.empty() ? "<unnamed>" : parameter.name.c_str(),
                          ParameterTypeLabel(parameter.type));

            if (ImGui::TreeNodeEx("##AnimatorParameterNode", ImGuiTreeNodeFlags_None, "%s", headerLabel))
            {
                if (BeginPropertyGrid("ParamGrid"))
                {
                    char nameBuffer[128]{};
                    std::snprintf(nameBuffer, sizeof(nameBuffer), "%s", parameter.name.c_str());
                    DrawPropertyRowLabel("Name");
                    if (ImGui::InputText("##Name", nameBuffer, sizeof(nameBuffer)))
                    {
                        parameter.name = nameBuffer;
                    }

                    int type = static_cast<int>(parameter.type);
                    DrawPropertyRowLabel("Type");
                    if (ImGui::Combo("##Type", &type, "Float\0Int\0Bool\0Trigger\0"))
                    {
                        parameter.type = static_cast<Scene::AnimatorParameterType>(std::clamp(type, 0, 3));
                    }

                    switch (parameter.type)
                    {
                        case Scene::AnimatorParameterType::Float:
                            DrawPropertyDragFloat("Value", &parameter.floatValue, 0.01f, -10000.0f, 10000.0f, "%.3f");
                            break;
                        case Scene::AnimatorParameterType::Int:
                            DrawPropertyDragInt("Value", &parameter.intValue, 1.0f, INT_MIN, INT_MAX);
                            break;
                        case Scene::AnimatorParameterType::Bool:
                            DrawPropertyCheckbox("Value", &parameter.boolValue);
                            break;
                        case Scene::AnimatorParameterType::Trigger:
                            DrawPropertyCheckbox("Armed", &parameter.triggerArmed);
                            break;
                        default:
                            break;
                    }
                    EndPropertyGrid();
                }

                if (parameter.type == Scene::AnimatorParameterType::Trigger)
                {
                    ImGui::SameLine();
                    if (ImGui::Button("Fire"))
                    {
                        parameter.triggerArmed = true;
                    }
                }

                if (ImGui::Button("Remove Parameter"))
                {
                    parameterToRemove = i;
                }

                ImGui::TreePop();
            }

            ImGui::PopID();
        }

        if (parameterToRemove >= 0)
        {
            animator->parameters.erase(animator->parameters.begin() + parameterToRemove);
        }

        if (ImGui::Button("Add Parameter"))
        {
            Scene::AnimatorParameter parameter{};
            parameter.name = BuildUniqueParameterName(*animator);
            parameter.type = Scene::AnimatorParameterType::Float;
            animator->parameters.push_back(static_cast<Scene::AnimatorParameter&&>(parameter));
        }
    }

    if (ImGui::CollapsingHeader("States", ImGuiTreeNodeFlags_DefaultOpen))
    {
        if (animator->stateMachine.states.empty())
        {
            ImGui::TextDisabled("No states. Add at least one state to animate.");
        }
        else
        {
            i32 defaultStateIndex = animator->stateMachine.defaultStateIndex;
            if (DrawStateIndexCombo("Default State", defaultStateIndex, animator->stateMachine.states, false))
            {
                animator->stateMachine.defaultStateIndex = defaultStateIndex;
            }
        }

        i32 stateToRemove = -1;
        for (i32 i = 0; i < static_cast<i32>(animator->stateMachine.states.size()); ++i)
        {
            Scene::AnimatorState& stateEntry = animator->stateMachine.states[static_cast<usize>(i)];
            ImGui::PushID(i);

            char headerLabel[160]{};
            std::snprintf(headerLabel,
                          sizeof(headerLabel),
                          "State %d: %s",
                          i,
                          stateEntry.name.empty() ? "<unnamed>" : stateEntry.name.c_str());

            if (ImGui::TreeNodeEx("##AnimatorStateNode", ImGuiTreeNodeFlags_None, "%s", headerLabel))
            {
                if (BeginPropertyGrid("StateGrid"))
                {
                    char stateNameBuffer[128]{};
                    std::snprintf(stateNameBuffer, sizeof(stateNameBuffer), "%s", stateEntry.name.c_str());
                    DrawPropertyRowLabel("Name");
                    if (ImGui::InputText("##Name", stateNameBuffer, sizeof(stateNameBuffer)))
                    {
                        stateEntry.name = stateNameBuffer;
                    }

                    DrawPropertyDragFloat("Speed Multiplier", &stateEntry.speedMultiplier, 0.01f, 0.0f, 4.0f, "%.3f");
                    DrawPropertyCheckbox("Loop", &stateEntry.loop);
                    EndPropertyGrid();
                }

                ImGui::Text("Blend tree is edited in the Animator Blend Tree panel.");

                if (ImGui::Button("Remove State"))
                {
                    stateToRemove = i;
                }

                ImGui::TreePop();
            }

            ImGui::PopID();
        }

        if (stateToRemove >= 0)
        {
            RemoveStateAndRemapTransitions(*animator, stateToRemove);
        }

        if (ImGui::Button("Add State"))
        {
            Scene::AnimatorState stateEntry{};
            stateEntry.name = BuildUniqueStateName(*animator);
            stateEntry.speedMultiplier = 1.0f;
            stateEntry.loop = true;
            animator->stateMachine.states.push_back(static_cast<Scene::AnimatorState&&>(stateEntry));
            if (static_cast<i32>(animator->stateMachine.states.size()) == 1)
            {
                animator->stateMachine.defaultStateIndex = 0;
            }
        }
    }

    if (ImGui::CollapsingHeader("Transitions", ImGuiTreeNodeFlags_DefaultOpen))
    {
        if (animator->stateMachine.states.empty())
        {
            ImGui::Text("Create states before transitions.");
        }

        i32 transitionToRemove = -1;
        for (i32 i = 0; i < static_cast<i32>(animator->stateMachine.transitions.size()); ++i)
        {
            Scene::AnimatorTransition& transition = animator->stateMachine.transitions[static_cast<usize>(i)];
            ImGui::PushID(i);

            char transitionHeader[192]{};
            std::snprintf(transitionHeader,
                          sizeof(transitionHeader),
                          "%s -> %s",
                          (transition.fromStateIndex == -1)
                              ? "Any State"
                              : ResolveStateName(animator->stateMachine.states, transition.fromStateIndex),
                          ResolveStateName(animator->stateMachine.states, transition.toStateIndex));

            if (ImGui::TreeNodeEx("##AnimatorTransitionNode", ImGuiTreeNodeFlags_None, "%s", transitionHeader))
            {
                if (BeginPropertyGrid("TransGrid"))
                {
                    DrawPropertyRowLabel("From");
                    static_cast<void>(DrawStateIndexCombo("##From", transition.fromStateIndex, animator->stateMachine.states, true));

                    DrawPropertyRowLabel("To");
                    static_cast<void>(DrawStateIndexCombo("##To", transition.toStateIndex, animator->stateMachine.states, false));

                    DrawPropertyDragFloat("Duration", &transition.duration, 0.01f, 0.0f, 5.0f, "%.3f");
                    transition.duration = std::max(transition.duration, 0.0f);

                    DrawPropertyCheckbox("Has Exit Time", &transition.hasExitTime);
                    if (transition.hasExitTime)
                    {
                        DrawPropertyDragFloat("Exit Time", &transition.exitTime, 0.01f, 0.0f, 1.0f, "%.3f");
                        transition.exitTime = std::clamp(transition.exitTime, 0.0f, 1.0f);
                    }

                    DrawPropertyCheckbox("Can Interrupt", &transition.canInterrupt);
                    EndPropertyGrid();
                }

                ImGui::SeparatorText("Conditions");
                i32 conditionToRemove = -1;
                for (i32 conditionIndex = 0;
                     conditionIndex < static_cast<i32>(transition.conditions.size());
                     ++conditionIndex)
                {
                    Scene::AnimatorCondition& condition = transition.conditions[static_cast<usize>(conditionIndex)];
                    ImGui::PushID(conditionIndex);

                    if (BeginPropertyGrid("CondGrid"))
                    {
                        DrawPropertyRowLabel("Parameter");
                        static_cast<void>(DrawParameterNameCombo("##Parameter", condition.parameter, *animator));

                        int op = static_cast<int>(condition.op);
                        DrawPropertyRowLabel("Op");
                        if (ImGui::Combo("##Op", &op, "Greater\0Less\0Equal\0Not Equal\0True\0False\0"))
                        {
                            condition.op = static_cast<Scene::AnimatorConditionOp>(std::clamp(op, 0, 5));
                        }

                        const Scene::AnimatorParameter* parameter = FindParameter(*animator, condition.parameter);
                        const Scene::AnimatorParameterType parameterType =
                            (parameter != nullptr) ? parameter->type : Scene::AnimatorParameterType::Float;

                        if (condition.op == Scene::AnimatorConditionOp::Greater
                            || condition.op == Scene::AnimatorConditionOp::Less)
                        {
                            if (parameterType == Scene::AnimatorParameterType::Int)
                            {
                                DrawPropertyDragInt("Value", &condition.intValue, 1.0f, INT_MIN, INT_MAX);
                            }
                            else
                            {
                                DrawPropertyDragFloat("Value", &condition.floatValue, 0.01f, -10000.0f, 10000.0f, "%.3f");
                            }
                        }
                        else if (condition.op == Scene::AnimatorConditionOp::Equal
                                 || condition.op == Scene::AnimatorConditionOp::NotEqual)
                        {
                            switch (parameterType)
                            {
                                case Scene::AnimatorParameterType::Int:
                                    DrawPropertyDragInt("Value", &condition.intValue, 1.0f, INT_MIN, INT_MAX);
                                    break;
                                case Scene::AnimatorParameterType::Bool:
                                case Scene::AnimatorParameterType::Trigger:
                                    DrawPropertyCheckbox("Value", &condition.boolValue);
                                    break;
                                case Scene::AnimatorParameterType::Float:
                                default:
                                    DrawPropertyDragFloat("Value", &condition.floatValue, 0.01f, -10000.0f, 10000.0f, "%.3f");
                                    break;
                            }
                        }
                        EndPropertyGrid();
                    }

                    if (ImGui::Button("Remove Condition"))
                    {
                        conditionToRemove = conditionIndex;
                    }

                    ImGui::Separator();
                    ImGui::PopID();
                }

                if (conditionToRemove >= 0)
                {
                    transition.conditions.erase(transition.conditions.begin() + conditionToRemove);
                }

                if (ImGui::Button("Add Condition"))
                {
                    Scene::AnimatorCondition condition{};
                    if (!animator->parameters.empty())
                    {
                        condition.parameter = animator->parameters.front().name;
                    }
                    condition.op = Scene::AnimatorConditionOp::Equal;
                    condition.floatValue = 0.0f;
                    transition.conditions.push_back(static_cast<Scene::AnimatorCondition&&>(condition));
                }

                if (ImGui::Button("Remove Transition"))
                {
                    transitionToRemove = i;
                }

                ImGui::TreePop();
            }

            ImGui::PopID();
        }

        if (transitionToRemove >= 0)
        {
            animator->stateMachine.transitions.erase(animator->stateMachine.transitions.begin() + transitionToRemove);
        }

        if (!animator->stateMachine.states.empty() && ImGui::Button("Add Transition"))
        {
            Scene::AnimatorTransition transition{};
            transition.fromStateIndex = -1;
            transition.toStateIndex = 0;
            transition.duration = 0.15f;
            transition.hasExitTime = false;
            transition.exitTime = 0.0f;
            animator->stateMachine.transitions.push_back(static_cast<Scene::AnimatorTransition&&>(transition));
        }
    }

}

} // namespace Genesis::Editor
