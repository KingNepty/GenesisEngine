/// @file AnimatorBlendTreePanel.cpp
/// @brief Animator blend-tree authoring panel implementation.

#include <Genesis/Asset/AssetDatabase.h>
#include <Genesis/Editor/Panels/AnimatorBlendTreePanel.h>

#include <Genesis/Editor/ImGuiPanelHelpers.h>
#include <Genesis/Editor/EditorState.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/Scene/SkeletalAnimationComponent.h>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

namespace Genesis::Editor
{

namespace
{

[[nodiscard]] const char* ResolveClipName(const Scene::AnimatorComponent& animator, i32 clipIndex);
[[nodiscard]] bool DrawClipCombo(const char* label, const Scene::AnimatorComponent& animator, i32& ioClipIndex);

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

[[nodiscard]] Scene::PoseSourceNode* FindConnectedPoseSourceNode(Scene::AnimationGraphAsset& animationGraphAsset,
                                                                 Asset::AssetID graphId,
                                                                 Scene::GraphNode** outGraphNode = nullptr)
{
    if (outGraphNode != nullptr)
    {
        *outGraphNode = nullptr;
    }

    Scene::NodeGraph* graph = animationGraphAsset.graphAsset.FindGraph(graphId);
    if (graph == nullptr)
    {
        return nullptr;
    }

    const Asset::AssetID outputPoseInputPin = ResolveOutputPoseInputPin(*graph);
    if (!outputPoseInputPin.IsValid())
    {
        return nullptr;
    }

    for (const Scene::GraphLink& link : graph->links)
    {
        if (link.inputPinId != outputPoseInputPin)
        {
            continue;
        }

        for (Scene::GraphNode& graphNode : graph->nodes)
        {
            for (const Scene::GraphPin& outputPin : graphNode.outputs)
            {
                if (outputPin.id != link.outputPinId)
                {
                    continue;
                }

                Scene::PoseSourceNode* poseSourceNode = animationGraphAsset.FindPoseSourceNode(graphNode.id);
                if (poseSourceNode != nullptr && outGraphNode != nullptr)
                {
                    *outGraphNode = &graphNode;
                }
                return poseSourceNode;
            }
        }
    }

    return nullptr;
}

[[nodiscard]] Scene::PoseSourceNode* EnsureEditableMotionGraphPoseSource(
    Scene::AnimationGraphAsset& animationGraphAsset,
    const Scene::AnimatorState& state,
    Scene::GraphNode** outGraphNode = nullptr)
{
    if (outGraphNode != nullptr)
    {
        *outGraphNode = nullptr;
    }

    if (!state.motionGraphId.IsValid())
    {
        return nullptr;
    }

    if (Scene::PoseSourceNode* connectedPoseSource = FindConnectedPoseSourceNode(
            animationGraphAsset,
            state.motionGraphId,
            outGraphNode))
    {
        return connectedPoseSource;
    }

    Scene::NodeGraph* motionGraph = animationGraphAsset.graphAsset.FindGraph(state.motionGraphId);
    if (motionGraph == nullptr)
    {
        return nullptr;
    }

    const Asset::AssetID outputPoseInputPin = ResolveOutputPoseInputPin(*motionGraph);
    if (!outputPoseInputPin.IsValid())
    {
        return nullptr;
    }

    Scene::GraphNode* singlePoseSourceGraphNode = nullptr;
    Scene::PoseSourceNode* singlePoseSourceNode = nullptr;
    usize poseSourceCount = 0;
    usize authoredNodeCount = 0;
    for (Scene::GraphNode& graphNode : motionGraph->nodes)
    {
        if (graphNode.type == Scene::OutputPoseNode::kTypeName)
        {
            continue;
        }

        ++authoredNodeCount;
        if (!Scene::IsPoseSourceNodeType(graphNode.type))
        {
            continue;
        }

        ++poseSourceCount;
        if (poseSourceCount == 1u)
        {
            singlePoseSourceGraphNode = &graphNode;
            singlePoseSourceNode = animationGraphAsset.FindPoseSourceNode(graphNode.id);
        }
    }

    if (poseSourceCount == 1u && singlePoseSourceNode != nullptr && singlePoseSourceGraphNode != nullptr)
    {
        const bool linkAdded = motionGraph->AddLink(singlePoseSourceNode->poseOutputPinId, outputPoseInputPin);
        (void)linkAdded;
        if (outGraphNode != nullptr)
        {
            *outGraphNode = singlePoseSourceGraphNode;
        }
        return singlePoseSourceNode;
    }

    if (authoredNodeCount != 0u)
    {
        return nullptr;
    }

    Scene::PoseSourceNode poseSourceNode{};
    poseSourceNode.nodeId = GenerateUniqueGraphAssetId(animationGraphAsset);
    poseSourceNode.poseOutputPinId = GenerateUniqueGraphAssetId(animationGraphAsset);
    poseSourceNode.name = state.name.empty() ? "State" : state.name;
    poseSourceNode.blendTree = state.blendTree;

    Scene::GraphNode graphNode = Scene::BuildPoseSourceGraphNode(poseSourceNode);
    graphNode.position = Vec2(300.0f, 180.0f);
    motionGraph->nodes.push_back(static_cast<Scene::GraphNode&&>(graphNode));
    const bool linkAdded = motionGraph->AddLink(poseSourceNode.poseOutputPinId, outputPoseInputPin);
    (void)linkAdded;

    animationGraphAsset.poseSourceNodes.push_back(static_cast<Scene::PoseSourceNode&&>(poseSourceNode));
    Scene::PoseSourceNode* createdNode = animationGraphAsset.FindPoseSourceNode(motionGraph->nodes.back().id);
    if (outGraphNode != nullptr)
    {
        *outGraphNode = &motionGraph->nodes.back();
    }
    return createdNode;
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

[[nodiscard]] f32 NormalizeValue(f32 value, f32 minValue, f32 maxValue)
{
    const f32 range = maxValue - minValue;
    if (range <= 0.0001f)
    {
        return 0.5f;
    }

    return std::clamp((value - minValue) / range, 0.0f, 1.0f);
}

struct Blend2DBounds
{
    f32 minX = -1.0f;
    f32 maxX = 1.0f;
    f32 minY = -1.0f;
    f32 maxY = 1.0f;
};

[[nodiscard]] Blend2DBounds ComputeBlend2DBounds(const Scene::AnimatorBlendTree& tree,
                                                 bool hasRuntimeX,
                                                 f32 runtimeX,
                                                 bool hasRuntimeY,
                                                 f32 runtimeY)
{
    Blend2DBounds bounds{};

    bool hasAnyPoint = false;
    f32 minX = std::numeric_limits<f32>::max();
    f32 maxX = std::numeric_limits<f32>::lowest();
    f32 minY = std::numeric_limits<f32>::max();
    f32 maxY = std::numeric_limits<f32>::lowest();

    for (const Scene::AnimatorBlendTree2DPoint& point : tree.points2D)
    {
        hasAnyPoint = true;
        minX = std::min(minX, point.position.x);
        maxX = std::max(maxX, point.position.x);
        minY = std::min(minY, point.position.y);
        maxY = std::max(maxY, point.position.y);
    }

    if (!hasAnyPoint)
    {
        minX = -1.0f;
        maxX = 1.0f;
        minY = -1.0f;
        maxY = 1.0f;
    }

    if (hasRuntimeX)
    {
        minX = std::min(minX, runtimeX);
        maxX = std::max(maxX, runtimeX);
    }
    if (hasRuntimeY)
    {
        minY = std::min(minY, runtimeY);
        maxY = std::max(maxY, runtimeY);
    }

    if ((maxX - minX) < 0.2f)
    {
        minX -= 1.0f;
        maxX += 1.0f;
    }
    if ((maxY - minY) < 0.2f)
    {
        minY -= 1.0f;
        maxY += 1.0f;
    }

    const f32 padX = (maxX - minX) * 0.10f;
    const f32 padY = (maxY - minY) * 0.10f;
    bounds.minX = minX - padX;
    bounds.maxX = maxX + padX;
    bounds.minY = minY - padY;
    bounds.maxY = maxY + padY;
    return bounds;
}

} // namespace

bool AnimatorBlendTreePanel::Draw(PanelDrawContext& ctx, bool* pOpen)
{
    if (!ImGui::Begin("Animator Blend Tree", pOpen))
    {
        ImGui::End();
        return false;
    }

    DrawContent(ctx);

    ImGui::End();
    return false;
}

void AnimatorBlendTreePanel::DrawContent(PanelDrawContext& ctx)
{
    EditorState& state = ctx.editorState;
    ECS::Registry& registry = *ctx.registry;
    const Asset::AssetDatabase* assetDatabase = ctx.assetDatabase;
    if (!state.HasSelection() || !registry.IsAlive(state.selectedEntity))
    {
        ImGui::TextDisabled("Select an entity to edit blend trees.");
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

    DrawContent(*animator, entity, registry, assetDatabase);
}

void AnimatorBlendTreePanel::DrawContent(Scene::AnimatorComponent& animatorRef,
                                         ECS::Entity entity,
                                         ECS::Registry& registry,
                                         const Asset::AssetDatabase* assetDatabase)
{
    Scene::AnimatorComponent* animator = &animatorRef;

    if (animator->stateMachine.states.empty())
    {
        ImGui::TextDisabled("No states available. Create states in Animation System/Graph.");
        return;
    }

    m_selectedStateIndex = std::clamp(m_selectedStateIndex, 0, static_cast<i32>(animator->stateMachine.states.size()) - 1);
    static_cast<void>(DrawStateCombo("Editing State", m_selectedStateIndex, animator->stateMachine.states));

    Scene::AnimatorState& stateEntry = animator->stateMachine.states[static_cast<usize>(m_selectedStateIndex)];
    Scene::PoseSourceNode* graphPoseSourceNode = nullptr;
    Scene::GraphNode* graphPoseSourceGraphNode = nullptr;
    bool editingGraphMotion = false;
    if (stateEntry.motionGraphId.IsValid())
    {
        graphPoseSourceNode = EnsureEditableMotionGraphPoseSource(
            animator->graphAsset,
            stateEntry,
            &graphPoseSourceGraphNode);
        editingGraphMotion = (graphPoseSourceNode != nullptr);
    }

    Scene::AnimatorBlendTree* editedTree = editingGraphMotion
        ? &graphPoseSourceNode->blendTree
        : &stateEntry.blendTree;
    Scene::AnimatorBlendTree& tree = *editedTree;

    ImGui::Text("State: %s", ResolveStateName(animator->stateMachine.states, m_selectedStateIndex));
    ImGui::Text("Clip Library Size: %u", static_cast<u32>(animator->clipLibrary.size()));
    if (stateEntry.motionGraphId.IsValid())
    {
        if (editingGraphMotion)
        {
            ImGui::Text("Editing the state motion graph output pose source.");
        }
        else
        {
            ImGui::Text("This graph-authored state has no simple output pose source to edit here. Use Animation System.");
            return;
        }
    }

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
            static_cast<void>(DrawMotionSelector(
                *animator,
                assetDatabase,
                "PickDirectAnimationAsset",
                tree.clipAssetId,
                tree.clipIndex));
            break;
        }
        case Scene::AnimatorBlendTreeType::Blend1D:
        {
            if (BeginPropertyGrid("Blend1DProps"))
            {
                DrawPropertyRowLabel("Blend Parameter");
                static_cast<void>(DrawParameterCombo("##BlendParam", *animator, tree.parameterX));
                DrawPropertyDragFloat("Point Fade Duration", &tree.blendFadeDuration, 0.01f, 0.0f, 5.0f, "%.2fs");
                EndPropertyGrid();
            }
            tree.blendFadeDuration = std::max(tree.blendFadeDuration, 0.0f);

            i32 pointToRemove = -1;
            for (i32 i = 0; i < static_cast<i32>(tree.points1D.size()); ++i)
            {
                Scene::AnimatorBlendTree1DPoint& point = tree.points1D[static_cast<usize>(i)];
                ImGui::PushID(i);
                ImGui::Separator();
                char pointLabel[32]{};
                std::snprintf(pointLabel, sizeof(pointLabel), "Point %d", i);
                ImGui::TextUnformatted(pointLabel);
                if (BeginPropertyGrid("PointGrid"))
                {
                    DrawPropertyDragFloat("Threshold", &point.threshold, 0.01f, -1000.0f, 1000.0f, "%.3f");
                    EndPropertyGrid();
                }
                static_cast<void>(DrawMotionSelector(
                    *animator,
                    assetDatabase,
                    "PickPoint1DAnimationAsset",
                    point.animationAssetId,
                    point.clipIndex));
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

            f32 runtimeX = 0.0f;
            const bool hasRuntimeX = TryGetNumericParameterValue(*animator, tree.parameterX, runtimeX);
            ImGui::SeparatorText("1D Blend Space");
            if (!tree.parameterX.empty())
            {
                if (hasRuntimeX)
                {
                    ImGui::Text("Runtime %s: %.3f", tree.parameterX.c_str(), runtimeX);
                }
                else
                {
                    ImGui::TextDisabled("Parameter '%s' not available at runtime.", tree.parameterX.c_str());
                }
            }

            if (ImGui::BeginChild("Blend1DCanvas", ImVec2(0.0f, 160.0f), true, ImGuiWindowFlags_NoScrollbar))
            {
                const ImVec2 canvasOrigin = ImGui::GetCursorScreenPos();
                const ImVec2 canvasSize = ImGui::GetContentRegionAvail();
                const ImVec2 canvasMax = ImVec2(canvasOrigin.x + canvasSize.x, canvasOrigin.y + canvasSize.y);
                ImDrawList* drawList = ImGui::GetWindowDrawList();
                drawList->PushClipRect(canvasOrigin, canvasMax, true);

                ImGui::InvisibleButton("Blend1DCanvasSurface", canvasSize);

                const f32 padX = 24.0f;
                const f32 centerY = canvasOrigin.y + canvasSize.y * 0.55f;
                const f32 trackMinX = canvasOrigin.x + padX;
                const f32 trackMaxX = canvasMax.x - padX;
                const f32 trackWidth = std::max(trackMaxX - trackMinX, 1.0f);

                f32 minThreshold = std::numeric_limits<f32>::max();
                f32 maxThreshold = std::numeric_limits<f32>::lowest();
                bool hasPoints = !tree.points1D.empty();

                for (const Scene::AnimatorBlendTree1DPoint& point : tree.points1D)
                {
                    minThreshold = std::min(minThreshold, point.threshold);
                    maxThreshold = std::max(maxThreshold, point.threshold);
                }

                if (!hasPoints)
                {
                    minThreshold = hasRuntimeX ? runtimeX - 1.0f : -1.0f;
                    maxThreshold = hasRuntimeX ? runtimeX + 1.0f : 1.0f;
                }

                if (hasRuntimeX)
                {
                    minThreshold = std::min(minThreshold, runtimeX);
                    maxThreshold = std::max(maxThreshold, runtimeX);
                }

                if ((maxThreshold - minThreshold) < 0.2f)
                {
                    minThreshold -= 1.0f;
                    maxThreshold += 1.0f;
                }

                const f32 paddingRange = (maxThreshold - minThreshold) * 0.10f;
                minThreshold -= paddingRange;
                maxThreshold += paddingRange;

                drawList->AddLine(ImVec2(trackMinX, centerY),
                                  ImVec2(trackMaxX, centerY),
                                  IM_COL32(175, 175, 180, 230),
                                  2.0f);

                if (hasRuntimeX)
                {
                    const f32 runtimeNorm = NormalizeValue(runtimeX, minThreshold, maxThreshold);
                    const f32 runtimeXPos = trackMinX + runtimeNorm * trackWidth;
                    drawList->AddLine(ImVec2(runtimeXPos, centerY - 34.0f),
                                      ImVec2(runtimeXPos, centerY + 22.0f),
                                      IM_COL32(120, 220, 155, 240),
                                      2.0f);
                    drawList->AddText(ImVec2(runtimeXPos + 4.0f, centerY - 32.0f),
                                      IM_COL32(180, 235, 190, 245),
                                      "Runtime");
                }

                for (i32 i = 0; i < static_cast<i32>(tree.points1D.size()); ++i)
                {
                    Scene::AnimatorBlendTree1DPoint& point = tree.points1D[static_cast<usize>(i)];
                    const f32 normalized = NormalizeValue(point.threshold, minThreshold, maxThreshold);
                    const f32 x = trackMinX + normalized * trackWidth;

                    drawList->AddCircleFilled(ImVec2(x, centerY), 6.0f, IM_COL32(120, 182, 255, 245));
                    drawList->AddCircle(ImVec2(x, centerY), 8.0f, IM_COL32(220, 220, 225, 245), 0, 1.0f);

                    char thresholdLabel[64]{};
                    std::snprintf(thresholdLabel, sizeof(thresholdLabel), "%.2f", point.threshold);
                    drawList->AddText(ImVec2(x - 14.0f, centerY + 12.0f), IM_COL32(220, 220, 225, 220), thresholdLabel);

                    ImGui::PushID(i);
                    ImGui::SetCursorScreenPos(ImVec2(x - 9.0f, centerY - 9.0f));
                    static_cast<void>(ImGui::InvisibleButton("Blend1DPointHandle", ImVec2(18.0f, 18.0f)));
                    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f))
                    {
                        const f32 draggedNorm = std::clamp((ImGui::GetIO().MousePos.x - trackMinX) / trackWidth, 0.0f, 1.0f);
                        point.threshold = minThreshold + draggedNorm * (maxThreshold - minThreshold);
                    }
                    if (ImGui::IsItemHovered())
                    {
                        char pointLabel[256] = {};
                        BuildMotionLabel(
                            *animator,
                            assetDatabase,
                            point.animationAssetId,
                            point.clipIndex,
                            pointLabel,
                            sizeof(pointLabel));
                        ImGui::BeginTooltip();
                        ImGui::Text("Threshold: %.3f", point.threshold);
                        ImGui::Text("Clip: %s", pointLabel);
                        ImGui::EndTooltip();
                    }
                    ImGui::PopID();
                }

                if (tree.points1D.empty())
                {
                    drawList->AddText(ImVec2(canvasOrigin.x + 12.0f, canvasOrigin.y + 12.0f),
                                      IM_COL32(200, 200, 205, 210),
                                      "Add 1D points to visualize and drag blend thresholds.");
                }

                drawList->PopClipRect();
            }
            ImGui::EndChild();

            break;
        }
        case Scene::AnimatorBlendTreeType::Blend2D:
        {
            if (BeginPropertyGrid("Blend2DProps"))
            {
                DrawPropertyRowLabel("Blend Parameter X");
                static_cast<void>(DrawParameterCombo("##ParamX", *animator, tree.parameterX));
                DrawPropertyRowLabel("Blend Parameter Y");
                static_cast<void>(DrawParameterCombo("##ParamY", *animator, tree.parameterY));
                EndPropertyGrid();
            }

            i32 pointToRemove = -1;
            for (i32 i = 0; i < static_cast<i32>(tree.points2D.size()); ++i)
            {
                Scene::AnimatorBlendTree2DPoint& point = tree.points2D[static_cast<usize>(i)];
                ImGui::PushID(i);
                ImGui::Separator();
                char pointLabel[32]{};
                std::snprintf(pointLabel, sizeof(pointLabel), "Point %d", i);
                ImGui::TextUnformatted(pointLabel);
                if (BeginPropertyGrid("PointGrid2D"))
                {
                    DrawPropertyDragFloat2("Position", &point.position.x, 0.01f, -1000.0f, 1000.0f, "%.3f");
                    EndPropertyGrid();
                }
                static_cast<void>(DrawMotionSelector(
                    *animator,
                    assetDatabase,
                    "PickPoint2DAnimationAsset",
                    point.animationAssetId,
                    point.clipIndex));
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

            f32 runtimeX = 0.0f;
            f32 runtimeY = 0.0f;
            const bool hasRuntimeX = TryGetNumericParameterValue(*animator, tree.parameterX, runtimeX);
            const bool hasRuntimeY = TryGetNumericParameterValue(*animator, tree.parameterY, runtimeY);

            ImGui::SeparatorText("2D Blend Space");
            if (!tree.parameterX.empty() && !tree.parameterY.empty())
            {
                if (hasRuntimeX && hasRuntimeY)
                {
                    ImGui::Text("Runtime (%s, %s) = (%.3f, %.3f)",
                                tree.parameterX.c_str(),
                                tree.parameterY.c_str(),
                                runtimeX,
                                runtimeY);
                }
                else
                {
                    ImGui::TextDisabled("Runtime indicator unavailable: one or both parameters are missing.");
                }
            }

            if (ImGui::BeginChild("Blend2DCanvas", ImVec2(0.0f, 250.0f), true, ImGuiWindowFlags_NoScrollbar))
            {
                const ImVec2 canvasOrigin = ImGui::GetCursorScreenPos();
                const ImVec2 canvasSize = ImGui::GetContentRegionAvail();
                const ImVec2 canvasMax = ImVec2(canvasOrigin.x + canvasSize.x, canvasOrigin.y + canvasSize.y);
                ImDrawList* drawList = ImGui::GetWindowDrawList();
                drawList->PushClipRect(canvasOrigin, canvasMax, true);

                ImGui::InvisibleButton("Blend2DCanvasSurface", canvasSize);

                const f32 padX = 24.0f;
                const f32 padY = 20.0f;
                const ImVec2 viewMin = ImVec2(canvasOrigin.x + padX, canvasOrigin.y + padY);
                const ImVec2 viewMax = ImVec2(canvasMax.x - padX, canvasMax.y - padY);
                const f32 viewWidth = std::max(viewMax.x - viewMin.x, 1.0f);
                const f32 viewHeight = std::max(viewMax.y - viewMin.y, 1.0f);

                drawList->AddRectFilled(viewMin, viewMax, IM_COL32(26, 29, 35, 245), 4.0f);
                drawList->AddRect(viewMin, viewMax, IM_COL32(95, 95, 105, 255), 4.0f, 0, 1.0f);

                for (i32 step = 1; step < 5; ++step)
                {
                    const f32 t = static_cast<f32>(step) / 5.0f;
                    const f32 x = viewMin.x + t * viewWidth;
                    const f32 y = viewMin.y + t * viewHeight;
                    drawList->AddLine(ImVec2(x, viewMin.y), ImVec2(x, viewMax.y), IM_COL32(70, 70, 76, 120), 1.0f);
                    drawList->AddLine(ImVec2(viewMin.x, y), ImVec2(viewMax.x, y), IM_COL32(70, 70, 76, 120), 1.0f);
                }

                const Blend2DBounds bounds = ComputeBlend2DBounds(tree, hasRuntimeX, runtimeX, hasRuntimeY, runtimeY);

                auto pointToScreen = [&bounds, viewMin, viewWidth, viewHeight](const Vec2& point) -> ImVec2
                {
                    const f32 nx = NormalizeValue(point.x, bounds.minX, bounds.maxX);
                    const f32 ny = NormalizeValue(point.y, bounds.minY, bounds.maxY);
                    return ImVec2(
                        viewMin.x + nx * viewWidth,
                        viewMin.y + (1.0f - ny) * viewHeight);
                };

                auto screenToPoint = [&bounds, viewMin, viewWidth, viewHeight](const ImVec2& screen) -> Vec2
                {
                    const f32 nx = std::clamp((screen.x - viewMin.x) / viewWidth, 0.0f, 1.0f);
                    const f32 ny = std::clamp((screen.y - viewMin.y) / viewHeight, 0.0f, 1.0f);
                    return Vec2(
                        bounds.minX + nx * (bounds.maxX - bounds.minX),
                        bounds.maxY - ny * (bounds.maxY - bounds.minY));
                };

                if (hasRuntimeX && hasRuntimeY)
                {
                    const ImVec2 runtimePos = pointToScreen(Vec2(runtimeX, runtimeY));
                    drawList->AddLine(ImVec2(runtimePos.x - 10.0f, runtimePos.y),
                                      ImVec2(runtimePos.x + 10.0f, runtimePos.y),
                                      IM_COL32(120, 235, 165, 245),
                                      2.0f);
                    drawList->AddLine(ImVec2(runtimePos.x, runtimePos.y - 10.0f),
                                      ImVec2(runtimePos.x, runtimePos.y + 10.0f),
                                      IM_COL32(120, 235, 165, 245),
                                      2.0f);
                    drawList->AddText(ImVec2(runtimePos.x + 6.0f, runtimePos.y - 20.0f),
                                      IM_COL32(170, 240, 190, 245),
                                      "Runtime");
                }

                for (i32 i = 0; i < static_cast<i32>(tree.points2D.size()); ++i)
                {
                    Scene::AnimatorBlendTree2DPoint& point = tree.points2D[static_cast<usize>(i)];
                    const ImVec2 screenPos = pointToScreen(point.position);
                    char pointLabel[256] = {};
                    BuildMotionLabel(
                        *animator,
                        assetDatabase,
                        point.animationAssetId,
                        point.clipIndex,
                        pointLabel,
                        sizeof(pointLabel));

                    drawList->AddCircleFilled(screenPos, 6.0f, IM_COL32(130, 186, 255, 240));
                    drawList->AddCircle(screenPos, 8.0f, IM_COL32(225, 225, 230, 240), 0, 1.0f);
                    drawList->AddText(ImVec2(screenPos.x + 10.0f, screenPos.y - 9.0f),
                                      IM_COL32(225, 225, 230, 240),
                                      pointLabel);

                    ImGui::PushID(i);
                    ImGui::SetCursorScreenPos(ImVec2(screenPos.x - 10.0f, screenPos.y - 10.0f));
                    static_cast<void>(ImGui::InvisibleButton("Blend2DPointHandle", ImVec2(20.0f, 20.0f)));
                    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f))
                    {
                        point.position = screenToPoint(ImGui::GetIO().MousePos);
                    }
                    if (ImGui::IsItemHovered())
                    {
                        ImGui::BeginTooltip();
                        ImGui::Text("Position: (%.3f, %.3f)", point.position.x, point.position.y);
                        ImGui::Text("Clip: %s", pointLabel);
                        ImGui::EndTooltip();
                    }
                    ImGui::PopID();
                }

                if (tree.points2D.empty())
                {
                    drawList->AddText(ImVec2(canvasOrigin.x + 12.0f, canvasOrigin.y + 12.0f),
                                      IM_COL32(200, 200, 205, 210),
                                      "Add 2D points to build this blend space.");
                }

                drawList->PopClipRect();
            }
            ImGui::EndChild();

            break;
        }
        default:
            break;
    }

    if (editingGraphMotion)
    {
        stateEntry.blendTree = tree;
        if (graphPoseSourceGraphNode != nullptr)
        {
            graphPoseSourceGraphNode->type = Scene::PoseSourceNodeTypeName(tree.type);
            if (graphPoseSourceNode != nullptr && !graphPoseSourceNode->name.empty())
            {
                graphPoseSourceGraphNode->name = graphPoseSourceNode->name;
            }
        }
    }

    if (entity.IsValid())
    {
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
    }

}

} // namespace Genesis::Editor
