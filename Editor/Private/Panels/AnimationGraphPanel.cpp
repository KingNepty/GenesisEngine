/// @file AnimationGraphPanel.cpp
/// @brief Animator graph visualization panel implementation.

#include <Genesis/Editor/Panels/AnimationGraphPanel.h>

#include <Genesis/Core/Log/Log.h>
#include <Genesis/Asset/AssetDatabase.h>
#include <Genesis/Core/String/StringView.h>
#include <Genesis/Editor/ImGuiPanelHelpers.h>
#include <Genesis/Editor/EditorState.h>
#include <Genesis/Editor/Graph/GraphEditor.h>
#include <Genesis/Editor/UndoRedo.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/Platform/FileSystem.h>
#include <Genesis/Scene/AnimatorSource.h>
#include <Genesis/Scene/SkeletalAnimationComponent.h>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace Genesis::Editor
{

namespace
{


static constexpr auto kLogCategory = Core::Log::Category::Editor;
static constexpr i32 kOutputPoseStateIndex = -2;

struct AnimGraphEditCommand final : EditorCommand
{
    AnimationGraphPanel* panel = nullptr;
    Scene::AnimatorStateMachine smBefore{};
    Scene::AnimationGraphAsset  graphAssetBefore{};
    std::vector<Vec2>           positionsBefore{};
    Scene::AnimatorStateMachine smAfter{};
    Scene::AnimationGraphAsset  graphAssetAfter{};
    std::vector<Vec2>           positionsAfter{};

    void Execute() override { panel->ApplyUndoAnimSnapshot(smAfter,  graphAssetAfter,  positionsAfter); }
    void Undo()    override { panel->ApplyUndoAnimSnapshot(smBefore, graphAssetBefore, positionsBefore); }
};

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

[[nodiscard]] const char* GetFileNameFromPath(const char* path)
{
    if (path == nullptr || path[0] == '\0')
    {
        return "";
    }

    const char* lastSlash = std::strrchr(path, '/');
    const char* lastBackslash = std::strrchr(path, '\\');
    const char* lastSeparator = lastSlash;
    if (lastSeparator == nullptr || (lastBackslash != nullptr && lastBackslash > lastSeparator))
    {
        lastSeparator = lastBackslash;
    }

    return (lastSeparator != nullptr) ? (lastSeparator + 1) : path;
}

void NormalizeSlashes(char* path)
{
    if (path == nullptr)
    {
        return;
    }

    for (char* cursor = path; *cursor != '\0'; ++cursor)
    {
        if (*cursor == '\\')
        {
            *cursor = '/';
        }
    }
}

[[nodiscard]] bool TryBuildProjectRelativeSourcePath(const char* assetPath,
                                                     const char* projectRoot,
                                                     char* outPath,
                                                     usize outPathSize)
{
    if (outPath == nullptr || outPathSize == 0)
    {
        return false;
    }

    outPath[0] = '\0';
    if (assetPath == nullptr || assetPath[0] == '\0')
    {
        return false;
    }

    if (!IsAbsolutePath(assetPath))
    {
        std::snprintf(outPath, outPathSize, "%s", assetPath);
        NormalizeSlashes(outPath);
        return true;
    }

    if (projectRoot == nullptr || projectRoot[0] == '\0')
    {
        return false;
    }

    char normalizedAssetPath[1024] = {};
    char normalizedProjectRoot[1024] = {};
    std::snprintf(normalizedAssetPath, sizeof(normalizedAssetPath), "%s", assetPath);
    std::snprintf(normalizedProjectRoot, sizeof(normalizedProjectRoot), "%s", projectRoot);
    NormalizeSlashes(normalizedAssetPath);
    NormalizeSlashes(normalizedProjectRoot);

    const usize projectRootLength = std::strlen(normalizedProjectRoot);
    if (_strnicmp(normalizedAssetPath, normalizedProjectRoot, projectRootLength) != 0)
    {
        return false;
    }

    const char* relativePath = normalizedAssetPath + projectRootLength;
    while (*relativePath == '/')
    {
        ++relativePath;
    }

    if (*relativePath == '\0')
    {
        return false;
    }

    std::snprintf(outPath, outPathSize, "%s", relativePath);
    return true;
}

void SyncStandaloneAnimatorToLinkedEntities(ECS::Registry& registry,
                                            const Scene::AnimatorComponent& standaloneAnimator)
{
    if (!standaloneAnimator.controllerAssetId.IsValid())
    {
        return;
    }

    ECS::Query<ECS::Write<Scene::AnimatorComponent>> animatorQuery(registry);
    animatorQuery.ForEach([&](Scene::AnimatorComponent& animator)
    {
        if (animator.controllerAssetId != standaloneAnimator.controllerAssetId)
        {
            return;
        }

        animator = standaloneAnimator;
        animator.controllerAssetId = standaloneAnimator.controllerAssetId;
    });
}

[[nodiscard]] bool ResolveAssetDisplayName(const Asset::AssetDatabase* assetDatabase,
                                           Asset::AssetID id,
                                           char* outName,
                                           usize outNameSize)
{
    if (outName == nullptr || outNameSize == 0)
    {
        return false;
    }

    outName[0] = '\0';
    if (assetDatabase == nullptr || !id.IsValid())
    {
        return false;
    }

    const Asset::AssetDescriptor* descriptor = assetDatabase->FindByID(id);
    if (descriptor == nullptr)
    {
        return false;
    }

    const char* fileName = GetFileNameFromPath(descriptor->sourcePath);
    if (fileName == nullptr || fileName[0] == '\0')
    {
        return false;
    }

    std::snprintf(outName, outNameSize, "%s", fileName);
    return true;
}

[[nodiscard]] bool ContainsIgnoreCaseAscii(const char* text, const char* needle)
{
    if (text == nullptr || needle == nullptr)
    {
        return false;
    }

    const usize textLen = std::strlen(text);
    const usize needleLen = std::strlen(needle);
    if (needleLen == 0)
    {
        return true;
    }
    if (needleLen > textLen)
    {
        return false;
    }

    for (usize i = 0; i <= textLen - needleLen; ++i)
    {
        bool match = true;
        for (usize j = 0; j < needleLen; ++j)
        {
            char a = text[i + j];
            char b = needle[j];
            if (a >= 'A' && a <= 'Z') { a = static_cast<char>(a + 32); }
            if (b >= 'A' && b <= 'Z') { b = static_cast<char>(b + 32); }
            if (a != b)
            {
                match = false;
                break;
            }
        }

        if (match)
        {
            return true;
        }
    }

    return false;
}

[[nodiscard]] bool AssetIdEquals(Asset::AssetID a, Asset::AssetID b)
{
    return a.high == b.high && a.low == b.low;
}

[[nodiscard]] bool DrawAnimationAssetPickerButton(const char* buttonLabel,
                                                  const char* popupId,
                                                  const Asset::AssetDatabase* assetDatabase,
                                                  Asset::AssetID& ioSelectedAssetId)
{
    if (ImGui::Button(buttonLabel))
    {
        ImGui::OpenPopup(popupId);
    }

    if (!ImGui::BeginPopupModal(popupId, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        return false;
    }

    static char animationFilter[128] = {};
    ImGui::InputTextWithHint("##AnimationAssetFilter", "Filter animation assets...", animationFilter, 128);
    ImGui::Separator();

    const Asset::AssetDescriptor* descriptors[2048] = {};
    u32 count = 0;
    if (assetDatabase != nullptr)
    {
        count = assetDatabase->GetDescriptorsInDirectory(StringView("ProjectAssets"), descriptors, 2048);
    }

    bool changed = false;
    ImGui::BeginChild("AnimationAssetPickerList", ImVec2(520.0f, 300.0f), true);
    for (u32 i = 0; i < count; ++i)
    {
        const Asset::AssetDescriptor* descriptor = descriptors[i];
        if (descriptor == nullptr || descriptor->assetType != Asset::GenaAssetType::Animation)
        {
            continue;
        }

        if (animationFilter[0] != '\0' && !ContainsIgnoreCaseAscii(descriptor->sourcePath, animationFilter))
        {
            continue;
        }

        const bool selected = AssetIdEquals(ioSelectedAssetId, descriptor->assetId);
        if (ImGui::Selectable(descriptor->sourcePath, selected))
        {
            ioSelectedAssetId = descriptor->assetId;
            changed = true;
            ImGui::CloseCurrentPopup();
        }
    }
    ImGui::EndChild();

    if (ImGui::Button("Close"))
    {
        ImGui::CloseCurrentPopup();
    }

    ImGui::EndPopup();
    return changed;
}

void BuildMotionLabel(const Scene::AnimatorComponent& animator,
                      const Asset::AssetDatabase* assetDatabase,
                      Asset::AssetID animationAssetId,
                      i32 clipIndex,
                      char* outLabel,
                      usize outLabelSize)
{
    if (outLabel == nullptr || outLabelSize == 0)
    {
        return;
    }

    outLabel[0] = '\0';
    if (animationAssetId.IsValid())
    {
        char assetLabel[256] = {};
        if (!ResolveAssetDisplayName(assetDatabase, animationAssetId, assetLabel, sizeof(assetLabel)))
        {
            std::snprintf(assetLabel, sizeof(assetLabel), "<animation asset>");
        }

        std::snprintf(outLabel, outLabelSize, "%s [clip %d]", assetLabel, std::max(clipIndex, 0));
        return;
    }

    std::snprintf(outLabel, outLabelSize, "%s", ResolveClipName(animator, clipIndex));
}

[[nodiscard]] bool DrawMotionSelector(const Scene::AnimatorComponent& animator,
                                      const Asset::AssetDatabase* assetDatabase,
                                      const char* popupId,
                                      Asset::AssetID& ioAnimationAssetId,
                                      i32& ioClipIndex)
{
    bool changed = false;

    char sourceLabel[256] = {};
    BuildMotionLabel(animator, assetDatabase, ioAnimationAssetId, ioClipIndex, sourceLabel, sizeof(sourceLabel));
    ImGui::Text("Source: %s", sourceLabel);
    if (DrawAnimationAssetPickerButton("Browse Animation Asset", popupId, assetDatabase, ioAnimationAssetId))
    {
        ioClipIndex = std::max(ioClipIndex, 0);
        changed = true;
    }

    if (ioAnimationAssetId.IsValid())
    {
        ImGui::SameLine();
        if (ImGui::Button("Clear Animation Asset"))
        {
            ioAnimationAssetId = Asset::AssetID::Invalid();
            changed = true;
        }

        i32 clipSlot = std::max(ioClipIndex, 0);
        if (ImGui::InputInt("Clip Slot", &clipSlot))
        {
            ioClipIndex = std::max(clipSlot, 0);
            changed = true;
        }
    }
    else
    {
        changed = DrawClipCombo("Clip", animator, ioClipIndex) || changed;
    }

    return changed;
}

[[nodiscard]] bool GraphAssetContainsId(const Scene::AnimationGraphAsset& animationGraphAsset, Asset::AssetID id)
{
    if (!id.IsValid())
    {
        return false;
    }

    if (animationGraphAsset.graphAsset.rootGraphId == id)
    {
        return true;
    }

    for (const Scene::NodeGraph& graph : animationGraphAsset.graphAsset.graphs)
    {
        if (graph.id == id)
        {
            return true;
        }

        for (const Scene::GraphNode& node : graph.nodes)
        {
            if (node.id == id || node.subGraphId == id)
            {
                return true;
            }

            for (const Scene::GraphPin& pin : node.inputs)
            {
                if (pin.id == id)
                {
                    return true;
                }
            }

            for (const Scene::GraphPin& pin : node.outputs)
            {
                if (pin.id == id)
                {
                    return true;
                }
            }
        }

        for (const Scene::GraphLink& link : graph.links)
        {
            if (link.id == id)
            {
                return true;
            }
        }
    }

    for (const Scene::OutputPoseNode& node : animationGraphAsset.outputPoseNodes)
    {
        if (node.nodeId == id || node.poseInputPinId == id)
        {
            return true;
        }
    }

    for (const Scene::StateGraphNode& node : animationGraphAsset.stateGraphNodes)
    {
        if (node.nodeId == id || node.poseOutputPinId == id || node.subGraphId == id)
        {
            return true;
        }
    }

    for (const Scene::PoseSourceNode& node : animationGraphAsset.poseSourceNodes)
    {
        if (node.nodeId == id || node.poseOutputPinId == id)
        {
            return true;
        }
    }

    return false;
}

[[nodiscard]] Asset::AssetID GenerateUniqueGraphAssetId(const Scene::AnimationGraphAsset& animationGraphAsset)
{
    for (u32 attempt = 0u; attempt < 512u; ++attempt)
    {
        const Asset::AssetID candidate = Scene::GenerateGraphId();
        if (!GraphAssetContainsId(animationGraphAsset, candidate))
        {
            return candidate;
        }
    }

    return Scene::GenerateGraphId();
}

[[nodiscard]] std::string BuildUniqueStateGraphLabel(const Scene::AnimationGraphAsset& animationGraphAsset)
{
    for (u32 suffix = 1u; suffix < 10000u; ++suffix)
    {
        char candidate[64] = {};
        std::snprintf(candidate, sizeof(candidate), "State Graph %u", static_cast<unsigned int>(suffix));

        bool exists = false;
        for (const Scene::NodeGraph& graph : animationGraphAsset.graphAsset.graphs)
        {
            if (graph.name == candidate)
            {
                exists = true;
                break;
            }

            for (const Scene::GraphNode& node : graph.nodes)
            {
                if (node.name == candidate)
                {
                    exists = true;
                    break;
                }
            }

            if (exists)
            {
                break;
            }
        }

        if (!exists)
        {
            return std::string(candidate);
        }
    }

    return "State Graph";
}

[[nodiscard]] std::string BuildUniquePoseSourceLabel(const Scene::AnimationGraphAsset& animationGraphAsset,
                                                    Scene::AnimatorBlendTreeType blendTreeType)
{
    const char* baseLabel = BlendTreeTypeLabel(blendTreeType);
    for (u32 suffix = 1u; suffix < 10000u; ++suffix)
    {
        char candidate[64] = {};
        std::snprintf(candidate, sizeof(candidate), "%s %u", baseLabel, static_cast<unsigned int>(suffix));

        bool exists = false;
        for (const Scene::NodeGraph& graph : animationGraphAsset.graphAsset.graphs)
        {
            if (graph.name == candidate)
            {
                exists = true;
                break;
            }

            for (const Scene::GraphNode& node : graph.nodes)
            {
                if (node.name == candidate)
                {
                    exists = true;
                    break;
                }
            }

            if (exists)
            {
                break;
            }
        }

        if (!exists)
        {
            return std::string(candidate);
        }
    }

    return std::string(baseLabel);
}

[[nodiscard]] Asset::AssetID ResolveOutputPoseInputPin(const Scene::NodeGraph& graph)
{
    for (const Scene::GraphNode& node : graph.nodes)
    {
        if (node.type == Scene::OutputPoseNode::kTypeName && !node.inputs.empty())
        {
            return node.inputs[0].id;
        }
    }

    return Asset::AssetID::Invalid();
}

[[nodiscard]] const Scene::PoseSourceNode* ResolveConnectedPoseSourceNode(const Scene::AnimatorComponent& animator,
                                                                          const Scene::NodeGraph& graph)
{
    const Asset::AssetID outputPoseInputPin = ResolveOutputPoseInputPin(graph);
    if (!outputPoseInputPin.IsValid())
    {
        return nullptr;
    }

    for (const Scene::GraphLink& link : graph.links)
    {
        if (link.inputPinId != outputPoseInputPin)
        {
            continue;
        }

        for (const Scene::GraphNode& graphNode : graph.nodes)
        {
            for (const Scene::GraphPin& outputPin : graphNode.outputs)
            {
                if (outputPin.id == link.outputPinId)
                {
                    return animator.graphAsset.FindPoseSourceNode(graphNode.id);
                }
            }
        }
    }

    return nullptr;
}

void BuildStateSubtitleLabel(const Scene::AnimatorComponent& animator,
                            const Scene::AnimatorState& state,
                            const Asset::AssetDatabase* assetDatabase,
                            char* outLabel,
                            usize outLabelSize)
{
    if (outLabel == nullptr || outLabelSize == 0)
    {
        return;
    }

    outLabel[0] = '\0';

    const Scene::AnimatorBlendTree* sourceBlendTree = &state.blendTree;
    if (state.motionGraphId.IsValid())
    {
        if (const Scene::NodeGraph* motionGraph = animator.graphAsset.graphAsset.FindGraph(state.motionGraphId))
        {
            if (const Scene::PoseSourceNode* poseSourceNode = ResolveConnectedPoseSourceNode(animator, *motionGraph))
            {
                sourceBlendTree = &poseSourceNode->blendTree;
            }
        }
    }

    if (sourceBlendTree->type == Scene::AnimatorBlendTreeType::DirectClip)
    {
        if (sourceBlendTree->clipAssetId.IsValid() && assetDatabase != nullptr)
        {
            char assetLabel[256] = {};
            if (ResolveAssetDisplayName(assetDatabase, sourceBlendTree->clipAssetId, assetLabel, sizeof(assetLabel)))
            {
                std::snprintf(outLabel, outLabelSize, "%.32s", assetLabel);
                return;
            }
        }

        const char* clipName = "<no clip>";
        if (sourceBlendTree->clipIndex >= 0
            && static_cast<usize>(sourceBlendTree->clipIndex) < animator.clipLibrary.size())
        {
            const Scene::AnimationClip* clip = animator.clipLibrary[static_cast<usize>(sourceBlendTree->clipIndex)];
            if (clip != nullptr && !clip->name.empty())
            {
                clipName = clip->name.c_str();
            }
        }
        else if (sourceBlendTree->clipAssetId.IsValid())
        {
            clipName = "<asset clip>";
        }

        std::snprintf(outLabel, outLabelSize, "%.32s", clipName);
        return;
    }

    if (!sourceBlendTree->parameterX.empty())
    {
        std::snprintf(outLabel, outLabelSize, "%.32s", sourceBlendTree->parameterX.c_str());
    }
}

[[nodiscard]] bool HasGraphNodeAtPosition(const Scene::NodeGraph& graph, const Vec2& position)
{
    constexpr f32 kPositionEpsilon = 1.0f;
    for (const Scene::GraphNode& node : graph.nodes)
    {
        if (std::abs(node.position.x - position.x) <= kPositionEpsilon
            && std::abs(node.position.y - position.y) <= kPositionEpsilon)
        {
            return true;
        }
    }

    return false;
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
        if (transition.toStateIndex == kOutputPoseStateIndex)
        {
            continue;
        }

        if (transition.fromStateIndex == fromState && transition.toStateIndex == toState)
        {
            return true;
        }
    }

    return false;
}

[[nodiscard]] bool HasStateOutputPoseLink(const Scene::AnimatorComponent& animator, i32 stateIndex)
{
    if (stateIndex < 0)
    {
        return false;
    }

    for (const Scene::AnimatorTransition& transition : animator.stateMachine.transitions)
    {
        if (transition.fromStateIndex == stateIndex && transition.toStateIndex == kOutputPoseStateIndex)
        {
            return true;
        }
    }

    return false;
}

void SetStateOutputPoseLink(Scene::AnimatorComponent& animator, i32 stateIndex, bool enabled)
{
    if (stateIndex < 0 || static_cast<usize>(stateIndex) >= animator.stateMachine.states.size())
    {
        return;
    }

    auto outputLinkIt = std::find_if(
        animator.stateMachine.transitions.begin(),
        animator.stateMachine.transitions.end(),
        [stateIndex](const Scene::AnimatorTransition& transition)
        {
            return transition.fromStateIndex == stateIndex
                && transition.toStateIndex == kOutputPoseStateIndex;
        });

    if (enabled)
    {
        if (outputLinkIt == animator.stateMachine.transitions.end())
        {
            Scene::AnimatorTransition outputLink{};
            outputLink.fromStateIndex = stateIndex;
            outputLink.toStateIndex = kOutputPoseStateIndex;
            outputLink.duration = 0.0f;
            outputLink.hasExitTime = false;
            outputLink.exitTime = 0.0f;
            outputLink.canInterrupt = false;
            animator.stateMachine.transitions.push_back(static_cast<Scene::AnimatorTransition&&>(outputLink));
        }

        return;
    }

    if (outputLinkIt != animator.stateMachine.transitions.end())
    {
        animator.stateMachine.transitions.erase(outputLinkIt);
    }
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
        if (transition.fromStateIndex == stateIndex
            && transition.toStateIndex >= 0)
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
        if (transition.toStateIndex == stateIndex
            && transition.fromStateIndex >= -1)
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
        if (transition.fromStateIndex == -1 && transition.toStateIndex >= 0)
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
              const Vec2& graphPosition,
              std::vector<Vec2>& stateNodePositions,
              i32& ioSelectedStateIndex)
{
    Scene::AnimatorState newState{};
    newState.name = BuildUniqueStateName(animator);
    newState.speedMultiplier = 1.0f;
    newState.loop = true;

    animator.stateMachine.states.push_back(std::move(newState));

    stateNodePositions.push_back(graphPosition);
    ioSelectedStateIndex = static_cast<i32>(animator.stateMachine.states.size()) - 1;

    SetStateOutputPoseLink(animator, ioSelectedStateIndex, true);
}

void EnsureStateMotionGraph(Scene::AnimationGraphAsset& animationGraphAsset,
                            Scene::AnimatorState& state,
                            const std::string& graphName)
{
    if (state.motionGraphId.IsValid()
        && animationGraphAsset.graphAsset.FindGraph(state.motionGraphId) != nullptr)
    {
        Scene::NodeGraph* graph = animationGraphAsset.graphAsset.FindGraph(state.motionGraphId);
        if (graph != nullptr)
        {
            graph->name = graphName;
        }
        return;
    }

    state.motionGraphId = GenerateUniqueGraphAssetId(animationGraphAsset);

    Scene::OutputPoseNode outputPoseNode{};
    outputPoseNode.nodeId = GenerateUniqueGraphAssetId(animationGraphAsset);
    outputPoseNode.poseInputPinId = GenerateUniqueGraphAssetId(animationGraphAsset);

    Scene::NodeGraph motionGraph{};
    motionGraph.id = state.motionGraphId;
    motionGraph.name = graphName;
    motionGraph.nodes.push_back(Scene::BuildOutputPoseGraphNode(outputPoseNode));

    animationGraphAsset.graphAsset.graphs.push_back(static_cast<Scene::NodeGraph&&>(motionGraph));
    animationGraphAsset.outputPoseNodes.push_back(static_cast<Scene::OutputPoseNode&&>(outputPoseNode));
}

void RemoveStateMotionGraph(Scene::AnimationGraphAsset& animationGraphAsset,
                            const Scene::AnimatorState& state)
{
    if (!state.motionGraphId.IsValid())
    {
        return;
    }

    Scene::NodeGraph* graph = animationGraphAsset.graphAsset.FindGraph(state.motionGraphId);
    if (graph != nullptr)
    {
        for (const Scene::GraphNode& node : graph->nodes)
        {
            if (node.type == Scene::OutputPoseNode::kTypeName)
            {
                animationGraphAsset.outputPoseNodes.erase(
                    std::remove_if(
                        animationGraphAsset.outputPoseNodes.begin(),
                        animationGraphAsset.outputPoseNodes.end(),
                        [&node](const Scene::OutputPoseNode& outputPoseNode)
                        {
                            return outputPoseNode.nodeId == node.id;
                        }),
                    animationGraphAsset.outputPoseNodes.end());
            }
            else if (node.type == Scene::StateGraphNode::kTypeName)
            {
                animationGraphAsset.stateGraphNodes.erase(
                    std::remove_if(
                        animationGraphAsset.stateGraphNodes.begin(),
                        animationGraphAsset.stateGraphNodes.end(),
                        [&node](const Scene::StateGraphNode& stateGraphNode)
                        {
                            return stateGraphNode.nodeId == node.id;
                        }),
                    animationGraphAsset.stateGraphNodes.end());
            }
            else if (Scene::IsPoseSourceNodeType(node.type))
            {
                animationGraphAsset.poseSourceNodes.erase(
                    std::remove_if(
                        animationGraphAsset.poseSourceNodes.begin(),
                        animationGraphAsset.poseSourceNodes.end(),
                        [&node](const Scene::PoseSourceNode& poseSourceNode)
                        {
                            return poseSourceNode.nodeId == node.id;
                        }),
                    animationGraphAsset.poseSourceNodes.end());
            }
        }
    }

    animationGraphAsset.graphAsset.graphs.erase(
        std::remove_if(
            animationGraphAsset.graphAsset.graphs.begin(),
            animationGraphAsset.graphAsset.graphs.end(),
            [&state](const Scene::NodeGraph& graphToCheck)
            {
                return graphToCheck.id == state.motionGraphId;
            }),
        animationGraphAsset.graphAsset.graphs.end());
}

[[nodiscard]] Scene::StateGraphNode* FindOwningStateGraphNodeForMotionGraph(Scene::AnimationGraphAsset& animationGraphAsset,
                                                                             Asset::AssetID graphId,
                                                                             i32* outStateIndex)
{
    for (Scene::StateGraphNode& stateGraphNode : animationGraphAsset.stateGraphNodes)
    {
        for (i32 stateIndex = 0; stateIndex < static_cast<i32>(stateGraphNode.stateMachine.states.size()); ++stateIndex)
        {
            if (stateGraphNode.stateMachine.states[static_cast<usize>(stateIndex)].motionGraphId == graphId)
            {
                if (outStateIndex != nullptr)
                {
                    *outStateIndex = stateIndex;
                }
                return &stateGraphNode;
            }
        }
    }

    if (outStateIndex != nullptr)
    {
        *outStateIndex = -1;
    }
    return nullptr;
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

bool AnimationGraphPanel::Draw(PanelDrawContext& ctx, bool* pOpen)
{
    if (!ImGui::Begin("Animation System", pOpen))
    {
        ImGui::End();
        return false;
    }

    DrawContent(ctx);

    ImGui::End();
    return false;
}

bool AnimationGraphPanel::OpenAnimatorAssetFromPath(const char* assetPath,
                                                     const char* projectRoot,
                                                     const Asset::AssetDatabase* assetDatabase)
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
    char sourcePath[1024] = {};
    if (assetDatabase != nullptr
        && TryBuildProjectRelativeSourcePath(assetPath, projectRoot, sourcePath, sizeof(sourcePath)))
    {
        if (const Asset::AssetDescriptor* descriptor = assetDatabase->FindBySourcePath(StringView(sourcePath)))
        {
            m_standaloneAnimator.controllerAssetId = descriptor->assetId;
        }
    }
    std::snprintf(m_standaloneAnimatorPath, sizeof(m_standaloneAnimatorPath), "%s", resolvedPath);
    m_hasStandaloneAnimator = true;
    m_pendingStandaloneControllerSync = true;
    return true;
}

void AnimationGraphPanel::UseSelectedEntityAnimator()
{
    m_hasStandaloneAnimator = false;
    m_pendingStandaloneControllerSync = false;
    m_standaloneAnimatorPath[0] = '\0';
}

void AnimationGraphPanel::ApplyUndoAnimSnapshot(
    const Scene::AnimatorStateMachine& sm,
    const Scene::AnimationGraphAsset& graphAsset,
    const std::vector<Vec2>& nodePositions)
{
    m_undoInhibit = true;

    if (m_hasStandaloneAnimator)
    {
        m_standaloneAnimator.stateMachine = sm;
        m_standaloneAnimator.graphAsset   = graphAsset;
        m_pendingStandaloneControllerSync = true;
    }
    else if (m_cachedRegistry != nullptr && m_cachedRegistry->IsAlive(m_cachedEntity))
    {
        Scene::AnimatorComponent* comp =
            m_cachedRegistry->TryGetComponent<Scene::AnimatorComponent>(m_cachedEntity);
        if (comp != nullptr)
        {
            comp->stateMachine = sm;
            comp->graphAsset   = graphAsset;
        }
    }

    m_stateNodePositions = nodePositions;
    m_selectedTransitionIndex = -1;

    const i32 stateCount = static_cast<i32>(sm.states.size());
    if (stateCount == 0)
    {
        m_selectedStateIndex = 0;
    }
    else
    {
        m_selectedStateIndex = std::clamp(m_selectedStateIndex, 0, stateCount - 1);
    }

    m_undoInhibit = false;
}

void AnimationGraphPanel::DrawContent(PanelDrawContext& ctx)
{
    ECS::Registry& registry = *ctx.registry;
    EditorState& state = ctx.editorState;
    const Asset::AssetDatabase* assetDatabase = ctx.assetDatabase;
    ECS::Entity entity{};
    Scene::AnimatorComponent* animator = nullptr;
    if (m_hasStandaloneAnimator)
    {
        if (m_pendingStandaloneControllerSync)
        {
            SyncStandaloneAnimatorToLinkedEntities(registry, m_standaloneAnimator);
            m_pendingStandaloneControllerSync = false;
        }

        ImGui::Text("Editing .ganimator from Asset Browser");
        ImGui::TextWrapped("%s", m_standaloneAnimatorPath);

        if (ImGui::Button("Save .ganimator##AnimationSystem"))
        {
            if (Scene::SaveAnimatorToGanimator(m_standaloneAnimatorPath, m_standaloneAnimator))
            {
                SyncStandaloneAnimatorToLinkedEntities(registry, m_standaloneAnimator);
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

    // Cache registry and entity so undo commands can restore state later.
    m_cachedRegistry = &registry;
    m_cachedEntity = entity;
    if (ownerChanged)
    {
        m_layoutOwnerIndex = ownerIndex;
        m_layoutOwnerGeneration = ownerGeneration;
        m_stateNodePositions.clear();
        m_graphBreadcrumb.clear();
        m_nodeGraphEditorState = GraphEditorState{};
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

    if (animator->graphAsset.graphAsset.GetRootGraph() == nullptr)
    {
        animator->graphAsset = Scene::CreateDefaultAnimationGraphAsset();
    }

    if (m_graphBreadcrumb.empty())
    {
        m_graphBreadcrumb.push_back(animator->graphAsset.graphAsset.rootGraphId);
    }

    Asset::AssetID activeGraphId = m_graphBreadcrumb.back();
    Scene::NodeGraph* activeGraph = animator->graphAsset.graphAsset.FindGraph(activeGraphId);
    if (activeGraph == nullptr)
    {
        m_graphBreadcrumb.clear();
        m_graphBreadcrumb.push_back(animator->graphAsset.graphAsset.rootGraphId);
        activeGraph = animator->graphAsset.graphAsset.GetRootGraph();
    }

    Scene::StateGraphNode* activeStateGraphNode = nullptr;
    const Asset::AssetID rootGraphId = animator->graphAsset.graphAsset.rootGraphId;
    if (activeGraph != nullptr && activeGraph->id != rootGraphId)
    {
        for (Scene::StateGraphNode& stateGraphNode : animator->graphAsset.stateGraphNodes)
        {
            if (stateGraphNode.subGraphId == activeGraph->id)
            {
                activeStateGraphNode = &stateGraphNode;
                break;
            }
        }
    }

    i32 activeMotionGraphStateIndex = -1;
    Scene::StateGraphNode* activeMotionGraphOwner = nullptr;
    if (activeGraph != nullptr && activeStateGraphNode == nullptr && activeGraph->id != rootGraphId)
    {
        activeMotionGraphOwner = FindOwningStateGraphNodeForMotionGraph(
            animator->graphAsset,
            activeGraph->id,
            &activeMotionGraphStateIndex);
    }

    const bool editingStateGraphView = (activeStateGraphNode != nullptr);
    const bool editingMotionGraphView = (activeMotionGraphOwner != nullptr && activeMotionGraphStateIndex >= 0);
    Scene::PoseSourceNode* selectedPoseSourceNode = nullptr;
    if (!editingStateGraphView && activeGraph != nullptr && !m_nodeGraphEditorState.selectedNodes.empty())
    {
        const Asset::AssetID selectedNodeId = *m_nodeGraphEditorState.selectedNodes.begin();
        if (activeGraph->FindNode(selectedNodeId) != nullptr)
        {
            selectedPoseSourceNode = animator->graphAsset.FindPoseSourceNode(selectedNodeId);
        }
    }

    if (ImGui::CollapsingHeader("Node Graph", ImGuiTreeNodeFlags_DefaultOpen))
    {
        if (editingStateGraphView)
        {
            ImGui::Text("State Graph subgraph view. Use breadcrumb to return to root graph.");
        }
        else if (editingMotionGraphView)
        {
            ImGui::Text("State motion graph view. Connect a pose node to Output Pose to emit animation.");
        }
        else
        {
            ImGui::Text("Root graph output drives final pose.");
        }

        for (i32 i = 0; i < static_cast<i32>(m_graphBreadcrumb.size()); ++i)
        {
            const Asset::AssetID graphId = m_graphBreadcrumb[static_cast<usize>(i)];
            const Scene::NodeGraph* graph = animator->graphAsset.graphAsset.FindGraph(graphId);
            const char* graphName = (graph != nullptr && !graph->name.empty())
                ? graph->name.c_str()
                : "Graph";

            if (i > 0)
            {
                ImGui::SameLine();
                ImGui::TextUnformatted(">");
                ImGui::SameLine();
            }

            if (ImGui::SmallButton(graphName))
            {
                m_graphBreadcrumb.resize(static_cast<usize>(i + 1));
            }
        }
    }

    ImGui::Separator();

    // â”€â”€â”€ Split layout: left sidebar + right graph/inspector â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€
    const ImVec2 totalAvail = ImGui::GetContentRegionAvail();
    constexpr float kLeftWidth   = 215.0f;
    constexpr float kSplitGap    = 4.0f;
    constexpr float kInspectorH  = 195.0f;
    constexpr float kMinCanvasH  = 120.0f;

    // LEFT SIDEBAR â”€ parameters, entry state, runtime info
    if (ImGui::BeginChild("AnimSysLeft", ImVec2(kLeftWidth, totalAvail.y), true))
    {
        DrawParametersSidebar(*animator);
    }
    ImGui::EndChild();
    ImGui::SameLine(0.0f, kSplitGap);

    // RIGHT AREA â”€ graph canvas + inspector strip
    if (!ImGui::BeginChild("AnimSysRight", ImVec2(0.0f, totalAvail.y), false))
    {
        ImGui::EndChild();
        return;
    }

    if (editingStateGraphView)
    {
        animator->stateMachine = activeStateGraphNode->stateMachine;
    }

    const bool hasSelectedTransition =
        editingStateGraphView
        && m_selectedTransitionIndex >= 0
        && static_cast<usize>(m_selectedTransitionIndex) < animator->stateMachine.transitions.size();
    const bool hasStates = editingStateGraphView && !animator->stateMachine.states.empty();
    const float inspectorPanelH =
        editingStateGraphView
            ? ((hasStates || hasSelectedTransition) ? kInspectorH : 40.0f)
            : 40.0f;
    const float graphHeight = std::max(kMinCanvasH,
        ImGui::GetContentRegionAvail().y - inspectorPanelH - 6.0f);

    if (ImGui::BeginChild("AnimationGraphCanvas",
                          ImVec2(0.0f, graphHeight),
                          true,
                          ImGuiWindowFlags_NoScrollbar))
    {
        if (!editingStateGraphView)
        {
            if (activeGraph != nullptr)
            {
                std::vector<Asset::AssetID> pendingDeletedSubGraphs{};

                m_nodeGraphEditor.SetNodeDoubleClickCallback(
                    [&](Asset::AssetID nodeId)
                    {
                        const Scene::GraphNode* node = activeGraph->FindNode(nodeId);
                        if (node == nullptr)
                        {
                            return;
                        }

                        if (node->type == Scene::StateGraphNode::kTypeName
                            && node->subGraphId.IsValid()
                            && animator->graphAsset.graphAsset.FindGraph(node->subGraphId) != nullptr)
                        {
                            m_graphBreadcrumb.push_back(node->subGraphId);
                            m_selectedTransitionIndex = -1;
                            m_pendingTransitionFromState = -2;
                        }
                    });

                m_nodeGraphEditor.SetCreateStateCallback(
                    [&](GraphCreateStateType stateType, const Vec2& graphPosition)
                    {
                        Scene::NodeGraph* mutableGraph = animator->graphAsset.graphAsset.FindGraph(activeGraph->id);
                        if (mutableGraph == nullptr)
                        {
                            return;
                        }

                        Scene::AnimatorBlendTreeType blendTreeType = Scene::AnimatorBlendTreeType::DirectClip;
                        switch (stateType)
                        {
                            case GraphCreateStateType::DirectClip: blendTreeType = Scene::AnimatorBlendTreeType::DirectClip; break;
                            case GraphCreateStateType::Blend1D: blendTreeType = Scene::AnimatorBlendTreeType::Blend1D; break;
                            case GraphCreateStateType::Blend2D: blendTreeType = Scene::AnimatorBlendTreeType::Blend2D; break;
                            default: break;
                        }

                        Scene::PoseSourceNode poseSourceNode{};
                        poseSourceNode.nodeId = GenerateUniqueGraphAssetId(animator->graphAsset);
                        poseSourceNode.poseOutputPinId = GenerateUniqueGraphAssetId(animator->graphAsset);
                        poseSourceNode.blendTree.type = blendTreeType;
                        poseSourceNode.name = BuildUniquePoseSourceLabel(animator->graphAsset, blendTreeType);

                        Scene::GraphNode graphNode = Scene::BuildPoseSourceGraphNode(poseSourceNode);

                        Vec2 placement = graphPosition;
                        for (u32 i = 0u; i < 32u && HasGraphNodeAtPosition(*mutableGraph, placement); ++i)
                        {
                            placement.x += 36.0f;
                            placement.y += 26.0f;
                        }
                        graphNode.position = placement;

                        mutableGraph->nodes.push_back(static_cast<Scene::GraphNode&&>(graphNode));
                        animator->graphAsset.poseSourceNodes.push_back(static_cast<Scene::PoseSourceNode&&>(poseSourceNode));

                        Asset::AssetID outputInputPinId = Asset::AssetID::Invalid();
                        for (const Scene::GraphNode& node : mutableGraph->nodes)
                        {
                            if (node.type != Scene::OutputPoseNode::kTypeName)
                            {
                                continue;
                            }

                            if (!node.inputs.empty())
                            {
                                outputInputPinId = node.inputs[0].id;
                            }
                            break;
                        }

                        if (outputInputPinId.IsValid())
                        {
                            bool alreadyLinked = false;
                            for (const Scene::GraphLink& link : mutableGraph->links)
                            {
                                if (link.inputPinId == outputInputPinId)
                                {
                                    alreadyLinked = true;
                                    break;
                                }
                            }

                            if (!alreadyLinked)
                            {
                                const bool linkAdded = mutableGraph->AddLink(
                                    poseSourceNode.poseOutputPinId,
                                    outputInputPinId);
                                (void)linkAdded;
                            }
                        }

                        m_nodeGraphEditorState.selectedNodes.clear();
                        m_nodeGraphEditorState.selectedNodes.insert(poseSourceNode.nodeId);
                    });

                m_nodeGraphEditor.SetCreateStateGraphCallback(
                    [&](const Vec2& graphPosition)
                    {
                        Scene::StateGraphNode stateGraphNode{};
                        stateGraphNode.nodeId = GenerateUniqueGraphAssetId(animator->graphAsset);
                        stateGraphNode.poseOutputPinId = GenerateUniqueGraphAssetId(animator->graphAsset);
                        stateGraphNode.subGraphId = GenerateUniqueGraphAssetId(animator->graphAsset);
                        stateGraphNode.stateMachine = Scene::AnimatorStateMachine{};

                        const std::string uniqueStateGraphName = BuildUniqueStateGraphLabel(animator->graphAsset);
                        stateGraphNode.name = uniqueStateGraphName;

                        Scene::GraphNode graphNode = Scene::BuildStateGraphGraphNode(stateGraphNode);

                        Scene::NodeGraph* mutableGraph = animator->graphAsset.graphAsset.FindGraph(activeGraph->id);
                        if (mutableGraph == nullptr)
                        {
                            return;
                        }

                        Vec2 placement = graphPosition;
                        for (u32 i = 0u; i < 32u && HasGraphNodeAtPosition(*mutableGraph, placement); ++i)
                        {
                            placement.x += 36.0f;
                            placement.y += 26.0f;
                        }
                        graphNode.position = placement;

                        mutableGraph->nodes.push_back(static_cast<Scene::GraphNode&&>(graphNode));

                        Asset::AssetID outputInputPinId = Asset::AssetID::Invalid();
                        for (const Scene::GraphNode& node : mutableGraph->nodes)
                        {
                            if (node.type == Scene::OutputPoseNode::kTypeName && !node.inputs.empty())
                            {
                                outputInputPinId = node.inputs[0].id;
                                break;
                            }
                        }

                        if (outputInputPinId.IsValid())
                        {
                            bool alreadyLinked = false;
                            for (const Scene::GraphLink& link : mutableGraph->links)
                            {
                                if (link.inputPinId == outputInputPinId)
                                {
                                    alreadyLinked = true;
                                    break;
                                }
                            }

                            if (!alreadyLinked)
                            {
                                const bool linkAdded = mutableGraph->AddLink(
                                    stateGraphNode.poseOutputPinId,
                                    outputInputPinId);
                                (void)linkAdded;
                            }
                        }

                        Scene::NodeGraph subGraph{};
                        subGraph.id = stateGraphNode.subGraphId;
                        subGraph.name = uniqueStateGraphName;
                        animator->graphAsset.graphAsset.graphs.push_back(static_cast<Scene::NodeGraph&&>(subGraph));
                        animator->graphAsset.stateGraphNodes.push_back(static_cast<Scene::StateGraphNode&&>(stateGraphNode));

                        m_nodeGraphEditorState.selectedNodes.clear();
                        m_nodeGraphEditorState.selectedNodes.insert(stateGraphNode.nodeId);
                    });

                m_nodeGraphEditor.SetRenameNodeCallback(
                    [&](Asset::AssetID nodeId, const std::string& newName)
                    {
                        Scene::NodeGraph* mutableGraph = animator->graphAsset.graphAsset.FindGraph(activeGraph->id);
                        if (mutableGraph == nullptr)
                        {
                            return;
                        }

                        Scene::GraphNode* node = mutableGraph->FindNode(nodeId);
                        if (node == nullptr)
                        {
                            return;
                        }

                        std::string sanitizedName = newName;
                        sanitizedName.erase(
                            std::remove_if(
                                sanitizedName.begin(),
                                sanitizedName.end(),
                                [](char c)
                                {
                                    return c == '\n' || c == '\r' || c == '\t';
                                }),
                            sanitizedName.end());

                        if (sanitizedName.empty())
                        {
                            sanitizedName = (node->type == Scene::StateGraphNode::kTypeName)
                                ? "State Graph"
                                : "State";
                        }

                        node->name = sanitizedName;

                        if (Scene::StateGraphNode* stateGraphNode = animator->graphAsset.FindStateGraphNode(nodeId))
                        {
                            stateGraphNode->name = sanitizedName;
                        }

                        if (node->subGraphId.IsValid())
                        {
                            Scene::NodeGraph* subGraph = animator->graphAsset.graphAsset.FindGraph(node->subGraphId);
                            if (subGraph != nullptr)
                            {
                                subGraph->name = sanitizedName;
                            }
                            return;
                        }

                        if (Scene::PoseSourceNode* poseSourceNode = animator->graphAsset.FindPoseSourceNode(nodeId))
                        {
                            poseSourceNode->name = sanitizedName;
                        }
                    });

                m_nodeGraphEditor.SetDeleteNodeCallback(
                    [&](Asset::AssetID nodeId)
                    {
                        Scene::NodeGraph* mutableGraph = animator->graphAsset.graphAsset.FindGraph(activeGraph->id);
                        if (mutableGraph == nullptr)
                        {
                            return;
                        }

                        const Scene::GraphNode* node = mutableGraph->FindNode(nodeId);
                        if (node == nullptr)
                        {
                            return;
                        }

                        const Asset::AssetID subGraphId = node->subGraphId;
                        const std::string nodeType = node->type;
                        const bool removed = mutableGraph->RemoveNode(nodeId);
                        if (!removed)
                        {
                            return;
                        }

                        if (subGraphId.IsValid())
                        {
                            animator->graphAsset.stateGraphNodes.erase(
                                std::remove_if(
                                    animator->graphAsset.stateGraphNodes.begin(),
                                    animator->graphAsset.stateGraphNodes.end(),
                                    [nodeId, subGraphId](const Scene::StateGraphNode& stateGraphNode)
                                    {
                                        return stateGraphNode.nodeId == nodeId
                                            || stateGraphNode.subGraphId == subGraphId;
                                    }),
                                animator->graphAsset.stateGraphNodes.end());

                            pendingDeletedSubGraphs.push_back(subGraphId);
                            return;
                        }

                        if (Scene::IsPoseSourceNodeType(nodeType))
                        {
                            animator->graphAsset.poseSourceNodes.erase(
                                std::remove_if(
                                    animator->graphAsset.poseSourceNodes.begin(),
                                    animator->graphAsset.poseSourceNodes.end(),
                                    [nodeId](const Scene::PoseSourceNode& poseSourceNode)
                                    {
                                        return poseSourceNode.nodeId == nodeId;
                                    }),
                                animator->graphAsset.poseSourceNodes.end());
                        }
                    });

                m_nodeGraphEditor.Draw(*activeGraph, m_nodeGraphEditorState);

                if (!pendingDeletedSubGraphs.empty())
                {
                    animator->graphAsset.graphAsset.graphs.erase(
                        std::remove_if(
                            animator->graphAsset.graphAsset.graphs.begin(),
                            animator->graphAsset.graphAsset.graphs.end(),
                            [&pendingDeletedSubGraphs](const Scene::NodeGraph& graph)
                            {
                                return std::find(
                                           pendingDeletedSubGraphs.begin(),
                                           pendingDeletedSubGraphs.end(),
                                           graph.id)
                                    != pendingDeletedSubGraphs.end();
                            }),
                        animator->graphAsset.graphAsset.graphs.end());

                    for (const Asset::AssetID subGraphId : pendingDeletedSubGraphs)
                    {
                        m_graphBreadcrumb.erase(
                            std::remove(
                                m_graphBreadcrumb.begin(),
                                m_graphBreadcrumb.end(),
                                subGraphId),
                            m_graphBreadcrumb.end());
                    }

                    if (m_graphBreadcrumb.empty())
                    {
                        m_graphBreadcrumb.push_back(animator->graphAsset.graphAsset.rootGraphId);
                    }
                }
            }
            else
            {
                ImGui::TextDisabled("No active graph available.");
            }
        }
        else
        {
        const ImVec2 canvasOrigin = ImGui::GetCursorScreenPos();
        const ImVec2 canvasSize = ImGui::GetContentRegionAvail();
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        const ImVec2 canvasMax = ImVec2(canvasOrigin.x + canvasSize.x, canvasOrigin.y + canvasSize.y);

        ImGui::SetCursorScreenPos(canvasOrigin);
        ImGui::SetNextItemAllowOverlap();
        static_cast<void>(ImGui::InvisibleButton(
            "AnimationGraphCanvasInput",
            canvasSize,
            ImGuiButtonFlags_MouseButtonMiddle));
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelX);
        const bool canvasHovered = ImGui::IsItemHovered(
            ImGuiHoveredFlags_AllowWhenBlockedByActiveItem
            | ImGuiHoveredFlags_AllowWhenOverlappedByItem);

        ImGuiIO& io = ImGui::GetIO();
        if (canvasHovered && (io.MouseWheel != 0.0f || io.MouseWheelH != 0.0f))
        {
            const f32 previousZoom = m_canvasZoom;
            if (io.MouseWheel != 0.0f)
            {
                m_canvasZoom = std::clamp(m_canvasZoom + io.MouseWheel * 0.1f, 0.45f, 2.25f);
            }

            const Vec2 graphUnderMouse = ScreenToGraph(io.MousePos, canvasOrigin, m_canvasPan, previousZoom);
            m_canvasPan.x = ((io.MousePos.x - canvasOrigin.x) / m_canvasZoom) - graphUnderMouse.x;
            m_canvasPan.y = ((io.MousePos.y - canvasOrigin.y) / m_canvasZoom) - graphUnderMouse.y;

            // Keep local zoom logic in sync even after the canvas claims wheel ownership.
            io.MouseWheel = 0.0f;
            io.MouseWheelH = 0.0f;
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

        // ── Canvas background ──────────────────────────────────────────────────
        drawList->AddRectFilled(canvasOrigin, canvasMax, IM_COL32(22, 24, 30, 255));

        // ── Two-level grid: minor every 40px, major every 200px ────────────────
        constexpr float kGridMinor = 40.0f;
        constexpr float kGridMajor = 200.0f;
        const float firstGridX = std::floor((-m_canvasPan.x) / kGridMinor) * kGridMinor;
        for (float gridX = firstGridX;; gridX += kGridMinor)
        {
            const float x = canvasOrigin.x + (gridX + m_canvasPan.x) * m_canvasZoom;
            if (x > canvasMax.x)
            {
                break;
            }
            if (x >= canvasOrigin.x)
            {
                const bool isMajor = (std::fmod(std::abs(gridX), kGridMajor) < 0.5f);
                const ImU32 lineColor = isMajor ? IM_COL32(78, 82, 96, 85) : IM_COL32(48, 52, 62, 50);
                drawList->AddLine(ImVec2(x, canvasOrigin.y), ImVec2(x, canvasMax.y), lineColor, 1.0f);
            }
        }

        const float firstGridY = std::floor((-m_canvasPan.y) / kGridMinor) * kGridMinor;
        for (float gridY = firstGridY;; gridY += kGridMinor)
        {
            const float y = canvasOrigin.y + (gridY + m_canvasPan.y) * m_canvasZoom;
            if (y > canvasMax.y)
            {
                break;
            }
            if (y >= canvasOrigin.y)
            {
                const bool isMajor = (std::fmod(std::abs(gridY), kGridMajor) < 0.5f);
                const ImU32 lineColor = isMajor ? IM_COL32(78, 82, 96, 85) : IM_COL32(48, 52, 62, 50);
                drawList->AddLine(ImVec2(canvasOrigin.x, y), ImVec2(canvasMax.x, y), lineColor, 1.0f);
            }
        }

        const Vec2 entryNodeGraphPos(-220.0f, 30.0f);

        const ImVec2 entryNodeMin = GraphToScreen(entryNodeGraphPos, canvasOrigin, m_canvasPan, m_canvasZoom);
        const ImVec2 entryNodeMax = ImVec2(entryNodeMin.x + 110.0f * m_canvasZoom, entryNodeMin.y + 46.0f * m_canvasZoom);
        drawList->AddRectFilled(ImVec2(entryNodeMin.x + 4.0f, entryNodeMin.y + 5.0f),
                                ImVec2(entryNodeMax.x + 4.0f, entryNodeMax.y + 5.0f),
                                IM_COL32(0, 0, 0, 88), 6.0f);
        drawList->AddRectFilled(entryNodeMin, entryNodeMax, IM_COL32(34, 44, 66, 238), 5.0f);
        drawList->AddRect(entryNodeMin, entryNodeMax, IM_COL32(168, 192, 255, 228), 5.0f, 0, 2.0f);
        drawList->AddText(ImVec2(entryNodeMin.x + 14.0f, entryNodeMin.y + 13.0f), IM_COL32(222, 232, 255, 255), "Entry");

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
            if (transition.toStateIndex == kOutputPoseStateIndex)
            {
                continue;
            }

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
            const ImVec2 labelSize = ImGui::CalcTextSize(edgeLabel);
            drawList->AddRectFilled(
                ImVec2(labelPos.x - 4.0f, labelPos.y - 2.0f),
                ImVec2(labelPos.x + labelSize.x + 4.0f, labelPos.y + labelSize.y + 2.0f),
                IM_COL32(18, 20, 26, 218), 3.0f);
            drawList->AddText(labelPos, IM_COL32(212, 216, 228, 210), edgeLabel);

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
        const i32 runtimeStateIndex = animator->initialized ? animator->currentStateIndex : -1;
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

            // Uniform dark body — accent bar owns type/status color
            ImU32 fill = IM_COL32(28, 32, 40, 250);
            if (isCurrent)
            {
                fill = IM_COL32(24, 48, 36, 252);
            }
            else if (isSelected)
            {
                fill = IM_COL32(24, 38, 62, 252);
            }

            const ImU32 border = isDefault
                ? IM_COL32(215, 168, 52, 255)
                : (isSelected ? IM_COL32(92, 144, 255, 255) : IM_COL32(58, 64, 78, 210));

            // Drop shadow
            drawList->AddRectFilled(
                ImVec2(nodeMin.x + 4.0f, nodeMin.y + 5.0f),
                ImVec2(nodeMax.x + 4.0f, nodeMax.y + 5.0f),
                IM_COL32(0, 0, 0, 92), 7.0f);

            drawList->AddRectFilled(nodeMin, nodeMax, fill, 6.0f);

            // Selected outer glow
            if (isSelected)
            {
                drawList->AddRect(
                    ImVec2(nodeMin.x - 2.5f, nodeMin.y - 2.5f),
                    ImVec2(nodeMax.x + 2.5f, nodeMax.y + 2.5f),
                    IM_COL32(92, 144, 255, 72), 8.5f, 0, 3.5f);
            }

            drawList->AddRect(nodeMin, nodeMax, border, 6.0f, 0, 2.0f);

            // Top accent bar — type and runtime status
            {
                ImU32 accentColor = IM_COL32(58, 92, 155, 238); // DirectClip
                if (isCurrent)
                {
                    accentColor = IM_COL32(48, 175, 90, 248);
                }
                else if (isDefault)
                {
                    accentColor = IM_COL32(188, 145, 38, 245);
                }
                else if (node.blendTree.type == Scene::AnimatorBlendTreeType::Blend1D)
                {
                    accentColor = IM_COL32(42, 120, 200, 238);
                }
                else if (node.blendTree.type == Scene::AnimatorBlendTreeType::Blend2D)
                {
                    accentColor = IM_COL32(118, 56, 200, 238);
                }

                const float barH = 4.5f * m_canvasZoom;
                drawList->AddRectFilled(
                    ImVec2(nodeMin.x + 2.0f, nodeMin.y + 2.0f),
                    ImVec2(nodeMax.x - 2.0f, nodeMin.y + 2.0f + barH),
                    accentColor, 4.0f, ImDrawFlags_RoundCornersTop);
            }

            const char* nodeName = node.name.empty() ? "<unnamed>" : node.name.c_str();
            drawList->AddText(ImVec2(nodeMin.x + 8.0f, nodeMin.y + 8.0f), IM_COL32(245, 245, 245, 255), nodeName);
            drawList->AddText(
                ImVec2(nodeMin.x + 8.0f, nodeMin.y + 26.0f),
                IM_COL32(175, 190, 215, 220),
                node.motionGraphId.IsValid() ? "Motion Graph" : BlendTreeTypeLabel(node.blendTree.type));

            // Subtitle: clip name for DirectClip, parameter name for blend states
            {
                char subtitleBuf[40]{};
                BuildStateSubtitleLabel(*animator, node, assetDatabase, subtitleBuf, sizeof(subtitleBuf));

                if (subtitleBuf[0] != '\0')
                {
                    drawList->AddText(
                        ImVec2(nodeMin.x + 8.0f, nodeMin.y + 44.0f),
                        IM_COL32(130, 175, 215, 195), subtitleBuf);
                }
            }

            if (isDefault)
            {
                drawList->AddText(ImVec2(nodeMin.x + 8.0f, nodeMin.y + 62.0f), IM_COL32(246, 210, 120, 255), "[Entry]");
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
                        if (!m_undoInhibit)
                        {
                            auto* undoCmd = new AnimGraphEditCommand{};
                            undoCmd->panel = this;
                            undoCmd->smBefore         = animator->stateMachine;
                            undoCmd->graphAssetBefore  = animator->graphAsset;
                            undoCmd->positionsBefore   = m_stateNodePositions;

                            Scene::AnimatorTransition transition{};
                            transition.fromStateIndex = m_pendingTransitionFromState;
                            transition.toStateIndex = i;
                            transition.duration = 0.15f;
                            transition.hasExitTime = false;
                            transition.exitTime = 0.0f;
                            transition.canInterrupt = false;
                            animator->stateMachine.transitions.push_back(transition);

                            undoCmd->smAfter         = animator->stateMachine;
                            undoCmd->graphAssetAfter  = animator->graphAsset;
                            undoCmd->positionsAfter   = m_stateNodePositions;
                            m_undoRedo.Execute(undoCmd);
                        }
                        else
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

            if (ImGui::IsItemHovered()
                && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)
                && node.motionGraphId.IsValid()
                && animator->graphAsset.graphAsset.FindGraph(node.motionGraphId) != nullptr)
            {
                m_graphBreadcrumb.push_back(node.motionGraphId);
                m_selectedTransitionIndex = -1;
                m_pendingTransitionFromState = -2;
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

                const bool hasOutputPoseLink = HasStateOutputPoseLink(*animator, i);
                if (!hasOutputPoseLink)
                {
                    if (ImGui::MenuItem("Link To Output Pose"))
                    {
                        SetStateOutputPoseLink(*animator, i, true);
                    }
                }
                else
                {
                    if (ImGui::MenuItem("Unlink From Output Pose"))
                    {
                        SetStateOutputPoseLink(*animator, i, false);
                    }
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
                if (node.motionGraphId.IsValid())
                {
                    ImGui::Separator();
                    ImGui::TextUnformatted("Double-click to edit the state's motion graph.");
                }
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
        else if (canvasHovered
                 && !hoveredStateNode
                 && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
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
            if (ImGui::MenuItem("Create State"))
            {
                if (!m_undoInhibit)
                {
                    auto* undoCmd = new AnimGraphEditCommand{};
                    undoCmd->panel = this;
                    undoCmd->smBefore        = animator->stateMachine;
                    undoCmd->graphAssetBefore = animator->graphAsset;
                    undoCmd->positionsBefore  = m_stateNodePositions;

                    AddState(*animator,
                             m_canvasContextSpawnGraphPos,
                             m_stateNodePositions,
                             m_selectedStateIndex);

                    if (m_selectedStateIndex >= 0
                        && static_cast<usize>(m_selectedStateIndex) < animator->stateMachine.states.size())
                    {
                        Scene::AnimatorState& newState = animator->stateMachine.states[static_cast<usize>(m_selectedStateIndex)];
                        EnsureStateMotionGraph(animator->graphAsset, newState, newState.name);
                    }

                    undoCmd->smAfter        = animator->stateMachine;
                    undoCmd->graphAssetAfter = animator->graphAsset;
                    undoCmd->positionsAfter  = m_stateNodePositions;
                    m_undoRedo.Execute(undoCmd);
                }
                else
                {
                    AddState(*animator,
                             m_canvasContextSpawnGraphPos,
                             m_stateNodePositions,
                             m_selectedStateIndex);

                    if (m_selectedStateIndex >= 0
                        && static_cast<usize>(m_selectedStateIndex) < animator->stateMachine.states.size())
                    {
                        Scene::AnimatorState& newState = animator->stateMachine.states[static_cast<usize>(m_selectedStateIndex)];
                        EnsureStateMotionGraph(animator->graphAsset, newState, newState.name);
                    }
                }
            } // if (ImGui::MenuItem("Create State"))

            const bool canCreateTransition = !animator->stateMachine.states.empty()
                && m_selectedStateIndex >= 0
                && static_cast<usize>(m_selectedStateIndex) < animator->stateMachine.states.size();
            if (ImGui::MenuItem("Create Transition Link", nullptr, false, canCreateTransition))
            {
                m_pendingTransitionFromState = m_selectedStateIndex;
            }

            ImGui::EndPopup();
        }

        if (canvasHovered
            && ImGui::IsMouseClicked(ImGuiMouseButton_Left)
            && !clickedStateNode
            )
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
            if (!m_undoInhibit)
            {
                auto* undoCmd = new AnimGraphEditCommand{};
                undoCmd->panel = this;
                undoCmd->smBefore         = animator->stateMachine;
                undoCmd->graphAssetBefore  = animator->graphAsset;
                undoCmd->positionsBefore   = m_stateNodePositions;

                if (static_cast<usize>(deleteStateIndex) < animator->stateMachine.states.size())
                {
                    RemoveStateMotionGraph(
                        animator->graphAsset,
                        animator->stateMachine.states[static_cast<usize>(deleteStateIndex)]);
                }
                RemoveStateAndFixTransitions(*animator, deleteStateIndex);
                if (static_cast<usize>(deleteStateIndex) < m_stateNodePositions.size())
                {
                    m_stateNodePositions.erase(m_stateNodePositions.begin() + deleteStateIndex);
                }

                undoCmd->smAfter         = animator->stateMachine;
                undoCmd->graphAssetAfter  = animator->graphAsset;
                undoCmd->positionsAfter   = m_stateNodePositions;
                m_undoRedo.Execute(undoCmd);
            }
            else
            {
                if (static_cast<usize>(deleteStateIndex) < animator->stateMachine.states.size())
                {
                    RemoveStateMotionGraph(
                        animator->graphAsset,
                        animator->stateMachine.states[static_cast<usize>(deleteStateIndex)]);
                }
                RemoveStateAndFixTransitions(*animator, deleteStateIndex);
                if (static_cast<usize>(deleteStateIndex) < m_stateNodePositions.size())
                {
                    m_stateNodePositions.erase(m_stateNodePositions.begin() + deleteStateIndex);
                }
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
            // "Any State" drawn as a small floating node badge in the top-left corner of the canvas
            const ImVec2 anyNodeMin = ImVec2(canvasOrigin.x + 8.0f, canvasOrigin.y + 8.0f);
            const ImVec2 anyNodeMax = ImVec2(anyNodeMin.x + 88.0f, anyNodeMin.y + 28.0f);
            drawList->AddRectFilled(anyNodeMin, anyNodeMax, IM_COL32(85, 42, 108, 215), 4.0f);
            drawList->AddRect(anyNodeMin, anyNodeMax, IM_COL32(190, 120, 230, 235), 4.0f, 0, 1.5f);
            drawList->AddText(ImVec2(anyNodeMin.x + 7.0f, anyNodeMin.y + 7.0f),
                              IM_COL32(228, 192, 245, 255), "Any State");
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

            // Overlay banner at bottom of canvas while creating a transition
            const char* srcLabel2 = (m_pendingTransitionFromState == -1)
                ? "Any State"
                : ResolveStateName(animator->stateMachine.states, m_pendingTransitionFromState);
            char overlayBuf[160]{};
            std::snprintf(overlayBuf, sizeof(overlayBuf),
                          "  Transition from \"%s\"  â€”  click target state  [right-click to cancel]",
                          srcLabel2);
            drawList->AddRectFilled(
                ImVec2(canvasOrigin.x, canvasMax.y - 22.0f),
                ImVec2(canvasMax.x,    canvasMax.y),
                IM_COL32(70, 52, 18, 195), 0.0f);
            drawList->AddText(
                ImVec2(canvasOrigin.x + 6.0f, canvasMax.y - 18.0f),
                IM_COL32(245, 200, 80, 255), overlayBuf);
        }

        if (m_pendingTransitionFromState == -2)
        {
            drawList->AddText(
                ImVec2(canvasOrigin.x + 8.0f, canvasMax.y - 22.0f),
                IM_COL32(185, 188, 200, 140),
                "Right-click state -> Start Transition Link. Left-click target to create.");
        }

        // Zoom level indicator (bottom-right corner)
        {
            char zoomBuf[16]{};
            std::snprintf(zoomBuf, sizeof(zoomBuf), "%.0f%%", m_canvasZoom * 100.0f);
            const ImVec2 zoomSize = ImGui::CalcTextSize(zoomBuf);
            drawList->AddText(
                ImVec2(canvasMax.x - zoomSize.x - 10.0f, canvasMax.y - zoomSize.y - 26.0f),
                IM_COL32(155, 158, 175, 115), zoomBuf);
        }

        drawList->PopClipRect();
        }
    }
    m_graphCanvasFocused = ImGui::IsWindowFocused();
    ImGui::EndChild();

    // Handle Ctrl+Z / Ctrl+Y when the graph canvas has focus.
    if (m_graphCanvasFocused && !ImGui::GetIO().WantTextInput)
    {
        const bool ctrl = ImGui::GetIO().KeyCtrl;
        if (ctrl && ImGui::IsKeyPressed(ImGuiKey_Z, false))
        {
            if (ImGui::GetIO().KeyShift) { m_undoRedo.Redo(); }
            else                          { m_undoRedo.Undo(); }
        }
        if (ctrl && ImGui::IsKeyPressed(ImGuiKey_Y, false))
        {
            m_undoRedo.Redo();
        }
    }

    ImGui::Spacing();

    // â”€â”€â”€ Inspector strip: shows selected state or selected transition â”€â”€â”€â”€â”€â”€â”€â”€â”€
    if (!editingStateGraphView && selectedPoseSourceNode != nullptr)
    {
        DrawPoseSourceInspectorStrip(*animator, *selectedPoseSourceNode, assetDatabase);
    }
    else if (editingMotionGraphView)
    {
        ImGui::Text("Right-click the canvas to create Direct Clip / Blend nodes. Connect one to Output Pose to drive this state.");
    }
    else if (!editingStateGraphView)
    {
        ImGui::Text("Double-click a State Graph node in the root graph to edit its state machine, or connect a pose node directly to Output Pose.");
    }
    else if (hasSelectedTransition)
    {
        DrawTransitionInspectorStrip(*animator);
    }
    else if (hasStates)
    {
        DrawStateInspectorStrip(*animator);
    }
    else
    {
        ImGui::Text("Right-click the canvas to create a state.");
    }

    if (editingStateGraphView)
    {
        activeStateGraphNode->stateMachine = animator->stateMachine;
    }

    ImGui::EndChild(); // AnimSysRight
}

void AnimationGraphPanel::DrawPoseSourceInspectorStrip(Scene::AnimatorComponent& animator,
                                                       Scene::PoseSourceNode& poseSourceNode,
                                                       const Asset::AssetDatabase* assetDatabase)
{
    ImGui::Text("Selected Node: %s", poseSourceNode.name.empty() ? "<unnamed>" : poseSourceNode.name.c_str());
    ImGui::Text("Node Type: %s", BlendTreeTypeLabel(poseSourceNode.blendTree.type));
    ImGui::Separator();

    if (BeginPropertyGrid("InspectorStrip"))
    {
        switch (poseSourceNode.blendTree.type)
        {
            case Scene::AnimatorBlendTreeType::DirectClip:
            {
                EndPropertyGrid();
                static_cast<void>(DrawMotionSelector(
                    animator,
                    assetDatabase,
                    "PickMainGraphDirectAnimationAsset",
                    poseSourceNode.blendTree.clipAssetId,
                    poseSourceNode.blendTree.clipIndex));
                return;
            }
            case Scene::AnimatorBlendTreeType::Blend1D:
            {
                DrawPropertyRowLabel("Blend Parameter");
                static_cast<void>(DrawParameterNameCombo("##BlendParameter", poseSourceNode.blendTree.parameterX, animator));
                DrawPropertyDragFloat("Point Fade Duration", &poseSourceNode.blendTree.blendFadeDuration, 0.01f, 0.0f, 5.0f, "%.2fs");
                EndPropertyGrid();
                poseSourceNode.blendTree.blendFadeDuration = std::max(poseSourceNode.blendTree.blendFadeDuration, 0.0f);
                ImGui::Text("Edit detailed 1D points in Blend Tree Details.");
                break;
            }
            case Scene::AnimatorBlendTreeType::Blend2D:
            {
                DrawPropertyRowLabel("Blend Parameter X");
                static_cast<void>(DrawParameterNameCombo("##BlendParameterX", poseSourceNode.blendTree.parameterX, animator));
                DrawPropertyRowLabel("Blend Parameter Y");
                static_cast<void>(DrawParameterNameCombo("##BlendParameterY", poseSourceNode.blendTree.parameterY, animator));
                EndPropertyGrid();
                ImGui::Text("Edit detailed 2D points in Blend Tree Details.");
                break;
            }
            default:
                EndPropertyGrid();
                break;
        }
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// DrawParametersSidebar
// Compact table-based parameter list with type badge, inline name edit,
// live value widget, and delete button. Also shows entry state selector
// and runtime debug info.
// ─────────────────────────────────────────────────────────────────────────────
void AnimationGraphPanel::DrawParametersSidebar(Scene::AnimatorComponent& animator)
{
    // ── Header row ──────────────────────────────────────────────────────────
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Parameters");
    const float addBtnX = ImGui::GetContentRegionAvail().x - 18.0f + ImGui::GetCursorPosX();
    ImGui::SameLine(addBtnX);
    if (ImGui::SmallButton("+##AddParamSidebar"))
    {
        Scene::AnimatorParameter p{};
        p.name = BuildUniqueParameterName(animator);
        p.type = Scene::AnimatorParameterType::Float;
        animator.parameters.push_back(std::move(p));
    }
    ImGui::Separator();

    // ── Compact parameter table ──────────────────────────────────────────────
    if (animator.parameters.empty())
    {
        ImGui::TextDisabled("No parameters. Press + to add.");
    }
    else
    {
        constexpr ImGuiTableFlags kTableFlags =
            ImGuiTableFlags_NoSavedSettings | ImGuiTableFlags_NoBordersInBody;

        if (ImGui::BeginTable("ParamTableSidebar", 4, kTableFlags))
        {
            ImGui::TableSetupColumn("Type",  ImGuiTableColumnFlags_WidthFixed,   16.0f);
            ImGui::TableSetupColumn("Name",  ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthFixed,   58.0f);
            ImGui::TableSetupColumn("Del",   ImGuiTableColumnFlags_WidthFixed,   14.0f);

            i32 paramToRemove = -1;
            for (i32 i = 0; i < static_cast<i32>(animator.parameters.size()); ++i)
            {
                Scene::AnimatorParameter& param = animator.parameters[static_cast<usize>(i)];
                ImGui::PushID(i);
                ImGui::TableNextRow();

                // Type badge
                ImGui::TableSetColumnIndex(0);
                const char* typeChar = "F";
                ImVec4 badgeColor = ImVec4(0.22f, 0.52f, 0.84f, 0.9f);
                switch (param.type)
                {
                    case Scene::AnimatorParameterType::Int:
                        typeChar = "I"; badgeColor = ImVec4(0.22f, 0.70f, 0.35f, 0.9f); break;
                    case Scene::AnimatorParameterType::Bool:
                        typeChar = "B"; badgeColor = ImVec4(0.80f, 0.58f, 0.12f, 0.9f); break;
                    case Scene::AnimatorParameterType::Trigger:
                        typeChar = "T"; badgeColor = ImVec4(0.68f, 0.22f, 0.82f, 0.9f); break;
                    default: break;
                }
                ImGui::PushStyleColor(ImGuiCol_Button,        badgeColor);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, badgeColor);
                ImGui::PushStyleColor(ImGuiCol_ButtonActive,  badgeColor);
                ImGui::SmallButton(typeChar);
                ImGui::PopStyleColor(3);

                // Name (inline edit)
                ImGui::TableSetColumnIndex(1);
                char nameBuf[128]{};
                std::snprintf(nameBuf, sizeof(nameBuf), "%s", param.name.c_str());
                ImGui::SetNextItemWidth(-1.0f);
                if (ImGui::InputText("##PName", nameBuf, sizeof(nameBuf)))
                {
                    param.name = nameBuf;
                }

                // Value widget
                ImGui::TableSetColumnIndex(2);
                ImGui::SetNextItemWidth(-1.0f);
                switch (param.type)
                {
                    case Scene::AnimatorParameterType::Float:
                        ImGui::DragFloat("##PVf", &param.floatValue, 0.01f, -10000.0f, 10000.0f, "%.2f");
                        break;
                    case Scene::AnimatorParameterType::Int:
                        ImGui::DragInt("##PVi", &param.intValue, 1.0f, -10000, 10000);
                        break;
                    case Scene::AnimatorParameterType::Bool:
                        ImGui::Checkbox("##PVb", &param.boolValue);
                        break;
                    case Scene::AnimatorParameterType::Trigger:
                        if (ImGui::SmallButton(param.triggerArmed ? "Armed##PVt" : "Fire##PVt"))
                        {
                            param.triggerArmed = true;
                        }
                        break;
                    default:
                        break;
                }

                // Delete
                ImGui::TableSetColumnIndex(3);
                if (ImGui::SmallButton("x##PDel"))
                {
                    paramToRemove = i;
                }

                ImGui::PopID();
            }

            ImGui::EndTable();

            if (paramToRemove >= 0)
            {
                animator.parameters.erase(animator.parameters.begin() + paramToRemove);
            }
        }
    }

    // ── Entry state selector ────────────────────────────────────────────────
    ImGui::Spacing();
    ImGui::Separator();
    if (!animator.stateMachine.states.empty())
    {
        ImGui::AlignTextToFramePadding();
        ImGui::Text("Entry:");
        ImGui::SameLine();
        i32 entryIdx = animator.stateMachine.defaultStateIndex;
        ImGui::SetNextItemWidth(-1.0f);
        if (DrawStateIndexCombo("##SidebarEntry", entryIdx, animator.stateMachine.states, false))
        {
            animator.stateMachine.defaultStateIndex = entryIdx;
        }
    }
    else
    {
        ImGui::TextDisabled("No states yet.");
    }

    // ── Runtime info ─────────────────────────────────────────────────────────
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Text("Runtime");
    if (animator.initialized)
    {
        const i32 runtimeIdx = animator.currentStateIndex;
        const char* runtimeName = (runtimeIdx >= 0)
            ? ResolveStateName(animator.stateMachine.states, runtimeIdx)
            : "—";
        ImGui::TextColored(ImVec4(0.5f, 1.0f, 0.6f, 1.0f), "%s", runtimeName);
        ImGui::Text("t = %.2fs", animator.stateTime);
        if (animator.transitioning && animator.transitionDuration > 0.0f)
        {
            const f32 pct = std::clamp(
                animator.transitionTime / animator.transitionDuration, 0.0f, 1.0f) * 100.0f;
            ImGui::TextColored(ImVec4(0.8f, 0.8f, 0.4f, 1.0f),
                               "--> %s (%.0f%%)",
                               ResolveStateName(animator.stateMachine.states, animator.targetStateIndex),
                               pct);
        }
    }
    else
    {
        ImGui::TextDisabled("not initialized");
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// DrawStateInspectorStrip
// Bottom inspector strip shown when a state node is selected.
// ─────────────────────────────────────────────────────────────────────────────
void AnimationGraphPanel::DrawStateInspectorStrip(Scene::AnimatorComponent& animator)
{
    if (animator.stateMachine.states.empty())
    {
        ImGui::Text("Right-click the canvas to create a state.");
        return;
    }

    Scene::AnimatorState& s = animator.stateMachine.states[static_cast<usize>(m_selectedStateIndex)];
    const bool isEntry = (m_selectedStateIndex == animator.stateMachine.defaultStateIndex);

    // ── Header ────────────────────────────────────────────────────────────────
    const ImVec4 headerColor = isEntry
        ? ImVec4(1.0f, 0.85f, 0.35f, 1.0f)
        : ImVec4(0.92f, 0.92f, 0.96f, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_Text, headerColor);
    char headerBuf[128]{};
    std::snprintf(headerBuf, sizeof(headerBuf),
                  "State: %s%s",
                  s.name.empty() ? "<unnamed>" : s.name.c_str(),
                  isEntry ? "  [Entry]" : "");
    ImGui::TextUnformatted(headerBuf);
    ImGui::PopStyleColor();
    ImGui::SameLine();
    ImGui::Text("[%s]", s.motionGraphId.IsValid() ? "Motion Graph" : BlendTreeTypeLabel(s.blendTree.type));
    ImGui::Separator();

    // ── Name / Speed / Loop ───────────────────────────────────────────────────
    char nameBuf[128]{};
    std::snprintf(nameBuf, sizeof(nameBuf), "%s", s.name.c_str());
    ImGui::SetNextItemWidth(130.0f);
    if (ImGui::InputText("##StateNameStrip", nameBuf, sizeof(nameBuf)))
    {
        s.name = nameBuf;
        if (s.motionGraphId.IsValid())
        {
            if (Scene::NodeGraph* graph = animator.graphAsset.graphAsset.FindGraph(s.motionGraphId))
            {
                graph->name = s.name;
            }
        }
    }
    ImGui::SameLine(0, 6);
    ImGui::SetNextItemWidth(68.0f);
    ImGui::DragFloat("##SpeedStrip", &s.speedMultiplier, 0.01f, 0.0f, 10.0f, "x%.2f");
    s.speedMultiplier = std::max(s.speedMultiplier, 0.0f);
    ImGui::SameLine(0, 6);
    ImGui::Checkbox("Loop##StateStrip", &s.loop);
    ImGui::SameLine(0, 8);
    if (!isEntry && ImGui::SmallButton("Set Entry##StateStrip"))
    {
        animator.stateMachine.defaultStateIndex = m_selectedStateIndex;
    }
    ImGui::SameLine(0, 6);
    if (ImGui::SmallButton("Reset Runtime##StateStrip"))
    {
        animator.initialized   = false;
        animator.transitioning = false;
        animator.currentStateIndex  = -1;
        animator.sourceStateIndex   = -1;
        animator.targetStateIndex   = -1;
        animator.stateTime          = 0.0f;
        animator.transitionTime     = 0.0f;
        animator.transitionDuration = 0.0f;
    }

    // ── Blend tree type selector / motion graph entry ────────────────────────
    if (s.motionGraphId.IsValid())
    {
        if (ImGui::SmallButton("Open State Graph##StateStrip"))
        {
            m_graphBreadcrumb.push_back(s.motionGraphId);
            m_selectedTransitionIndex = -1;
            m_pendingTransitionFromState = -2;
        }
        ImGui::SameLine(0, 8);
        ImGui::Text("Graph-authored state. Connect a pose node to Output Pose inside the subgraph.");
    }
    else
    {
        int btype = static_cast<int>(s.blendTree.type);
        ImGui::SetNextItemWidth(110.0f);
        if (ImGui::Combo("##BlendTypeStrip", &btype, "Direct Clip\0Blend 1D\0Blend 2D\0"))
        {
            s.blendTree.type = static_cast<Scene::AnimatorBlendTreeType>(std::clamp(btype, 0, 2));
        }
        if (s.blendTree.type != Scene::AnimatorBlendTreeType::DirectClip
            && !s.blendTree.parameterX.empty())
        {
            ImGui::SameLine();
            ImGui::Text("X: %s", s.blendTree.parameterX.c_str());
        }
        if (s.blendTree.type == Scene::AnimatorBlendTreeType::Blend2D
            && !s.blendTree.parameterY.empty())
        {
            ImGui::SameLine();
            ImGui::Text("Y: %s", s.blendTree.parameterY.c_str());
        }
        if (s.blendTree.type != Scene::AnimatorBlendTreeType::DirectClip)
        {
            ImGui::SameLine();
            ImGui::Text("(edit in Blend Tree panel)");
        }
    }

    // ── Outgoing transitions compact list ──────────────────────────────────────
    ImGui::Separator();
    ImGui::Text(
        HasStateOutputPoseLink(animator, m_selectedStateIndex)
            ? "Output Pose: linked"
            : "Output Pose: not linked (state emits no pose)");

    bool hasOutgoing = false;
    i32 removeTransitionIdx = -1;
    for (i32 ti = 0; ti < static_cast<i32>(animator.stateMachine.transitions.size()); ++ti)
    {
        const Scene::AnimatorTransition& t =
            animator.stateMachine.transitions[static_cast<usize>(ti)];
        if (t.fromStateIndex != m_selectedStateIndex || t.toStateIndex < 0)
        {
            continue;
        }
        hasOutgoing = true;
        ImGui::PushID(ti);
        ImGui::BulletText("-> %s  (%.2fs | %u cond)",
                          ResolveStateName(animator.stateMachine.states, t.toStateIndex),
                          t.duration,
                          static_cast<u32>(t.conditions.size()));
        ImGui::SameLine();
        if (ImGui::SmallButton("Edit##TransSel"))
        {
            m_selectedTransitionIndex = ti;
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Del##TransDel"))
        {
            removeTransitionIdx = ti;
        }
        ImGui::PopID();
    }
    if (!hasOutgoing)
    {
        ImGui::Text("No outgoing transitions. Right-click node to add one.");
    }
    if (removeTransitionIdx >= 0
        && static_cast<usize>(removeTransitionIdx) < animator.stateMachine.transitions.size())
    {
        if (!m_undoInhibit)
        {
            auto* undoCmd = new AnimGraphEditCommand{};
            undoCmd->panel = this;
            undoCmd->smBefore         = animator.stateMachine;
            undoCmd->graphAssetBefore  = animator.graphAsset;
            undoCmd->positionsBefore   = m_stateNodePositions;

            animator.stateMachine.transitions.erase(
                animator.stateMachine.transitions.begin() + removeTransitionIdx);

            undoCmd->smAfter         = animator.stateMachine;
            undoCmd->graphAssetAfter  = animator.graphAsset;
            undoCmd->positionsAfter   = m_stateNodePositions;
            m_undoRedo.Execute(undoCmd);
        }
        else
        {
            animator.stateMachine.transitions.erase(
                animator.stateMachine.transitions.begin() + removeTransitionIdx);
        }
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// DrawTransitionInspectorStrip
// Bottom inspector strip shown when a transition arrow is selected.
// ─────────────────────────────────────────────────────────────────────────────
void AnimationGraphPanel::DrawTransitionInspectorStrip(Scene::AnimatorComponent& animator)
{
    if (m_selectedTransitionIndex < 0
        || static_cast<usize>(m_selectedTransitionIndex) >= animator.stateMachine.transitions.size())
    {
        ImGui::Text("Select a transition arrow to edit it.");
        return;
    }

    Scene::AnimatorTransition& t =
        animator.stateMachine.transitions[static_cast<usize>(m_selectedTransitionIndex)];
    if (t.toStateIndex < 0)
    {
        ImGui::Text("Selected item is an Output Pose link, not a timed transition.");
        if (ImGui::SmallButton("Back to State##OutputLinkBack"))
        {
            m_selectedTransitionIndex = -1;
        }
        return;
    }

    const char* fromLabel = (t.fromStateIndex == -1)
        ? "Any State"
        : ResolveStateName(animator.stateMachine.states, t.fromStateIndex);
    const char* toLabel = ResolveStateName(animator.stateMachine.states, t.toStateIndex);

    // ── Header ────────────────────────────────────────────────────────────────
    ImGui::TextColored(ImVec4(0.95f, 0.75f, 0.45f, 1.0f), "Transition:  %s  ->  %s", fromLabel, toLabel);
    ImGui::Separator();

    // ── Properties row ────────────────────────────────────────────────────────
    ImGui::SetNextItemWidth(72.0f);
    ImGui::DragFloat("##TDur", &t.duration, 0.01f, 0.0f, 5.0f, "%.3fs");
    t.duration = std::max(t.duration, 0.0f);
    ImGui::SameLine(0, 2);
    ImGui::Text("Dur");
    ImGui::SameLine(0, 10);
    ImGui::Checkbox("Exit Time##TExitT", &t.hasExitTime);
    if (t.hasExitTime)
    {
        ImGui::SameLine(0, 4);
        ImGui::SetNextItemWidth(58.0f);
        ImGui::DragFloat("##TExitTV", &t.exitTime, 0.01f, 0.0f, 1.0f, "%.2f");
        t.exitTime = std::clamp(t.exitTime, 0.0f, 1.0f);
    }
    ImGui::SameLine(0, 10);
    ImGui::Checkbox("Interrupt##TIntr", &t.canInterrupt);

    // ── Conditions ────────────────────────────────────────────────────────────
    ImGui::Separator();
    i32 condToRemove = -1;
    for (i32 ci = 0; ci < static_cast<i32>(t.conditions.size()); ++ci)
    {
        Scene::AnimatorCondition& cond = t.conditions[static_cast<usize>(ci)];
        ImGui::PushID(ci);

        ImGui::SetNextItemWidth(85.0f);
        static_cast<void>(DrawParameterNameCombo("##CondParam", cond.parameter, animator));
        ImGui::SameLine(0, 4);

        int op = static_cast<int>(cond.op);
        ImGui::SetNextItemWidth(78.0f);
        if (ImGui::Combo("##CondOp", &op, "Greater\0Less\0Equal\0Not Equal\0True\0False\0"))
        {
            cond.op = static_cast<Scene::AnimatorConditionOp>(std::clamp(op, 0, 5));
        }
        ImGui::SameLine(0, 4);

        const Scene::AnimatorParameter* param = FindParameterByName(animator, cond.parameter);
        const Scene::AnimatorParameterType ptype =
            (param != nullptr) ? param->type : Scene::AnimatorParameterType::Float;

        if (cond.op == Scene::AnimatorConditionOp::Greater
            || cond.op == Scene::AnimatorConditionOp::Less)
        {
            ImGui::SetNextItemWidth(62.0f);
            if (ptype == Scene::AnimatorParameterType::Int)
            {
                ImGui::InputInt("##CondVi", &cond.intValue);
            }
            else
            {
                ImGui::DragFloat("##CondVf", &cond.floatValue, 0.01f, -10000.0f, 10000.0f, "%.2f");
            }
        }
        else if (cond.op == Scene::AnimatorConditionOp::Equal
                 || cond.op == Scene::AnimatorConditionOp::NotEqual)
        {
            ImGui::SetNextItemWidth(62.0f);
            switch (ptype)
            {
                case Scene::AnimatorParameterType::Int:
                    ImGui::InputInt("##CondVi", &cond.intValue);
                    break;
                case Scene::AnimatorParameterType::Bool:
                case Scene::AnimatorParameterType::Trigger:
                    ImGui::Checkbox("##CondVb", &cond.boolValue);
                    break;
                default:
                    ImGui::DragFloat("##CondVf", &cond.floatValue, 0.01f, -10000.0f, 10000.0f, "%.2f");
                    break;
            }
        }
        else
        {
            ImGui::TextDisabled("—");
        }

        ImGui::SameLine(0, 4);
        if (ImGui::SmallButton("x##DelCond"))
        {
            condToRemove = ci;
        }
        ImGui::PopID();
    }

    if (condToRemove >= 0)
    {
        t.conditions.erase(t.conditions.begin() + condToRemove);
    }

    // ── Action buttons ────────────────────────────────────────────────────────
    if (ImGui::SmallButton("+ Condition##TAddCond"))
    {
        Scene::AnimatorCondition cond{};
        if (!animator.parameters.empty())
        {
            cond.parameter = animator.parameters.front().name;
        }
        cond.op = Scene::AnimatorConditionOp::Greater;
        cond.floatValue = 0.0f;
        t.conditions.push_back(cond);
    }
    ImGui::SameLine(0, 12);
    if (ImGui::SmallButton("Back to State##TBack"))
    {
        m_selectedTransitionIndex = -1;
    }
    ImGui::SameLine(0, 12);
    if (ImGui::SmallButton("Delete Transition##TDel"))
    {
        if (!m_undoInhibit)
        {
            auto* undoCmd = new AnimGraphEditCommand{};
            undoCmd->panel = this;
            undoCmd->smBefore         = animator.stateMachine;
            undoCmd->graphAssetBefore  = animator.graphAsset;
            undoCmd->positionsBefore   = m_stateNodePositions;

            animator.stateMachine.transitions.erase(
                animator.stateMachine.transitions.begin() + m_selectedTransitionIndex);
            m_selectedTransitionIndex = -1;

            undoCmd->smAfter         = animator.stateMachine;
            undoCmd->graphAssetAfter  = animator.graphAsset;
            undoCmd->positionsAfter   = m_stateNodePositions;
            m_undoRedo.Execute(undoCmd);
        }
        else
        {
            animator.stateMachine.transitions.erase(
                animator.stateMachine.transitions.begin() + m_selectedTransitionIndex);
            m_selectedTransitionIndex = -1;
        }
    }
}

} // namespace Genesis::Editor

