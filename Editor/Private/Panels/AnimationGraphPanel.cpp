/// @file AnimationGraphPanel.cpp
/// @brief Animator graph visualization panel implementation.

#include <Genesis/Editor/Panels/AnimationGraphPanel.h>

#include <Genesis/Core/Log/Log.h>
#include <Genesis/Editor/EditorState.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/Platform/FileSystem.h>
#include <Genesis/Scene/AnimatorSource.h>
#include <Genesis/Scene/SkeletalAnimationComponent.h>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

namespace Genesis::Editor
{

namespace
{


static constexpr auto kLogCategory = Core::Log::Category::Editor;

[[nodiscard]] bool IsAbsolutePath(const char* path)
{
    if (path == nullptr || path[0] == '\0')
    {
        return false;
    }

    if (path[0] == '/' || path[0] == '\\')
    {
        return true;
    }

    return (((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z'))
        && path[1] == ':');
}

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

void AddState(Scene::AnimatorComponent& animator,
              Scene::AnimatorBlendTreeType blendTreeType,
              const Vec2& graphPosition,
              std::vector<Vec2>& stateNodePositions,
              i32& ioSelectedStateIndex)
{
    Scene::AnimatorState newState{};
    newState.name = BuildUniqueStateName(animator);
    newState.speedMultiplier = 1.0f;
    newState.loop = true;
    newState.blendTree.type = blendTreeType;

    animator.stateMachine.states.push_back(std::move(newState));

    stateNodePositions.push_back(graphPosition);
    ioSelectedStateIndex = static_cast<i32>(animator.stateMachine.states.size()) - 1;
}

[[nodiscard]] ImVec2 CubicBezierPoint(const ImVec2& p0,
                                      const ImVec2& p1,
                                      const ImVec2& p2,
                                      const ImVec2& p3,
                                      f32 t)
{
    const f32 u = 1.0f - t;
    const f32 tt = t * t;
    const f32 uu = u * u;
    const f32 uuu = uu * u;
    const f32 ttt = tt * t;

    return ImVec2(
        (uuu * p0.x) + (3.0f * uu * t * p1.x) + (3.0f * u * tt * p2.x) + (ttt * p3.x),
        (uuu * p0.y) + (3.0f * uu * t * p1.y) + (3.0f * u * tt * p2.y) + (ttt * p3.y));
}

[[nodiscard]] f32 DistanceSquaredPointToSegment(const ImVec2& point, const ImVec2& segmentA, const ImVec2& segmentB)
{
    const f32 abX = segmentB.x - segmentA.x;
    const f32 abY = segmentB.y - segmentA.y;
    const f32 apX = point.x - segmentA.x;
    const f32 apY = point.y - segmentA.y;
    const f32 abLenSqr = (abX * abX) + (abY * abY);
    if (abLenSqr <= 1e-6f)
    {
        const f32 dx = point.x - segmentA.x;
        const f32 dy = point.y - segmentA.y;
        return (dx * dx) + (dy * dy);
    }

    const f32 t = std::clamp(((apX * abX) + (apY * abY)) / abLenSqr, 0.0f, 1.0f);
    const f32 closestX = segmentA.x + (abX * t);
    const f32 closestY = segmentA.y + (abY * t);
    const f32 dx = point.x - closestX;
    const f32 dy = point.y - closestY;
    return (dx * dx) + (dy * dy);
}

[[nodiscard]] f32 DistanceSquaredPointToBezier(const ImVec2& point,
                                               const ImVec2& p0,
                                               const ImVec2& p1,
                                               const ImVec2& p2,
                                               const ImVec2& p3)
{
    f32 minDistanceSqr = std::numeric_limits<f32>::max();
    ImVec2 previous = p0;
    constexpr i32 kSamples = 24;
    for (i32 sample = 1; sample <= kSamples; ++sample)
    {
        const f32 t = static_cast<f32>(sample) / static_cast<f32>(kSamples);
        const ImVec2 current = CubicBezierPoint(p0, p1, p2, p3, t);
        minDistanceSqr = std::min(minDistanceSqr, DistanceSquaredPointToSegment(point, previous, current));
        previous = current;
    }

    return minDistanceSqr;
}

void DrawArrowHead(ImDrawList* drawList,
                   const ImVec2& tip,
                   const ImVec2& tangentDirection,
                   ImU32 color,
                   f32 scale)
{
    const f32 tangentLength = std::sqrt((tangentDirection.x * tangentDirection.x)
                                        + (tangentDirection.y * tangentDirection.y));
    if (tangentLength <= 1e-6f)
    {
        return;
    }

    const ImVec2 direction = ImVec2(tangentDirection.x / tangentLength, tangentDirection.y / tangentLength);
    const ImVec2 normal = ImVec2(-direction.y, direction.x);

    const ImVec2 back = ImVec2(tip.x - direction.x * (8.0f * scale), tip.y - direction.y * (8.0f * scale));
    const ImVec2 left = ImVec2(back.x + normal.x * (4.5f * scale), back.y + normal.y * (4.5f * scale));
    const ImVec2 right = ImVec2(back.x - normal.x * (4.5f * scale), back.y - normal.y * (4.5f * scale));
    drawList->AddTriangleFilled(tip, left, right, color);
}

} // namespace

void AnimationGraphPanel::Draw(EditorState& state, ECS::Registry& registry, bool* pOpen)
{
    if (!ImGui::Begin("Animation System", pOpen))
    {
        ImGui::End();
        return;
    }

    DrawContent(state, registry);

    ImGui::End();
}

bool AnimationGraphPanel::OpenAnimatorAssetFromPath(const char* assetPath,
                                                     const char* projectRoot)
{
    if (assetPath == nullptr || assetPath[0] == '\0')
    {
        return false;
    }

    char resolvedPath[1024] = {};
    if (IsAbsolutePath(assetPath))
    {
        std::snprintf(resolvedPath, sizeof(resolvedPath), "%s", assetPath);
    }
    else if (projectRoot != nullptr && projectRoot[0] != '\0')
    {
        std::snprintf(resolvedPath, sizeof(resolvedPath), "%s/%s", projectRoot, assetPath);
    }
    else
    {
        return false;
    }

    if (!Platform::FileExists(StringView(resolvedPath)))
    {
        return false;
    }

    Scene::AnimatorComponent loaded{};
    if (!Scene::LoadAnimatorFromGanimator(resolvedPath, loaded))
    {
        return false;
    }

    m_standaloneAnimator = static_cast<Scene::AnimatorComponent&&>(loaded);
    std::snprintf(m_standaloneAnimatorPath, sizeof(m_standaloneAnimatorPath), "%s", resolvedPath);
    m_hasStandaloneAnimator = true;
    return true;
}

void AnimationGraphPanel::UseSelectedEntityAnimator()
{
    m_hasStandaloneAnimator = false;
    m_standaloneAnimatorPath[0] = '\0';
}

void AnimationGraphPanel::DrawContent(EditorState& state, ECS::Registry& registry)
{
    ECS::Entity entity{};
    Scene::AnimatorComponent* animator = nullptr;
    if (m_hasStandaloneAnimator)
    {
        ImGui::TextDisabled("Editing .ganimator from Asset Browser");
        ImGui::TextWrapped("%s", m_standaloneAnimatorPath);

        if (ImGui::Button("Save .ganimator##AnimationSystem"))
        {
            if (Scene::SaveAnimatorToGanimator(m_standaloneAnimatorPath, m_standaloneAnimator))
            {
                GEN_LOG_INFO(kLogCategory,
                             "[AnimationSystem] Saved animator source file: %s",
                             m_standaloneAnimatorPath);
            }
            else
            {
                GEN_LOG_WARN(kLogCategory,
                             "[AnimationSystem] Failed to save animator source file: %s",
                             m_standaloneAnimatorPath);
            }
        }

        ImGui::SameLine();
        if (ImGui::Button("Use Selected Entity Animator##AnimationSystem"))
        {
            UseSelectedEntityAnimator();
        }
        ImGui::Separator();

        animator = &m_standaloneAnimator;
    }
    else
    {
        if (!state.HasSelection() || !registry.IsAlive(state.selectedEntity))
        {
            ImGui::TextDisabled("Select an entity or open a .ganimator asset to edit animation state graph data.");
            return;
        }

        entity = state.selectedEntity;
        animator = registry.TryGetComponent<Scene::AnimatorComponent>(entity);
        if (animator == nullptr)
        {
            ImGui::TextDisabled("Selected entity has no AnimatorComponent.");
            if (ImGui::Button("Add Animator Component##AnimationSystem"))
            {
                registry.AddComponent<Scene::AnimatorComponent>(entity);
                if (!registry.HasComponent<Scene::AnimationPlayerComponent>(entity))
                {
                    registry.AddComponent<Scene::AnimationPlayerComponent>(entity);
                }
            }
            return;
        }
    }

    const u32 ownerIndex = m_hasStandaloneAnimator ? 0xFFFFFFFEu : entity.index;
    const u32 ownerGeneration = m_hasStandaloneAnimator ? 0xFFFFFFFEu : entity.generation;
    const bool ownerChanged =
        m_layoutOwnerIndex != ownerIndex || m_layoutOwnerGeneration != ownerGeneration;
    if (ownerChanged)
    {
        m_layoutOwnerIndex = ownerIndex;
        m_layoutOwnerGeneration = ownerGeneration;
        m_stateNodePositions.clear();
        m_canvasPan = Vec2::Zero();
        m_canvasZoom = 1.0f;
        m_pendingTransitionFromState = -2;
        m_selectedStateIndex = 0;
        m_selectedTransitionIndex = -1;
    }

    if (animator->stateMachine.states.empty())
    {
        m_selectedStateIndex = 0;
        m_selectedTransitionIndex = -1;
    }
    else
    {
        m_selectedStateIndex = std::clamp(m_selectedStateIndex, 0, static_cast<i32>(animator->stateMachine.states.size()) - 1);
    }

    if (m_selectedTransitionIndex >= static_cast<i32>(animator->stateMachine.transitions.size()))
    {
        m_selectedTransitionIndex = -1;
    }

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

    if (!animator->stateMachine.states.empty())
    {
        i32 entryStateIndex = animator->stateMachine.defaultStateIndex;
        if (DrawStateIndexCombo("Entry State", entryStateIndex, animator->stateMachine.states, false))
        {
            animator->stateMachine.defaultStateIndex = entryStateIndex;
        }

        static_cast<void>(DrawStateCombo("Focus State", m_selectedStateIndex, animator->stateMachine.states));
    }
    else
    {
        ImGui::TextDisabled("No states yet. Right-click the graph canvas to create one.");
    }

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
    if (ImGui::BeginChild("AnimationGraphCanvas",
                          ImVec2(0.0f, graphHeight),
                          true,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
    {
        const ImVec2 canvasOrigin = ImGui::GetCursorScreenPos();
        const ImVec2 canvasSize = ImGui::GetContentRegionAvail();
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        const ImVec2 canvasMax = ImVec2(canvasOrigin.x + canvasSize.x, canvasOrigin.y + canvasSize.y);

        ImGui::SetCursorScreenPos(canvasOrigin);
        ImGui::Dummy(canvasSize);
        const bool canvasHovered =
            ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)
            && ImGui::IsMouseHoveringRect(canvasOrigin, canvasMax, true);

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

        const Vec2 entryNodeGraphPos(-220.0f, 30.0f);
        Vec2 exitNodeGraphPos(220.0f, 30.0f);
        if (!m_stateNodePositions.empty())
        {
            f32 maxStateX = m_stateNodePositions.front().x;
            for (const Vec2& statePos : m_stateNodePositions)
            {
                maxStateX = std::max(maxStateX, statePos.x);
            }

            exitNodeGraphPos.x = maxStateX + nodeWidth + 130.0f;
        }

        const ImVec2 entryNodeMin = GraphToScreen(entryNodeGraphPos, canvasOrigin, m_canvasPan, m_canvasZoom);
        const ImVec2 entryNodeMax = ImVec2(entryNodeMin.x + 110.0f * m_canvasZoom, entryNodeMin.y + 46.0f * m_canvasZoom);
        drawList->AddRectFilled(entryNodeMin, entryNodeMax, IM_COL32(52, 62, 84, 230), 5.0f);
        drawList->AddRect(entryNodeMin, entryNodeMax, IM_COL32(190, 210, 255, 240), 5.0f, 0, 2.0f);
        drawList->AddText(ImVec2(entryNodeMin.x + 14.0f, entryNodeMin.y + 13.0f), IM_COL32(235, 240, 255, 255), "Entry");

        const ImVec2 exitNodeMin = GraphToScreen(exitNodeGraphPos, canvasOrigin, m_canvasPan, m_canvasZoom);
        const ImVec2 exitNodeMax = ImVec2(exitNodeMin.x + 100.0f * m_canvasZoom, exitNodeMin.y + 46.0f * m_canvasZoom);
        drawList->AddRectFilled(exitNodeMin, exitNodeMax, IM_COL32(72, 54, 56, 230), 5.0f);
        drawList->AddRect(exitNodeMin, exitNodeMax, IM_COL32(255, 196, 170, 240), 5.0f, 0, 2.0f);
        drawList->AddText(ImVec2(exitNodeMin.x + 22.0f, exitNodeMin.y + 13.0f), IM_COL32(255, 236, 220, 255), "Exit");

        if (!animator->stateMachine.states.empty()
            && animator->stateMachine.defaultStateIndex >= 0
            && static_cast<usize>(animator->stateMachine.defaultStateIndex) < m_stateNodePositions.size())
        {
            const Vec2& defaultStatePos = m_stateNodePositions[static_cast<usize>(animator->stateMachine.defaultStateIndex)];
            const ImVec2 start = ImVec2(entryNodeMax.x, (entryNodeMin.y + entryNodeMax.y) * 0.5f);
            const ImVec2 end = GraphToScreen(
                Vec2(defaultStatePos.x, defaultStatePos.y + nodeHeight * 0.5f),
                canvasOrigin,
                m_canvasPan,
                m_canvasZoom);
            const f32 tangent = 70.0f * m_canvasZoom;
            const ImVec2 cp1 = ImVec2(start.x + tangent, start.y);
            const ImVec2 cp2 = ImVec2(end.x - tangent, end.y);
            const ImU32 entryEdgeColor = IM_COL32(238, 214, 125, 225);
            drawList->AddBezierCubic(start, cp1, cp2, end, entryEdgeColor, 2.0f);
            DrawArrowHead(drawList, end, ImVec2(end.x - cp2.x, end.y - cp2.y), entryEdgeColor, m_canvasZoom);
        }

        struct EdgeGeometry
        {
            i32 transitionIndex = -1;
            ImVec2 start{};
            ImVec2 cp1{};
            ImVec2 cp2{};
            ImVec2 end{};
        };

        std::vector<EdgeGeometry> edgeGeometries{};
        edgeGeometries.reserve(animator->stateMachine.transitions.size());

        i32 anyStateLane = 0;
        for (i32 transitionIndex = 0; transitionIndex < static_cast<i32>(animator->stateMachine.transitions.size()); ++transitionIndex)
        {
            const Scene::AnimatorTransition& transition = animator->stateMachine.transitions[static_cast<usize>(transitionIndex)];
            if (transition.toStateIndex < 0 || static_cast<usize>(transition.toStateIndex) >= m_stateNodePositions.size())
            {
                continue;
            }

            ImVec2 start = GraphToScreen(
                Vec2(entryNodeGraphPos.x + 110.0f, entryNodeGraphPos.y + 23.0f + static_cast<f32>(anyStateLane) * 18.0f),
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
            const bool isSelectedEdge = (m_selectedTransitionIndex == transitionIndex);

            ImU32 edgeColor = transition.canInterrupt ? IM_COL32(245, 207, 90, 220) : IM_COL32(120, 182, 255, 220);
            if (isActiveEdge)
            {
                edgeColor = IM_COL32(125, 255, 180, 245);
            }
            if (isSelectedEdge)
            {
                edgeColor = IM_COL32(255, 145, 108, 250);
            }

            drawList->AddBezierCubic(start, cp1, cp2, end, edgeColor, isSelectedEdge ? 3.0f : 2.0f);
            DrawArrowHead(drawList, end, ImVec2(end.x - cp2.x, end.y - cp2.y), edgeColor, m_canvasZoom);

            char edgeLabel[64]{};
            std::snprintf(edgeLabel, sizeof(edgeLabel), "%.2fs | %u", transition.duration, static_cast<u32>(transition.conditions.size()));
            const ImVec2 labelPos = ImVec2((cp1.x + cp2.x) * 0.5f - 14.0f, (cp1.y + cp2.y) * 0.5f - 8.0f);
            drawList->AddText(labelPos, IM_COL32(230, 230, 230, 220), edgeLabel);

            EdgeGeometry edge{};
            edge.transitionIndex = transitionIndex;
            edge.start = start;
            edge.cp1 = cp1;
            edge.cp2 = cp2;
            edge.end = end;
            edgeGeometries.push_back(edge);
        }

        i32 deleteStateIndex = -1;
        bool clickedStateNode = false;
        bool hoveredStateNode = false;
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
                drawList->AddText(ImVec2(nodeMin.x + 8.0f, nodeMin.y + 50.0f), IM_COL32(246, 210, 120, 255), "Entry");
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
            static_cast<void>(ImGui::InvisibleButton("AnimationGraphStateNode", nodeSize));
            if (ImGui::IsItemClicked(ImGuiMouseButton_Left))
            {
                clickedStateNode = true;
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
                m_selectedTransitionIndex = -1;
            }

            if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f))
            {
                m_stateNodePositions[static_cast<usize>(i)].x += io.MouseDelta.x / std::max(0.001f, m_canvasZoom);
                m_stateNodePositions[static_cast<usize>(i)].y += io.MouseDelta.y / std::max(0.001f, m_canvasZoom);
            }

            if (ImGui::BeginPopupContextItem("AnimationGraphStateNodeContext"))
            {
                if (ImGui::MenuItem("Start Transition Link"))
                {
                    m_pendingTransitionFromState = i;
                    m_selectedStateIndex = i;
                    m_selectedTransitionIndex = -1;
                }

                if (ImGui::MenuItem("Create Transition From Any State"))
                {
                    m_pendingTransitionFromState = -1;
                }

                if (ImGui::MenuItem("Set As Entry State"))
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
                hoveredStateNode = true;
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

        if (canvasHovered
            && !hoveredStateNode
            && ImGui::IsMouseClicked(ImGuiMouseButton_Right)
            && m_pendingTransitionFromState != -2)
        {
            m_pendingTransitionFromState = -2;
        }
        else if (canvasHovered && !hoveredStateNode && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
        {
            m_canvasContextSpawnGraphPos =
                ScreenToGraph(io.MousePos, canvasOrigin, m_canvasPan, m_canvasZoom);
            ImGui::OpenPopup("AnimationGraphCanvasContext");
        }

        if (m_pendingTransitionFromState != -2
            && !canvasHovered
            && (ImGui::IsMouseClicked(ImGuiMouseButton_Left)
                || ImGui::IsMouseClicked(ImGuiMouseButton_Right)))
        {
            m_pendingTransitionFromState = -2;
        }

        if (ImGui::BeginPopup("AnimationGraphCanvasContext"))
        {
            if (ImGui::BeginMenu("Create State"))
            {
                if (ImGui::MenuItem("Direct Clip"))
                {
                    AddState(*animator,
                             Scene::AnimatorBlendTreeType::DirectClip,
                             m_canvasContextSpawnGraphPos,
                             m_stateNodePositions,
                             m_selectedStateIndex);
                }
                if (ImGui::MenuItem("Blend 1D"))
                {
                    AddState(*animator,
                             Scene::AnimatorBlendTreeType::Blend1D,
                             m_canvasContextSpawnGraphPos,
                             m_stateNodePositions,
                             m_selectedStateIndex);
                }
                if (ImGui::MenuItem("Blend 2D"))
                {
                    AddState(*animator,
                             Scene::AnimatorBlendTreeType::Blend2D,
                             m_canvasContextSpawnGraphPos,
                             m_stateNodePositions,
                             m_selectedStateIndex);
                }

                ImGui::EndMenu();
            }

            ImGui::Separator();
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

        if (canvasHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !clickedStateNode)
        {
            i32 bestTransitionIndex = -1;
            f32 bestDistanceSqr = std::numeric_limits<f32>::max();
            for (const EdgeGeometry& edge : edgeGeometries)
            {
                const f32 distanceSqr = DistanceSquaredPointToBezier(
                    io.MousePos,
                    edge.start,
                    edge.cp1,
                    edge.cp2,
                    edge.end);
                if (distanceSqr < bestDistanceSqr)
                {
                    bestDistanceSqr = distanceSqr;
                    bestTransitionIndex = edge.transitionIndex;
                }
            }

            const f32 pickThreshold = 10.0f * m_canvasZoom;
            if (bestTransitionIndex >= 0 && bestDistanceSqr <= (pickThreshold * pickThreshold))
            {
                m_selectedTransitionIndex = bestTransitionIndex;
            }
            else
            {
                m_selectedTransitionIndex = -1;
            }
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

            m_selectedTransitionIndex = -1;
        }

        if (CountAnyStateTransitions(*animator) > 0)
        {
            drawList->AddText(
                ImVec2(canvasOrigin.x + 8.0f, canvasOrigin.y + 6.0f),
                IM_COL32(240, 210, 110, 255),
                "Any State");
        }

        if (m_pendingTransitionFromState != -2)
        {
            ImVec2 previewStart = ImVec2(entryNodeMax.x, (entryNodeMin.y + entryNodeMax.y) * 0.5f);
            if (m_pendingTransitionFromState >= 0
                && static_cast<usize>(m_pendingTransitionFromState) < m_stateNodePositions.size())
            {
                const Vec2& fromPos = m_stateNodePositions[static_cast<usize>(m_pendingTransitionFromState)];
                previewStart = GraphToScreen(
                    Vec2(fromPos.x + nodeWidth, fromPos.y + nodeHeight * 0.5f),
                    canvasOrigin,
                    m_canvasPan,
                    m_canvasZoom);
            }

            const ImVec2 previewEnd = io.MousePos;
            const f32 previewTangent = 80.0f * m_canvasZoom;
            const ImVec2 previewCp1 = ImVec2(previewStart.x + previewTangent, previewStart.y);
            const ImVec2 previewCp2 = ImVec2(previewEnd.x - previewTangent, previewEnd.y);
            const ImU32 previewColor = IM_COL32(245, 198, 92, 235);

            drawList->AddBezierCubic(previewStart, previewCp1, previewCp2, previewEnd, previewColor, 2.5f);
            DrawArrowHead(
                drawList,
                previewEnd,
                ImVec2(previewEnd.x - previewCp2.x, previewEnd.y - previewCp2.y),
                previewColor,
                m_canvasZoom);

            drawList->AddText(
                ImVec2(previewEnd.x + 10.0f, previewEnd.y - 18.0f),
                IM_COL32(245, 230, 175, 240),
                "Select target state");
        }

        drawList->AddText(
            ImVec2(canvasOrigin.x + 8.0f, canvasMax.y - 22.0f),
            IM_COL32(195, 195, 205, 210),
            "Right-click state -> Start Transition Link. Left-click target to create transition.");

        drawList->PopClipRect();
    }
    ImGui::EndChild();

    ImGui::Spacing();
    ImGui::SeparatorText("Graph Details");

    if (ImGui::CollapsingHeader("State Machine Parameters", ImGuiTreeNodeFlags_DefaultOpen))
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

            if (ImGui::TreeNodeEx("##AnimationGraphParameterNode", ImGuiTreeNodeFlags_None, "%s", headerLabel))
            {
                char nameBuffer[128]{};
                std::snprintf(nameBuffer, sizeof(nameBuffer), "%s", parameter.name.c_str());
                if (ImGui::InputText("Name##AnimationGraphParameter", nameBuffer, sizeof(nameBuffer)))
                {
                    parameter.name = nameBuffer;
                }

                int type = static_cast<int>(parameter.type);
                if (ImGui::Combo("Type##AnimationGraphParameter", &type, "Float\0Int\0Bool\0Trigger\0"))
                {
                    parameter.type = static_cast<Scene::AnimatorParameterType>(std::clamp(type, 0, 3));
                }

                switch (parameter.type)
                {
                    case Scene::AnimatorParameterType::Float:
                        ImGui::DragFloat("Float Value##AnimationGraphParameter", &parameter.floatValue, 0.01f, -10000.0f, 10000.0f, "%.3f");
                        break;
                    case Scene::AnimatorParameterType::Int:
                        ImGui::InputInt("Int Value##AnimationGraphParameter", &parameter.intValue);
                        break;
                    case Scene::AnimatorParameterType::Bool:
                        ImGui::Checkbox("Bool Value##AnimationGraphParameter", &parameter.boolValue);
                        break;
                    case Scene::AnimatorParameterType::Trigger:
                        ImGui::Checkbox("Armed##AnimationGraphParameter", &parameter.triggerArmed);
                        ImGui::SameLine();
                        if (ImGui::Button("Fire##AnimationGraphParameter"))
                        {
                            parameter.triggerArmed = true;
                        }
                        break;
                    default:
                        break;
                }

                if (ImGui::Button("Remove Parameter##AnimationGraph"))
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

        if (ImGui::Button("Add Parameter##AnimationGraph"))
        {
            Scene::AnimatorParameter parameter{};
            parameter.name = BuildUniqueParameterName(*animator);
            parameter.type = Scene::AnimatorParameterType::Float;
            animator->parameters.push_back(parameter);
        }
    }

    if (animator->stateMachine.states.empty())
    {
        ImGui::TextDisabled("No states remain. Create one from the graph context menu.");
        return;
    }

    Scene::AnimatorState& selectedState = animator->stateMachine.states[static_cast<usize>(m_selectedStateIndex)];

    if (ImGui::CollapsingHeader("State Details", ImGuiTreeNodeFlags_DefaultOpen))
    {
        char stateNameBuffer[128]{};
        std::snprintf(stateNameBuffer, sizeof(stateNameBuffer), "%s", selectedState.name.c_str());
        if (ImGui::InputText("State Name##AnimationGraph", stateNameBuffer, sizeof(stateNameBuffer)))
        {
            selectedState.name = stateNameBuffer;
        }

        ImGui::DragFloat("Speed Multiplier##AnimationGraph", &selectedState.speedMultiplier, 0.01f, 0.0f, 10.0f, "%.3f");
        ImGui::Checkbox("Loop##AnimationGraph", &selectedState.loop);

        if (ImGui::Button("Set As Entry State##AnimationGraph"))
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
    }

    if (ImGui::CollapsingHeader("Selected Transition", ImGuiTreeNodeFlags_DefaultOpen))
    {
        if (m_selectedTransitionIndex < 0
            || static_cast<usize>(m_selectedTransitionIndex) >= animator->stateMachine.transitions.size())
        {
            ImGui::TextDisabled("Select a transition arrow in the graph to edit it.");
        }
        else
        {
            Scene::AnimatorTransition& selectedTransition =
                animator->stateMachine.transitions[static_cast<usize>(m_selectedTransitionIndex)];

        const char* fromLabel = (selectedTransition.fromStateIndex == -1)
            ? "Entry/Any State"
            : ResolveStateName(animator->stateMachine.states, selectedTransition.fromStateIndex);
        const char* toLabel = ResolveStateName(animator->stateMachine.states, selectedTransition.toStateIndex);
        ImGui::Text("%s -> %s", fromLabel, toLabel);

        static_cast<void>(DrawStateIndexCombo("From##SelectedTransition", selectedTransition.fromStateIndex, animator->stateMachine.states, true));
        static_cast<void>(DrawStateIndexCombo("To##SelectedTransition", selectedTransition.toStateIndex, animator->stateMachine.states, false));

        if (selectedTransition.toStateIndex < 0)
        {
            selectedTransition.toStateIndex = 0;
        }
        selectedTransition.toStateIndex =
            std::clamp(selectedTransition.toStateIndex, 0, static_cast<i32>(animator->stateMachine.states.size()) - 1);

        ImGui::DragFloat("Duration##SelectedTransition", &selectedTransition.duration, 0.01f, 0.0f, 5.0f, "%.3f");
        selectedTransition.duration = std::max(selectedTransition.duration, 0.0f);
        ImGui::Checkbox("Has Exit Time##SelectedTransition", &selectedTransition.hasExitTime);
        if (selectedTransition.hasExitTime)
        {
            ImGui::DragFloat("Exit Time##SelectedTransition", &selectedTransition.exitTime, 0.01f, 0.0f, 1.0f, "%.3f");
            selectedTransition.exitTime = std::clamp(selectedTransition.exitTime, 0.0f, 1.0f);
        }
        ImGui::Checkbox("Can Interrupt##SelectedTransition", &selectedTransition.canInterrupt);

        ImGui::SeparatorText("Conditions");
        i32 conditionToRemove = -1;
        for (i32 conditionIndex = 0;
             conditionIndex < static_cast<i32>(selectedTransition.conditions.size());
             ++conditionIndex)
        {
            Scene::AnimatorCondition& condition = selectedTransition.conditions[static_cast<usize>(conditionIndex)];
            ImGui::PushID(conditionIndex);

            static_cast<void>(DrawParameterNameCombo("Parameter##SelectedTransition", condition.parameter, *animator));

            int op = static_cast<int>(condition.op);
            if (ImGui::Combo("Op##SelectedTransition", &op, "Greater\0Less\0Equal\0Not Equal\0True\0False\0"))
            {
                condition.op = static_cast<Scene::AnimatorConditionOp>(std::clamp(op, 0, 5));
            }

            const Scene::AnimatorParameter* parameter = FindParameterByName(*animator, condition.parameter);
            const Scene::AnimatorParameterType parameterType =
                (parameter != nullptr) ? parameter->type : Scene::AnimatorParameterType::Float;

            if (condition.op == Scene::AnimatorConditionOp::Greater
                || condition.op == Scene::AnimatorConditionOp::Less)
            {
                if (parameterType == Scene::AnimatorParameterType::Int)
                {
                    ImGui::InputInt("Value##SelectedTransition", &condition.intValue);
                }
                else
                {
                    ImGui::DragFloat("Value##SelectedTransition", &condition.floatValue, 0.01f, -10000.0f, 10000.0f, "%.3f");
                }
            }
            else if (condition.op == Scene::AnimatorConditionOp::Equal
                     || condition.op == Scene::AnimatorConditionOp::NotEqual)
            {
                switch (parameterType)
                {
                    case Scene::AnimatorParameterType::Int:
                        ImGui::InputInt("Value##SelectedTransition", &condition.intValue);
                        break;
                    case Scene::AnimatorParameterType::Bool:
                    case Scene::AnimatorParameterType::Trigger:
                        ImGui::Checkbox("Value##SelectedTransition", &condition.boolValue);
                        break;
                    case Scene::AnimatorParameterType::Float:
                    default:
                        ImGui::DragFloat("Value##SelectedTransition", &condition.floatValue, 0.01f, -10000.0f, 10000.0f, "%.3f");
                        break;
                }
            }

            if (ImGui::Button("Remove Condition##SelectedTransition"))
            {
                conditionToRemove = conditionIndex;
            }

            ImGui::Separator();
            ImGui::PopID();
        }

        if (conditionToRemove >= 0)
        {
            selectedTransition.conditions.erase(selectedTransition.conditions.begin() + conditionToRemove);
        }

        if (ImGui::Button("Add Condition##SelectedTransition"))
        {
            Scene::AnimatorCondition condition{};
            if (!animator->parameters.empty())
            {
                condition.parameter = animator->parameters.front().name;
            }
            condition.op = Scene::AnimatorConditionOp::Equal;
            condition.floatValue = 0.0f;
            selectedTransition.conditions.push_back(condition);
        }

        const Scene::AnimatorState* fromState = nullptr;
        if (selectedTransition.fromStateIndex >= 0
            && static_cast<usize>(selectedTransition.fromStateIndex) < animator->stateMachine.states.size())
        {
            fromState = &animator->stateMachine.states[static_cast<usize>(selectedTransition.fromStateIndex)];
        }

        const Scene::AnimatorState* toState = nullptr;
        if (selectedTransition.toStateIndex >= 0
            && static_cast<usize>(selectedTransition.toStateIndex) < animator->stateMachine.states.size())
        {
            toState = &animator->stateMachine.states[static_cast<usize>(selectedTransition.toStateIndex)];
        }

        ImGui::SeparatorText("Blend Tree Parameters");
        if (fromState != nullptr)
        {
            ImGui::Text("From Type: %s", BlendTreeTypeLabel(fromState->blendTree.type));
            ImGui::Text("From Param X: %s", fromState->blendTree.parameterX.empty() ? "<none>" : fromState->blendTree.parameterX.c_str());
            ImGui::Text("From Param Y: %s", fromState->blendTree.parameterY.empty() ? "<none>" : fromState->blendTree.parameterY.c_str());
        }
        else
        {
            ImGui::TextDisabled("From: Entry/Any State (no blend tree state payload).");
        }

        if (toState != nullptr)
        {
            ImGui::Text("To Type: %s", BlendTreeTypeLabel(toState->blendTree.type));
            ImGui::Text("To Param X: %s", toState->blendTree.parameterX.empty() ? "<none>" : toState->blendTree.parameterX.c_str());
            ImGui::Text("To Param Y: %s", toState->blendTree.parameterY.empty() ? "<none>" : toState->blendTree.parameterY.c_str());
        }

            if (ImGui::SmallButton("Remove Selected Transition"))
            {
                animator->stateMachine.transitions.erase(
                    animator->stateMachine.transitions.begin() + m_selectedTransitionIndex);
                m_selectedTransitionIndex = -1;
            }
        }
    }

    if (ImGui::CollapsingHeader("Transitions For Focus State", ImGuiTreeNodeFlags_DefaultOpen))
    {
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
    }

    if (ImGui::CollapsingHeader("Parameter Values (Live)", ImGuiTreeNodeFlags_DefaultOpen))
    {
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
    }

    if (ImGui::CollapsingHeader("Blend Parameter Probe", ImGuiTreeNodeFlags_DefaultOpen))
    {
        f32 blendProbe = 0.0f;
        if (TryGetNumericParameterValue(*animator, selectedState.blendTree.parameterX, blendProbe))
        {
            ImGui::Text("%s = %.3f", selectedState.blendTree.parameterX.c_str(), blendProbe);
        }
        else if (!selectedState.blendTree.parameterX.empty())
        {
            ImGui::TextDisabled("%s parameter not available for runtime probe.", selectedState.blendTree.parameterX.c_str());
        }
    }
}

} // namespace Genesis::Editor
