/// @file AnimatorSystem.cpp
/// @brief Animator state machine and blend tree evaluation.

#include <Genesis/Scene/AnimatorSystem.h>

#include <Genesis/Core/Log/Log.h>
#include <Genesis/ECS/CommandBuffer.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/Scene/SkeletalAnimationComponent.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <string_view>

namespace Genesis::Scene
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Core;
static constexpr i32 kOutputPoseStateIndex = -2;
static constexpr u32 kMaxNestedStateGraphDepth = 16u;

struct EvaluatedState
{
    const AnimationClip* clipA = nullptr;
    const AnimationClip* clipB = nullptr;
    f32                  alpha = 0.0f;
    bool                 manualBlend = false;
    f32                  manualBlendFadeDuration = 0.0f;
    f32                  speedMultiplier = 1.0f;
    bool                 loop = true;
};

struct TransitionCandidate
{
    const AnimatorCompiledTransition* transition = nullptr;
    i32                               toStateIndex = -1;
};

struct StateMachineRuntimeRefs
{
    i32& currentStateIndex;
    i32& sourceStateIndex;
    i32& targetStateIndex;
    f32& stateTime;
    f32& transitionTime;
    f32& transitionDuration;
    bool& transitioning;
    bool& initialized;
};

[[nodiscard]] static const AnimationClip* ResolveClipByIndex(const AnimatorComponent& animator, i32 clipIndex);
[[nodiscard]] static Asset::AssetID ResolveOutputPoseInputPin(const NodeGraph& graph);
[[nodiscard]] static i32 DominantClipIndex(i32 clipA, i32 clipB, f32 alpha);
[[nodiscard]] static i32 ResolveClipIndexByPointer(const AnimatorComponent& animator, const AnimationClip* clip);
[[nodiscard]] static bool EvaluateCondition(const AnimatorComponent& animator,
                                            const AnimatorCompiledCondition& condition);
static void ConsumeTriggerParameters(AnimatorComponent& animator,
                                     const AnimatorCompiledTransition& transition);
[[nodiscard]] static EvaluatedState EvaluateState(AnimatorComponent& animator,
                                                  const AnimatorCompiledStateMachine& compiledStateMachine,
                                                  i32 stateIndex,
                                                  f32 deltaTime,
                                                  u64 updateGeneration,
                                                  u32 recursionDepth);

[[nodiscard]] static i32 ClampStateIndex(i32 index, i32 count)
{
    if (count <= 0)
    {
        return -1;
    }
    return std::clamp(index, 0, count - 1);
}

[[nodiscard]] static bool HasStateOutputPoseLink(
    const AnimatorCompiledStateMachine& compiledStateMachine,
    i32 stateIndex)
{
    for (const AnimatorCompiledTransition& transition : compiledStateMachine.transitions)
    {
        if (transition.fromStateIndex == stateIndex
            && transition.toStateIndex == kOutputPoseStateIndex)
        {
            return true;
        }
    }

    return false;
}

[[nodiscard]] static const StateGraphNode* ResolveConnectedStateGraphNode(const AnimatorComponent& animator,
                                                                          const NodeGraph& graph)
{
    const Asset::AssetID outputPoseInputPin = ResolveOutputPoseInputPin(graph);
    if (!outputPoseInputPin.IsValid())
    {
        return nullptr;
    }

    for (const GraphLink& link : graph.links)
    {
        if (link.inputPinId != outputPoseInputPin)
        {
            continue;
        }

        for (const GraphNode& graphNode : graph.nodes)
        {
            for (const GraphPin& outputPin : graphNode.outputs)
            {
                if (outputPin.id == link.outputPinId)
                {
                    return animator.graphAsset.FindStateGraphNode(graphNode.id);
                }
            }
        }
    }

    return nullptr;
}

[[nodiscard]] static const StateGraphNode* ResolveConnectedRootStateGraphNode(const AnimatorComponent& animator)
{
    const NodeGraph* rootGraph = animator.graphAsset.graphAsset.GetRootGraph();
    if (rootGraph == nullptr)
    {
        return nullptr;
    }

    return ResolveConnectedStateGraphNode(animator, *rootGraph);
}

[[nodiscard]] static Asset::AssetID ResolveOutputPoseInputPin(const NodeGraph& graph)
{
    for (const GraphNode& node : graph.nodes)
    {
        if (node.type == OutputPoseNode::kTypeName && !node.inputs.empty())
        {
            return node.inputs[0].id;
        }
    }

    return Asset::AssetID::Invalid();
}

[[nodiscard]] static const PoseSourceNode* ResolveConnectedPoseSourceNode(const AnimatorComponent& animator,
                                                                          const NodeGraph& graph)
{
    const Asset::AssetID outputPoseInputPin = ResolveOutputPoseInputPin(graph);
    if (!outputPoseInputPin.IsValid())
    {
        return nullptr;
    }

    for (const GraphLink& link : graph.links)
    {
        if (link.inputPinId != outputPoseInputPin)
        {
            continue;
        }

        for (const GraphNode& graphNode : graph.nodes)
        {
            for (const GraphPin& outputPin : graphNode.outputs)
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

[[nodiscard]] static const PoseSourceNode* ResolveConnectedRootPoseSourceNode(const AnimatorComponent& animator)
{
    const NodeGraph* rootGraph = animator.graphAsset.graphAsset.GetRootGraph();
    if (rootGraph == nullptr)
    {
        return nullptr;
    }

    return ResolveConnectedPoseSourceNode(animator, *rootGraph);
}

[[nodiscard]] static const AnimatorStateMachine* ResolveRootStateMachine(const AnimatorComponent& animator)
{
    if (const StateGraphNode* node = ResolveConnectedRootStateGraphNode(animator))
    {
        return &node->stateMachine;
    }

    if (ResolveConnectedRootPoseSourceNode(animator) != nullptr)
    {
        return nullptr;
    }

    if (const StateMachineNode* node = animator.graph.GetRootStateMachineNode())
    {
        return &node->stateMachine;
    }

    if (animator.graph.GetRootClipNode() != nullptr)
    {
        return nullptr;
    }

    return &animator.stateMachine;
}

[[nodiscard]] static const ClipNode* ResolveRootClipNode(const AnimatorComponent& animator)
{
    return animator.graph.GetRootClipNode();
}

[[nodiscard]] static u64 HashBytesFNV1a(const u8* bytes, usize byteCount)
{
    constexpr u64 kOffset = 14695981039346656037ull;
    constexpr u64 kPrime = 1099511628211ull;

    u64 hash = kOffset;
    for (usize i = 0; i < byteCount; ++i)
    {
        hash ^= static_cast<u64>(bytes[i]);
        hash *= kPrime;
    }

    return hash;
}

[[nodiscard]] static u64 HashStringFNV1a(std::string_view value)
{
    return HashBytesFNV1a(
        reinterpret_cast<const u8*>(value.data()),
        value.size());
}

[[nodiscard]] static u64 HashCombine(u64 seed, u64 value)
{
    return seed ^ (value + 0x9e3779b97f4a7c15ull + (seed << 6u) + (seed >> 2u));
}

[[nodiscard]] static u64 HashFloatBits(f32 value)
{
    u32 bits = 0u;
    std::memcpy(&bits, &value, sizeof(bits));
    return static_cast<u64>(bits);
}

[[nodiscard]] static u64 ComputeParameterLayoutHash(const AnimatorComponent& animator)
{
    u64 hash = HashCombine(0x6a09e667f3bcc909ull, static_cast<u64>(animator.parameters.size()));

    for (const AnimatorParameter& parameter : animator.parameters)
    {
        hash = HashCombine(hash, HashStringFNV1a(parameter.name));
        hash = HashCombine(hash, static_cast<u64>(parameter.type));
    }

    return hash;
}

[[nodiscard]] static u64 ComputeClipLibrarySignature(const AnimatorComponent& animator)
{
    u64 hash = HashCombine(0x1f83d9abfb41bd6bull, static_cast<u64>(animator.clipLibrary.size()));
    for (const AnimationClip* clip : animator.clipLibrary)
    {
        if (clip == nullptr)
        {
            hash = HashCombine(hash, 0ull);
            continue;
        }

        hash = HashCombine(hash, clip->assetId.high);
        hash = HashCombine(hash, clip->assetId.low);
        hash = HashCombine(hash, clip->skeletonAssetId.high);
        hash = HashCombine(hash, clip->skeletonAssetId.low);
        hash = HashCombine(hash, HashStringFNV1a(clip->name));
    }

    return hash;
}

[[nodiscard]] static i32 ResolveClipIndexByAssetReference(const AnimatorComponent& animator,
                                                          Asset::AssetID animationAssetId,
                                                          i32 assetLocalClipIndex)
{
    if (!animationAssetId.IsValid())
    {
        return assetLocalClipIndex;
    }

    const i32 targetOrdinal = std::max(assetLocalClipIndex, 0);
    i32       currentOrdinal = 0;
    for (usize i = 0; i < animator.clipLibrary.size(); ++i)
    {
        const AnimationClip* clip = animator.clipLibrary[i];
        if (clip == nullptr || clip->assetId != animationAssetId)
        {
            continue;
        }

        if (currentOrdinal == targetOrdinal)
        {
            return static_cast<i32>(i);
        }

        ++currentOrdinal;
    }

    return -1;
}

[[nodiscard]] static u64 ComputeAnimatorGraphLayoutHash(const AnimatorComponent& animator)
{
    const AnimatorStateMachine* rootStateMachine = ResolveRootStateMachine(animator);

    u64 hash = HashCombine(0x510e527fade682d1ull, ComputeParameterLayoutHash(animator));
    hash = HashCombine(hash, ComputeClipLibrarySignature(animator));
    hash = HashCombine(hash, animator.controllerAssetId.high);
    hash = HashCombine(hash, animator.controllerAssetId.low);
    hash = HashCombine(hash, animator.graphAsset.graphAsset.rootGraphId.high);
    hash = HashCombine(hash, animator.graphAsset.graphAsset.rootGraphId.low);
    hash = HashCombine(hash, static_cast<u64>(animator.graphAsset.graphAsset.graphs.size()));
    for (const NodeGraph& graph : animator.graphAsset.graphAsset.graphs)
    {
        hash = HashCombine(hash, graph.id.high);
        hash = HashCombine(hash, graph.id.low);
        hash = HashCombine(hash, static_cast<u64>(graph.nodes.size()));
        hash = HashCombine(hash, static_cast<u64>(graph.links.size()));
    }
    hash = HashCombine(hash, static_cast<u64>(animator.graph.rootClipNodeIndex));
    hash = HashCombine(hash, static_cast<u64>(animator.graph.rootStateMachineNodeIndex));

    if (const ClipNode* rootClipNode = ResolveRootClipNode(animator))
    {
        hash = HashCombine(hash, static_cast<u64>(rootClipNode->clipIndex));
        hash = HashCombine(hash, HashFloatBits(rootClipNode->playbackSpeed));
        hash = HashCombine(hash, rootClipNode->loop ? 1ull : 0ull);
    }

    if (rootStateMachine != nullptr)
    {
        auto hashBlendTree = [](u64 currentHash, const AnimatorBlendTree& tree)
        {
            currentHash = HashCombine(currentHash, static_cast<u64>(tree.type));
            currentHash = HashCombine(currentHash, tree.clipAssetId.high);
            currentHash = HashCombine(currentHash, tree.clipAssetId.low);
            currentHash = HashCombine(currentHash, static_cast<u64>(tree.clipIndex));
            currentHash = HashCombine(currentHash, HashStringFNV1a(tree.parameterX));
            currentHash = HashCombine(currentHash, HashStringFNV1a(tree.parameterY));

            currentHash = HashCombine(currentHash, static_cast<u64>(tree.points1D.size()));
            for (const AnimatorBlendTree1DPoint& point : tree.points1D)
            {
                currentHash = HashCombine(currentHash, HashFloatBits(point.threshold));
                currentHash = HashCombine(currentHash, point.animationAssetId.high);
                currentHash = HashCombine(currentHash, point.animationAssetId.low);
                currentHash = HashCombine(currentHash, static_cast<u64>(point.clipIndex));
            }

            currentHash = HashCombine(currentHash, static_cast<u64>(tree.points2D.size()));
            for (const AnimatorBlendTree2DPoint& point : tree.points2D)
            {
                currentHash = HashCombine(currentHash, HashFloatBits(point.position.x));
                currentHash = HashCombine(currentHash, HashFloatBits(point.position.y));
                currentHash = HashCombine(currentHash, point.animationAssetId.high);
                currentHash = HashCombine(currentHash, point.animationAssetId.low);
                currentHash = HashCombine(currentHash, static_cast<u64>(point.clipIndex));
            }

            return currentHash;
        };

        auto hashStateMachine = [&hashBlendTree](u64 currentHash, const AnimatorStateMachine& stateMachine)
        {
            currentHash = HashCombine(currentHash, static_cast<u64>(stateMachine.defaultStateIndex));
            currentHash = HashCombine(currentHash, static_cast<u64>(stateMachine.states.size()));
            for (const AnimatorState& state : stateMachine.states)
            {
                currentHash = HashCombine(currentHash, state.motionGraphId.high);
                currentHash = HashCombine(currentHash, state.motionGraphId.low);
                currentHash = HashCombine(currentHash, HashFloatBits(state.speedMultiplier));
                currentHash = HashCombine(currentHash, state.loop ? 1ull : 0ull);
                currentHash = hashBlendTree(currentHash, state.blendTree);
            }

            currentHash = HashCombine(currentHash, static_cast<u64>(stateMachine.transitions.size()));
            for (const AnimatorTransition& transition : stateMachine.transitions)
            {
                currentHash = HashCombine(currentHash, static_cast<u64>(transition.fromStateIndex));
                currentHash = HashCombine(currentHash, static_cast<u64>(transition.toStateIndex));
                currentHash = HashCombine(currentHash, HashFloatBits(transition.duration));
                currentHash = HashCombine(currentHash, transition.hasExitTime ? 1ull : 0ull);
                currentHash = HashCombine(currentHash, HashFloatBits(transition.exitTime));
                currentHash = HashCombine(currentHash, transition.canInterrupt ? 1ull : 0ull);

                currentHash = HashCombine(currentHash, static_cast<u64>(transition.conditions.size()));
                for (const AnimatorCondition& condition : transition.conditions)
                {
                    currentHash = HashCombine(currentHash, HashStringFNV1a(condition.parameter));
                    currentHash = HashCombine(currentHash, static_cast<u64>(condition.op));
                    currentHash = HashCombine(currentHash, HashFloatBits(condition.floatValue));
                    currentHash = HashCombine(currentHash, static_cast<u64>(condition.intValue));
                    currentHash = HashCombine(currentHash, condition.boolValue ? 1ull : 0ull);
                }
            }

            return currentHash;
        };

        hash = hashStateMachine(hash, *rootStateMachine);
    }

    hash = HashCombine(hash, static_cast<u64>(animator.graphAsset.stateGraphNodes.size()));
    for (const StateGraphNode& node : animator.graphAsset.stateGraphNodes)
    {
        hash = HashCombine(hash, node.nodeId.high);
        hash = HashCombine(hash, node.nodeId.low);
        hash = HashCombine(hash, node.subGraphId.high);
        hash = HashCombine(hash, node.subGraphId.low);
        hash = HashCombine(hash, HashStringFNV1a(node.name));

        u64 stateMachineHash = HashCombine(0x9b05688c2b3e6c1full, static_cast<u64>(node.stateMachine.defaultStateIndex));
        stateMachineHash = HashCombine(stateMachineHash, static_cast<u64>(node.stateMachine.states.size()));
        for (const AnimatorState& state : node.stateMachine.states)
        {
            stateMachineHash = HashCombine(stateMachineHash, state.motionGraphId.high);
            stateMachineHash = HashCombine(stateMachineHash, state.motionGraphId.low);
            stateMachineHash = HashCombine(stateMachineHash, HashFloatBits(state.speedMultiplier));
            stateMachineHash = HashCombine(stateMachineHash, state.loop ? 1ull : 0ull);

            const AnimatorBlendTree& tree = state.blendTree;
            stateMachineHash = HashCombine(stateMachineHash, static_cast<u64>(tree.type));
            stateMachineHash = HashCombine(stateMachineHash, tree.clipAssetId.high);
            stateMachineHash = HashCombine(stateMachineHash, tree.clipAssetId.low);
            stateMachineHash = HashCombine(stateMachineHash, static_cast<u64>(tree.clipIndex));
            stateMachineHash = HashCombine(stateMachineHash, HashStringFNV1a(tree.parameterX));
            stateMachineHash = HashCombine(stateMachineHash, HashStringFNV1a(tree.parameterY));
            stateMachineHash = HashCombine(stateMachineHash, static_cast<u64>(tree.points1D.size()));
            for (const AnimatorBlendTree1DPoint& point : tree.points1D)
            {
                stateMachineHash = HashCombine(stateMachineHash, HashFloatBits(point.threshold));
                stateMachineHash = HashCombine(stateMachineHash, point.animationAssetId.high);
                stateMachineHash = HashCombine(stateMachineHash, point.animationAssetId.low);
                stateMachineHash = HashCombine(stateMachineHash, static_cast<u64>(point.clipIndex));
            }

            stateMachineHash = HashCombine(stateMachineHash, static_cast<u64>(tree.points2D.size()));
            for (const AnimatorBlendTree2DPoint& point : tree.points2D)
            {
                stateMachineHash = HashCombine(stateMachineHash, HashFloatBits(point.position.x));
                stateMachineHash = HashCombine(stateMachineHash, HashFloatBits(point.position.y));
                stateMachineHash = HashCombine(stateMachineHash, point.animationAssetId.high);
                stateMachineHash = HashCombine(stateMachineHash, point.animationAssetId.low);
                stateMachineHash = HashCombine(stateMachineHash, static_cast<u64>(point.clipIndex));
            }
        }

        stateMachineHash = HashCombine(stateMachineHash, static_cast<u64>(node.stateMachine.transitions.size()));
        for (const AnimatorTransition& transition : node.stateMachine.transitions)
        {
            stateMachineHash = HashCombine(stateMachineHash, static_cast<u64>(transition.fromStateIndex));
            stateMachineHash = HashCombine(stateMachineHash, static_cast<u64>(transition.toStateIndex));
            stateMachineHash = HashCombine(stateMachineHash, HashFloatBits(transition.duration));
            stateMachineHash = HashCombine(stateMachineHash, transition.hasExitTime ? 1ull : 0ull);
            stateMachineHash = HashCombine(stateMachineHash, HashFloatBits(transition.exitTime));
            stateMachineHash = HashCombine(stateMachineHash, transition.canInterrupt ? 1ull : 0ull);
            stateMachineHash = HashCombine(stateMachineHash, static_cast<u64>(transition.conditions.size()));
            for (const AnimatorCondition& condition : transition.conditions)
            {
                stateMachineHash = HashCombine(stateMachineHash, HashStringFNV1a(condition.parameter));
                stateMachineHash = HashCombine(stateMachineHash, static_cast<u64>(condition.op));
                stateMachineHash = HashCombine(stateMachineHash, HashFloatBits(condition.floatValue));
                stateMachineHash = HashCombine(stateMachineHash, static_cast<u64>(condition.intValue));
                stateMachineHash = HashCombine(stateMachineHash, condition.boolValue ? 1ull : 0ull);
            }
        }

        hash = HashCombine(hash, stateMachineHash);
    }

    hash = HashCombine(hash, static_cast<u64>(animator.layers.size()));
    for (const AnimatorLayer& layer : animator.layers)
    {
        hash = HashCombine(hash, HashStringFNV1a(layer.name));
        hash = HashCombine(hash, static_cast<u64>(layer.clipIndex));
        hash = HashCombine(hash, HashFloatBits(layer.weight));
        hash = HashCombine(hash, layer.additive ? 1ull : 0ull);
        hash = HashCombine(hash, layer.enabled ? 1ull : 0ull);
        hash = HashCombine(hash, static_cast<u64>(layer.boneMaskBoneIndices.size()));
        for (i32 boneIndex : layer.boneMaskBoneIndices)
        {
            hash = HashCombine(hash, static_cast<u64>(boneIndex));
        }
    }

    hash = HashCombine(hash, static_cast<u64>(animator.graphAsset.poseSourceNodes.size()));
    for (const PoseSourceNode& node : animator.graphAsset.poseSourceNodes)
    {
        hash = HashCombine(hash, node.nodeId.high);
        hash = HashCombine(hash, node.nodeId.low);
        hash = HashCombine(hash, static_cast<u64>(node.blendTree.type));
        hash = HashCombine(hash, static_cast<u64>(node.blendTree.clipIndex));
        hash = HashCombine(hash, node.blendTree.clipAssetId.high);
        hash = HashCombine(hash, node.blendTree.clipAssetId.low);
        hash = HashCombine(hash, HashStringFNV1a(node.blendTree.parameterX));
        hash = HashCombine(hash, HashStringFNV1a(node.blendTree.parameterY));
        hash = HashCombine(hash, static_cast<u64>(node.blendTree.points1D.size()));
        hash = HashCombine(hash, static_cast<u64>(node.blendTree.points2D.size()));
    }

    return hash;
}

static void EnsureParameterLookupCache(const AnimatorComponent& animator)
{
    const u64 layoutHash = ComputeParameterLayoutHash(animator);
    if (animator.parameterLookupLayoutHash == layoutHash
        && animator.parameterLookup.size() == animator.parameters.size())
    {
        return;
    }

    animator.parameterLookup.clear();
    animator.parameterLookup.reserve(animator.parameters.size());

    for (i32 i = 0; i < static_cast<i32>(animator.parameters.size()); ++i)
    {
        const AnimatorParameter& parameter = animator.parameters[static_cast<usize>(i)];

        AnimatorParameterLookupEntry entry{};
        entry.nameHash = HashStringFNV1a(parameter.name);
        entry.parameterIndex = i;
        animator.parameterLookup.push_back(entry);
    }

    std::sort(
        animator.parameterLookup.begin(),
        animator.parameterLookup.end(),
        [](const AnimatorParameterLookupEntry& a, const AnimatorParameterLookupEntry& b)
        {
            if (a.nameHash != b.nameHash)
            {
                return a.nameHash < b.nameHash;
            }
            return a.parameterIndex < b.parameterIndex;
        });

    animator.parameterLookupLayoutHash = layoutHash;
}

[[nodiscard]] static i32 ResolveParameterIndex(const AnimatorComponent& animator, const std::string& name)
{
    if (animator.parameters.empty())
    {
        return -1;
    }

    EnsureParameterLookupCache(animator);
    if (animator.parameterLookup.empty())
    {
        return -1;
    }

    const u64 nameHash = HashStringFNV1a(name);
    const auto lower = std::lower_bound(
        animator.parameterLookup.begin(),
        animator.parameterLookup.end(),
        nameHash,
        [](const AnimatorParameterLookupEntry& entry, u64 hash)
        {
            return entry.nameHash < hash;
        });

    for (auto it = lower; it != animator.parameterLookup.end() && it->nameHash == nameHash; ++it)
    {
        const i32 index = it->parameterIndex;
        if (index < 0 || static_cast<usize>(index) >= animator.parameters.size())
        {
            continue;
        }

        if (animator.parameters[static_cast<usize>(index)].name == name)
        {
            return index;
        }
    }

    return -1;
}

static void BuildCompiledBlendTree2DCache(AnimatorCompiledBlendTree& tree)
{
    tree.pointToUniqueClip2D.clear();
    tree.uniqueClipIndices2D.clear();
    tree.uniqueClipWeights2DScratch.clear();

    tree.pointToUniqueClip2D.reserve(tree.points2D.size());
    tree.uniqueClipIndices2D.reserve(tree.points2D.size());

    for (const AnimatorBlendTree2DPoint& point : tree.points2D)
    {
        i32 slot = -1;
        if (point.clipIndex >= 0)
        {
            for (i32 i = 0; i < static_cast<i32>(tree.uniqueClipIndices2D.size()); ++i)
            {
                if (tree.uniqueClipIndices2D[static_cast<usize>(i)] == point.clipIndex)
                {
                    slot = i;
                    break;
                }
            }

            if (slot < 0)
            {
                slot = static_cast<i32>(tree.uniqueClipIndices2D.size());
                tree.uniqueClipIndices2D.push_back(point.clipIndex);
            }
        }

        tree.pointToUniqueClip2D.push_back(slot);
    }

    if (!tree.uniqueClipIndices2D.empty())
    {
        tree.uniqueClipWeights2DScratch.resize(tree.uniqueClipIndices2D.size(), 0.0f);
    }
}

static void ResetCompiledStateMachine(AnimatorCompiledStateMachine& compiledStateMachine)
{
    compiledStateMachine.states.clear();
    compiledStateMachine.transitions.clear();
    compiledStateMachine.defaultStateIndex = 0;
}

static void ResetStateMachineRuntime(StateMachineRuntimeRefs runtime)
{
    runtime.currentStateIndex = -1;
    runtime.sourceStateIndex = -1;
    runtime.targetStateIndex = -1;
    runtime.stateTime = 0.0f;
    runtime.transitionTime = 0.0f;
    runtime.transitionDuration = 0.0f;
    runtime.transitioning = false;
    runtime.initialized = false;
}

[[nodiscard]] static StateMachineRuntimeRefs BindStateMachineRuntime(AnimatorStateGraphRuntimeInstance& runtimeInstance)
{
    return StateMachineRuntimeRefs{
        runtimeInstance.currentStateIndex,
        runtimeInstance.sourceStateIndex,
        runtimeInstance.targetStateIndex,
        runtimeInstance.stateTime,
        runtimeInstance.transitionTime,
        runtimeInstance.transitionDuration,
        runtimeInstance.transitioning,
        runtimeInstance.initialized};
}

static void BuildCompiledStateMachine(const AnimatorComponent& animator,
                                      const AnimatorStateMachine& stateMachine,
                                      AnimatorCompiledStateMachine& compiled)
{
    EnsureParameterLookupCache(animator);

    ResetCompiledStateMachine(compiled);
    compiled.defaultStateIndex = stateMachine.defaultStateIndex;
    compiled.states.reserve(stateMachine.states.size());
    compiled.transitions.reserve(stateMachine.transitions.size());

    for (const AnimatorState& state : stateMachine.states)
    {
        AnimatorCompiledState compiledState{};
        compiledState.motionGraphId = state.motionGraphId;
        compiledState.speedMultiplier = std::max(state.speedMultiplier, 0.0f);
        compiledState.loop = state.loop;

        const AnimatorBlendTree& tree = state.blendTree;
        compiledState.blendTree.type = tree.type;
        compiledState.blendTree.clipIndex = ResolveClipIndexByAssetReference(
            animator,
            tree.clipAssetId,
            tree.clipIndex);
        compiledState.blendTree.parameterXIndex = ResolveParameterIndex(animator, tree.parameterX);
        compiledState.blendTree.parameterYIndex = ResolveParameterIndex(animator, tree.parameterY);
        compiledState.blendTree.blendFadeDuration = std::max(tree.blendFadeDuration, 0.0f);
        compiledState.blendTree.points1D = tree.points1D;
        compiledState.blendTree.points2D = tree.points2D;
        for (AnimatorBlendTree1DPoint& point : compiledState.blendTree.points1D)
        {
            point.clipIndex = ResolveClipIndexByAssetReference(
                animator,
                point.animationAssetId,
                point.clipIndex);
        }
        for (AnimatorBlendTree2DPoint& point : compiledState.blendTree.points2D)
        {
            point.clipIndex = ResolveClipIndexByAssetReference(
                animator,
                point.animationAssetId,
                point.clipIndex);
        }
        BuildCompiledBlendTree2DCache(compiledState.blendTree);

        compiled.states.push_back(static_cast<AnimatorCompiledState&&>(compiledState));
    }

    for (const AnimatorTransition& transition : stateMachine.transitions)
    {
        AnimatorCompiledTransition compiledTransition{};
        compiledTransition.fromStateIndex = transition.fromStateIndex;
        compiledTransition.toStateIndex = transition.toStateIndex;
        compiledTransition.duration = std::max(transition.duration, 0.0f);
        compiledTransition.hasExitTime = transition.hasExitTime;
        compiledTransition.exitTime = std::clamp(transition.exitTime, 0.0f, 1.0f);
        compiledTransition.canInterrupt = transition.canInterrupt;
        compiledTransition.conditions.reserve(transition.conditions.size());

        for (const AnimatorCondition& condition : transition.conditions)
        {
            AnimatorCompiledCondition compiledCondition{};
            compiledCondition.parameterIndex = ResolveParameterIndex(animator, condition.parameter);
            compiledCondition.op = condition.op;
            compiledCondition.floatValue = condition.floatValue;
            compiledCondition.intValue = condition.intValue;
            compiledCondition.boolValue = condition.boolValue;
            compiledTransition.conditions.push_back(static_cast<AnimatorCompiledCondition&&>(compiledCondition));
        }

        compiled.transitions.push_back(static_cast<AnimatorCompiledTransition&&>(compiledTransition));
    }

    if (compiled.states.empty())
    {
        compiled.defaultStateIndex = 0;
    }
    else
    {
        compiled.defaultStateIndex = std::clamp(
            compiled.defaultStateIndex,
            0,
            static_cast<i32>(compiled.states.size()) - 1);
    }
}

static void BuildCompiledLayers(const AnimatorComponent& animator,
                                std::vector<AnimatorCompiledLayer>& compiledLayers)
{
    compiledLayers.clear();
    compiledLayers.reserve(animator.layers.size());

    for (const AnimatorLayer& layer : animator.layers)
    {
        AnimatorCompiledLayer compiledLayer{};
        compiledLayer.enabled = layer.enabled;
        compiledLayer.additive = layer.additive;
        compiledLayer.weight = std::clamp(layer.weight, 0.0f, 1.0f);
        compiledLayer.clipIndex = layer.enabled ? layer.clipIndex : -1;

        for (i32 boneIndex : layer.boneMaskBoneIndices)
        {
            if (boneIndex >= 0)
            {
                compiledLayer.boneMaskBoneIndices.push_back(boneIndex);
            }
        }

        std::sort(compiledLayer.boneMaskBoneIndices.begin(), compiledLayer.boneMaskBoneIndices.end());
        compiledLayer.boneMaskBoneIndices.erase(
            std::unique(compiledLayer.boneMaskBoneIndices.begin(), compiledLayer.boneMaskBoneIndices.end()),
            compiledLayer.boneMaskBoneIndices.end());

        compiledLayers.push_back(static_cast<AnimatorCompiledLayer&&>(compiledLayer));
    }
}

static void EnsureCompiledStateMachine(const AnimatorComponent& animator)
{
    const AnimatorStateMachine* rootStateMachine = ResolveRootStateMachine(animator);
    if (rootStateMachine == nullptr)
    {
        ResetCompiledStateMachine(animator.compiledStateMachine);
        animator.compiledLayers.clear();
        animator.compiledStateMachineLayoutHash = ComputeAnimatorGraphLayoutHash(animator);
        return;
    }

    const u64 layoutHash = ComputeAnimatorGraphLayoutHash(animator);
    if (animator.compiledStateMachineLayoutHash == layoutHash
        && animator.compiledStateMachine.states.size() == rootStateMachine->states.size()
        && animator.compiledStateMachine.transitions.size() == rootStateMachine->transitions.size()
        && animator.compiledLayers.size() == animator.layers.size())
    {
        return;
    }

    BuildCompiledStateMachine(animator, *rootStateMachine, animator.compiledStateMachine);
    BuildCompiledLayers(animator, animator.compiledLayers);
    animator.compiledStateMachineLayoutHash = layoutHash;
}

[[nodiscard]] static f32 ResolveNumericParameterByName(const AnimatorComponent& animator,
                                                       std::string_view parameterName)
{
    if (parameterName.empty())
    {
        return 0.0f;
    }

    for (const AnimatorParameter& parameter : animator.parameters)
    {
        if (parameter.name != parameterName)
        {
            continue;
        }

        switch (parameter.type)
        {
            case AnimatorParameterType::Float: return parameter.floatValue;
            case AnimatorParameterType::Int: return static_cast<f32>(parameter.intValue);
            case AnimatorParameterType::Bool: return parameter.boolValue ? 1.0f : 0.0f;
            case AnimatorParameterType::Trigger: return parameter.triggerArmed ? 1.0f : 0.0f;
            default: return 0.0f;
        }
    }

    return 0.0f;
}

[[nodiscard]] static EvaluatedState EvaluateAuthoredBlendTree(const AnimatorComponent& animator,
                                                              const AnimatorBlendTree& tree,
                                                              f32 speedMultiplier,
                                                              bool loop)
{
    EvaluatedState result{};
    result.speedMultiplier = std::max(speedMultiplier, 0.0f);
    result.loop = loop;

    switch (tree.type)
    {
        case AnimatorBlendTreeType::DirectClip:
        {
            const i32 resolvedClipIndex = ResolveClipIndexByAssetReference(animator, tree.clipAssetId, tree.clipIndex);
            result.clipA = ResolveClipByIndex(animator, resolvedClipIndex);
            return result;
        }
        case AnimatorBlendTreeType::Blend1D:
        {
            if (tree.points1D.empty())
            {
                return result;
            }

            auto resolvePointClip = [&animator](const AnimatorBlendTree1DPoint& point)
            {
                return ResolveClipByIndex(
                    animator,
                    ResolveClipIndexByAssetReference(animator, point.animationAssetId, point.clipIndex));
            };

            if (tree.points1D.size() == 1)
            {
                result.clipA = resolvePointClip(tree.points1D[0]);
                return result;
            }

            const f32 x = ResolveNumericParameterByName(animator, tree.parameterX);
            const AnimatorBlendTree1DPoint* lower = &tree.points1D.front();
            const AnimatorBlendTree1DPoint* upper = &tree.points1D.back();

            if (x <= lower->threshold)
            {
                result.clipA = resolvePointClip(*lower);
                return result;
            }
            if (x >= upper->threshold)
            {
                result.clipA = resolvePointClip(*upper);
                return result;
            }

            for (usize i = 0; i + 1 < tree.points1D.size(); ++i)
            {
                const AnimatorBlendTree1DPoint& a = tree.points1D[i];
                const AnimatorBlendTree1DPoint& b = tree.points1D[i + 1];
                if (x >= a.threshold && x <= b.threshold)
                {
                    lower = &a;
                    upper = &b;
                    break;
                }
            }

            const f32 denom = std::max(upper->threshold - lower->threshold, 1e-6f);
            result.alpha = std::clamp((x - lower->threshold) / denom, 0.0f, 1.0f);
            result.clipA = resolvePointClip(*lower);
            result.clipB = resolvePointClip(*upper);
            result.manualBlend = (result.clipA != nullptr && result.clipB != nullptr && result.clipA != result.clipB);
            result.manualBlendFadeDuration = std::max(tree.blendFadeDuration, 0.0f);
            if (!result.manualBlend)
            {
                result.clipA = (result.clipA != nullptr) ? result.clipA : result.clipB;
                result.clipB = nullptr;
                result.alpha = 0.0f;
                result.manualBlendFadeDuration = 0.0f;
            }
            return result;
        }
        case AnimatorBlendTreeType::Blend2D:
        {
            if (tree.points2D.empty())
            {
                return result;
            }

            if (tree.points2D.size() == 1)
            {
                const i32 resolvedClipIndex = ResolveClipIndexByAssetReference(
                    animator,
                    tree.points2D[0].animationAssetId,
                    tree.points2D[0].clipIndex);
                result.clipA = ResolveClipByIndex(animator, resolvedClipIndex);
                return result;
            }

            const Vec2 sample(ResolveNumericParameterByName(animator, tree.parameterX),
                              ResolveNumericParameterByName(animator, tree.parameterY));

            struct WeightedClip
            {
                i32 clipIndex = -1;
                f32 weight = 0.0f;
            };

            std::vector<WeightedClip> weights{};
            weights.reserve(tree.points2D.size());
            for (const AnimatorBlendTree2DPoint& point : tree.points2D)
            {
                const i32 resolvedClipIndex = ResolveClipIndexByAssetReference(
                    animator,
                    point.animationAssetId,
                    point.clipIndex);
                if (resolvedClipIndex < 0)
                {
                    continue;
                }

                const f32 distSqr = std::max(sample.DistanceSquared(point.position), 1e-8f);
                const f32 weight = 1.0f / distSqr;

                bool merged = false;
                for (WeightedClip& weightedClip : weights)
                {
                    if (weightedClip.clipIndex == resolvedClipIndex)
                    {
                        weightedClip.weight += weight;
                        merged = true;
                        break;
                    }
                }

                if (!merged)
                {
                    WeightedClip weightedClip{};
                    weightedClip.clipIndex = resolvedClipIndex;
                    weightedClip.weight = weight;
                    weights.push_back(weightedClip);
                }
            }

            if (weights.empty())
            {
                return result;
            }

            std::sort(weights.begin(), weights.end(), [](const WeightedClip& a, const WeightedClip& b)
            {
                return a.weight > b.weight;
            });

            result.clipA = ResolveClipByIndex(animator, weights[0].clipIndex);
            if (weights.size() == 1u)
            {
                return result;
            }

            result.clipB = ResolveClipByIndex(animator, weights[1].clipIndex);
            result.manualBlend = (result.clipA != nullptr && result.clipB != nullptr && result.clipA != result.clipB);
            if (!result.manualBlend)
            {
                result.clipA = (result.clipA != nullptr) ? result.clipA : result.clipB;
                result.clipB = nullptr;
                return result;
            }

            const f32 denom = std::max(weights[0].weight + weights[1].weight, 1e-6f);
            result.alpha = std::clamp(weights[1].weight / denom, 0.0f, 1.0f);
            return result;
        }
        default:
            return result;
    }
}

[[nodiscard]] static AnimatorStateGraphRuntimeInstance* FindStateGraphRuntimeInstance(AnimatorComponent& animator,
                                                                                      Asset::AssetID nodeId)
{
    for (AnimatorStateGraphRuntimeInstance& runtimeInstance : animator.stateGraphRuntimeInstances)
    {
        if (runtimeInstance.nodeId == nodeId)
        {
            return &runtimeInstance;
        }
    }

    return nullptr;
}

[[nodiscard]] static AnimatorStateGraphRuntimeInstance& EnsureStateGraphRuntimeInstance(AnimatorComponent& animator,
                                                                                        Asset::AssetID nodeId)
{
    if (AnimatorStateGraphRuntimeInstance* existing = FindStateGraphRuntimeInstance(animator, nodeId))
    {
        return *existing;
    }

    AnimatorStateGraphRuntimeInstance runtimeInstance{};
    runtimeInstance.nodeId = nodeId;
    animator.stateGraphRuntimeInstances.push_back(static_cast<AnimatorStateGraphRuntimeInstance&&>(runtimeInstance));
    return animator.stateGraphRuntimeInstances.back();
}

static void EnsureCompiledStateGraphRuntimeInstance(AnimatorComponent& animator,
                                                    const AnimatorStateMachine& stateMachine,
                                                    AnimatorStateGraphRuntimeInstance& runtimeInstance)
{
    const u64 layoutHash = ComputeAnimatorGraphLayoutHash(animator);
    if (runtimeInstance.compiledStateMachineLayoutHash == layoutHash
        && runtimeInstance.compiledStateMachine.states.size() == stateMachine.states.size()
        && runtimeInstance.compiledStateMachine.transitions.size() == stateMachine.transitions.size())
    {
        return;
    }

    BuildCompiledStateMachine(animator, stateMachine, runtimeInstance.compiledStateMachine);
    runtimeInstance.compiledStateMachineLayoutHash = layoutHash;
    ResetStateMachineRuntime(BindStateMachineRuntime(runtimeInstance));
    runtimeInstance.lastEvaluationGeneration = 0ull;
}

[[nodiscard]] static f32 ComputeExitNormalizedTime(f32 stateTime, const EvaluatedState& activeState)
{
    if (activeState.clipA == nullptr)
    {
        return 0.0f;
    }

    const f32 duration = std::max(activeState.clipA->duration, 0.0f);
    if (duration <= 1e-6f)
    {
        return 0.0f;
    }

    if (activeState.loop)
    {
        const f32 wrapped = std::fmod(std::max(stateTime, 0.0f), duration);
        return wrapped / duration;
    }

    return std::clamp(std::max(stateTime, 0.0f) / duration, 0.0f, 1.0f);
}

[[nodiscard]] static TransitionCandidate SelectTransitionCandidate(
    const AnimatorComponent& animator,
    const EvaluatedState& activeState,
    const AnimatorCompiledStateMachine& compiledStateMachine,
    i32 stateCount,
    bool isTransitioning,
    i32 currentStateIndex,
    i32 targetStateIndex,
    f32 stateTime)
{
    TransitionCandidate candidate{};

    for (i32 pass = 0; pass < 2; ++pass)
    {
        const bool evaluateAnyState = (pass == 1);

        for (const AnimatorCompiledTransition& transition : compiledStateMachine.transitions)
        {
            const bool isAnyStateTransition = (transition.fromStateIndex == -1);
            if (isAnyStateTransition != evaluateAnyState)
            {
                continue;
            }

            if (!isAnyStateTransition && transition.fromStateIndex != currentStateIndex)
            {
                continue;
            }

            if (isTransitioning && !transition.canInterrupt)
            {
                continue;
            }

            if (transition.toStateIndex == kOutputPoseStateIndex)
            {
                continue;
            }

            const i32 toIndex = ClampStateIndex(transition.toStateIndex, stateCount);
            if (toIndex < 0)
            {
                continue;
            }

            if (isTransitioning && toIndex == targetStateIndex)
            {
                continue;
            }

            if (transition.hasExitTime)
            {
                const f32 normalizedTime = ComputeExitNormalizedTime(stateTime, activeState);
                if (normalizedTime < std::clamp(transition.exitTime, 0.0f, 1.0f))
                {
                    continue;
                }
            }

            bool conditionsPassed = true;
            for (const AnimatorCompiledCondition& condition : transition.conditions)
            {
                if (!EvaluateCondition(animator, condition))
                {
                    conditionsPassed = false;
                    break;
                }
            }

            if (!conditionsPassed)
            {
                continue;
            }

            candidate.transition = &transition;
            candidate.toStateIndex = toIndex;
            return candidate;
        }
    }

    return candidate;
}

[[nodiscard]] static EvaluatedState EvaluateStateGraphRuntimeInstance(AnimatorComponent& animator,
                                                                      AnimatorStateGraphRuntimeInstance& runtimeInstance,
                                                                      f32 deltaTime,
                                                                      u64 updateGeneration,
                                                                      u32 recursionDepth)
{
    EvaluatedState result{};
    if (recursionDepth >= kMaxNestedStateGraphDepth)
    {
        return result;
    }

    const AnimatorCompiledStateMachine& compiledStateMachine = runtimeInstance.compiledStateMachine;
    if (compiledStateMachine.states.empty())
    {
        return result;
    }

    StateMachineRuntimeRefs runtime = BindStateMachineRuntime(runtimeInstance);
    const i32 stateCount = static_cast<i32>(compiledStateMachine.states.size());

    if (runtimeInstance.lastEvaluationGeneration != updateGeneration)
    {
        if (!runtime.initialized)
        {
            runtime.currentStateIndex = ClampStateIndex(compiledStateMachine.defaultStateIndex, stateCount);
            if (runtime.currentStateIndex < 0)
            {
                runtime.currentStateIndex = 0;
            }

            runtime.stateTime = 0.0f;
            runtime.transitioning = false;
            runtime.transitionTime = 0.0f;
            runtime.transitionDuration = 0.0f;
            runtime.sourceStateIndex = runtime.currentStateIndex;
            runtime.targetStateIndex = runtime.currentStateIndex;
            runtime.initialized = true;
        }

        runtime.currentStateIndex = ClampStateIndex(runtime.currentStateIndex, stateCount);
        if (runtime.currentStateIndex < 0)
        {
            return result;
        }

        const EvaluatedState activeState = EvaluateState(
            animator,
            compiledStateMachine,
            runtime.currentStateIndex,
            deltaTime,
            updateGeneration,
            recursionDepth + 1u);

        const TransitionCandidate candidate = SelectTransitionCandidate(
            animator,
            activeState,
            compiledStateMachine,
            stateCount,
            runtime.transitioning,
            runtime.currentStateIndex,
            runtime.targetStateIndex,
            runtime.stateTime);
        if (candidate.transition != nullptr)
        {
            const AnimatorCompiledTransition& transition = *candidate.transition;
            const i32 toIndex = candidate.toStateIndex;

            if (transition.duration <= 0.0f)
            {
                runtime.currentStateIndex = toIndex;
                runtime.stateTime = 0.0f;
                runtime.transitioning = false;
                runtime.transitionTime = 0.0f;
                runtime.transitionDuration = 0.0f;
                runtime.sourceStateIndex = runtime.currentStateIndex;
                runtime.targetStateIndex = runtime.currentStateIndex;
            }
            else
            {
                runtime.sourceStateIndex = runtime.currentStateIndex;
                runtime.targetStateIndex = toIndex;
                runtime.transitionDuration = transition.duration;
                runtime.transitionTime = 0.0f;
                runtime.transitioning = true;
            }

            ConsumeTriggerParameters(animator, transition);
        }

        const f32 speedMultiplier = std::max(activeState.speedMultiplier, 0.0f);
        runtime.stateTime += deltaTime * speedMultiplier;

        if (runtime.transitioning)
        {
            runtime.transitionTime += deltaTime;
            if (runtime.transitionTime >= runtime.transitionDuration)
            {
                runtime.currentStateIndex = ClampStateIndex(runtime.targetStateIndex, stateCount);
                if (runtime.currentStateIndex < 0)
                {
                    runtime.currentStateIndex = 0;
                }
                runtime.stateTime = 0.0f;
                runtime.transitioning = false;
                runtime.transitionTime = 0.0f;
                runtime.transitionDuration = 0.0f;
                runtime.sourceStateIndex = runtime.currentStateIndex;
                runtime.targetStateIndex = runtime.currentStateIndex;
            }
        }

        runtimeInstance.lastEvaluationGeneration = updateGeneration;
    }

    if (runtime.transitioning)
    {
        const EvaluatedState sourceState = EvaluateState(
            animator,
            compiledStateMachine,
            runtime.sourceStateIndex,
            deltaTime,
            updateGeneration,
            recursionDepth + 1u);
        const EvaluatedState targetState = EvaluateState(
            animator,
            compiledStateMachine,
            runtime.targetStateIndex,
            deltaTime,
            updateGeneration,
            recursionDepth + 1u);

        const i32 sourcePrimary = DominantClipIndex(
            ResolveClipIndexByPointer(animator, sourceState.clipA),
            ResolveClipIndexByPointer(animator, sourceState.clipB),
            sourceState.alpha);
        const i32 targetPrimary = DominantClipIndex(
            ResolveClipIndexByPointer(animator, targetState.clipA),
            ResolveClipIndexByPointer(animator, targetState.clipB),
            targetState.alpha);

        const AnimationClip* sourceClip = ResolveClipByIndex(animator, sourcePrimary);
        const AnimationClip* targetClip = ResolveClipByIndex(animator, targetPrimary);
        if (sourceClip == nullptr)
        {
            sourceClip = targetClip;
        }

        result.speedMultiplier = std::max(sourceState.speedMultiplier, 0.0f);
        result.loop = sourceState.loop && targetState.loop;
        result.clipA = sourceClip;
        result.clipB = (sourceClip != targetClip) ? targetClip : nullptr;
        result.manualBlend = (result.clipA != nullptr && result.clipB != nullptr);
        result.alpha = result.manualBlend
            ? std::clamp(runtime.transitionTime / std::max(runtime.transitionDuration, 1e-6f), 0.0f, 1.0f)
            : 0.0f;
        if (!result.manualBlend)
        {
            result.clipA = (result.clipA != nullptr) ? result.clipA : result.clipB;
            result.clipB = nullptr;
            result.alpha = 0.0f;
        }

        return result;
    }

    return EvaluateState(
        animator,
        compiledStateMachine,
        runtime.currentStateIndex,
        deltaTime,
        updateGeneration,
        recursionDepth + 1u);
}

[[nodiscard]] static EvaluatedState EvaluateMotionGraph(AnimatorComponent& animator,
                                                        Asset::AssetID motionGraphId,
                                                        f32 speedMultiplier,
                                                        bool loop,
                                                        f32 deltaTime,
                                                        u64 updateGeneration,
                                                        u32 recursionDepth)
{
    EvaluatedState result{};
    result.speedMultiplier = std::max(speedMultiplier, 0.0f);
    result.loop = loop;

    if (recursionDepth >= kMaxNestedStateGraphDepth)
    {
        return result;
    }

    const NodeGraph* motionGraph = animator.graphAsset.graphAsset.FindGraph(motionGraphId);
    if (motionGraph == nullptr)
    {
        return result;
    }

    if (const PoseSourceNode* poseSourceNode = ResolveConnectedPoseSourceNode(animator, *motionGraph))
    {
        return EvaluateAuthoredBlendTree(animator, poseSourceNode->blendTree, speedMultiplier, loop);
    }

    const StateGraphNode* stateGraphNode = ResolveConnectedStateGraphNode(animator, *motionGraph);
    if (stateGraphNode == nullptr)
    {
        return result;
    }

    AnimatorStateGraphRuntimeInstance& runtimeInstance = EnsureStateGraphRuntimeInstance(animator, stateGraphNode->nodeId);
    EnsureCompiledStateGraphRuntimeInstance(animator, stateGraphNode->stateMachine, runtimeInstance);

    EvaluatedState nestedResult = EvaluateStateGraphRuntimeInstance(
        animator,
        runtimeInstance,
        deltaTime,
        updateGeneration,
        recursionDepth + 1u);

    nestedResult.speedMultiplier *= std::max(speedMultiplier, 0.0f);
    nestedResult.loop = nestedResult.loop && loop;
    return nestedResult;
}

[[nodiscard]] static const AnimatorParameter* FindParameterByIndex(const AnimatorComponent& animator, i32 index)
{
    if (index < 0 || static_cast<usize>(index) >= animator.parameters.size())
    {
        return nullptr;
    }

    return &animator.parameters[static_cast<usize>(index)];
}

[[nodiscard]] static AnimatorParameter* FindParameterByIndex(AnimatorComponent& animator, i32 index)
{
    if (index < 0 || static_cast<usize>(index) >= animator.parameters.size())
    {
        return nullptr;
    }

    return &animator.parameters[static_cast<usize>(index)];
}

[[nodiscard]] static f32 ResolveNumericParameter(const AnimatorParameter& parameter)
{
    switch (parameter.type)
    {
        case AnimatorParameterType::Float:
            return parameter.floatValue;
        case AnimatorParameterType::Int:
            return static_cast<f32>(parameter.intValue);
        case AnimatorParameterType::Bool:
        case AnimatorParameterType::Trigger:
            return parameter.boolValue ? 1.0f : 0.0f;
        default:
            return 0.0f;
    }
}

[[nodiscard]] static bool ResolveBoolParameter(const AnimatorParameter& parameter)
{
    switch (parameter.type)
    {
        case AnimatorParameterType::Bool:
            return parameter.boolValue;
        case AnimatorParameterType::Trigger:
            return parameter.triggerArmed;
        case AnimatorParameterType::Float:
            return std::abs(parameter.floatValue) > 1e-4f;
        case AnimatorParameterType::Int:
            return parameter.intValue != 0;
        default:
            return false;
    }
}

[[nodiscard]] static f32 ResolveNumericParameter(const AnimatorComponent& animator, i32 parameterIndex)
{
    const AnimatorParameter* parameter = FindParameterByIndex(animator, parameterIndex);
    if (parameter == nullptr)
    {
        return 0.0f;
    }

    return ResolveNumericParameter(*parameter);
}

[[nodiscard]] static bool ResolveBoolParameter(const AnimatorComponent& animator, i32 parameterIndex)
{
    const AnimatorParameter* parameter = FindParameterByIndex(animator, parameterIndex);
    if (parameter == nullptr)
    {
        return false;
    }

    return ResolveBoolParameter(*parameter);
}

[[nodiscard]] static bool EvaluateCondition(const AnimatorComponent& animator, const AnimatorCompiledCondition& condition)
{
    const AnimatorParameter* parameter = FindParameterByIndex(animator, condition.parameterIndex);
    if (parameter == nullptr)
    {
        return false;
    }

    switch (condition.op)
    {
        case AnimatorConditionOp::Greater:
            return ResolveNumericParameter(*parameter) > condition.floatValue;
        case AnimatorConditionOp::Less:
            return ResolveNumericParameter(*parameter) < condition.floatValue;
        case AnimatorConditionOp::Equal:
            switch (parameter->type)
            {
                case AnimatorParameterType::Float:
                    return std::abs(parameter->floatValue - condition.floatValue) <= 1e-4f;
                case AnimatorParameterType::Int:
                    return parameter->intValue == condition.intValue;
                case AnimatorParameterType::Bool:
                case AnimatorParameterType::Trigger:
                    return ResolveBoolParameter(animator, condition.parameterIndex) == condition.boolValue;
                default:
                    return false;
            }
        case AnimatorConditionOp::NotEqual:
            switch (parameter->type)
            {
                case AnimatorParameterType::Float:
                    return std::abs(parameter->floatValue - condition.floatValue) > 1e-4f;
                case AnimatorParameterType::Int:
                    return parameter->intValue != condition.intValue;
                case AnimatorParameterType::Bool:
                case AnimatorParameterType::Trigger:
                    return ResolveBoolParameter(animator, condition.parameterIndex) != condition.boolValue;
                default:
                    return false;
            }
        case AnimatorConditionOp::True:
            return ResolveBoolParameter(animator, condition.parameterIndex);
        case AnimatorConditionOp::False:
            return !ResolveBoolParameter(animator, condition.parameterIndex);
        default:
            return false;
    }
}

static void ConsumeTriggerParameters(AnimatorComponent& animator, const AnimatorCompiledTransition& transition)
{
    for (const AnimatorCompiledCondition& condition : transition.conditions)
    {
        AnimatorParameter* parameter = FindParameterByIndex(animator, condition.parameterIndex);
        if (parameter != nullptr && parameter->type == AnimatorParameterType::Trigger)
        {
            parameter->triggerArmed = false;
        }
    }
}

[[nodiscard]] static const AnimationClip* ResolveClipByIndex(const AnimatorComponent& animator, i32 clipIndex)
{
    if (clipIndex < 0 || static_cast<usize>(clipIndex) >= animator.clipLibrary.size())
    {
        return nullptr;
    }

    return animator.clipLibrary[static_cast<usize>(clipIndex)];
}

static void UpdateLayerSamples(const AnimatorComponent& animator, AnimationPlayerComponent& player)
{
    if (animator.compiledLayers.empty())
    {
        player.layerSamples.clear();
        return;
    }

    player.layerSamples.resize(animator.compiledLayers.size());

    for (usize i = 0; i < animator.compiledLayers.size(); ++i)
    {
        const AnimatorCompiledLayer& layer = animator.compiledLayers[i];
        AnimationLayerSample&        sample = player.layerSamples[i];

        sample.clip = (layer.enabled && layer.weight > 0.0f)
            ? ResolveClipByIndex(animator, layer.clipIndex)
            : nullptr;
        sample.weight = layer.weight;
        sample.additive = layer.additive;
        sample.boneMaskBoneIndices = layer.boneMaskBoneIndices.empty()
            ? nullptr
            : &layer.boneMaskBoneIndices;
    }
}

[[nodiscard]] static i32 ResolveClipIndexByPointer(const AnimatorComponent& animator, const AnimationClip* clip)
{
    if (clip == nullptr)
    {
        return -1;
    }

    for (usize i = 0; i < animator.clipLibrary.size(); ++i)
    {
        if (animator.clipLibrary[i] == clip)
        {
            return static_cast<i32>(i);
        }
    }

    return -1;
}

[[nodiscard]] static i32 DominantClipIndex(i32 clipA, i32 clipB, f32 alpha)
{
    if (clipA < 0)
    {
        return clipB;
    }
    if (clipB < 0)
    {
        return clipA;
    }
    return alpha >= 0.5f ? clipB : clipA;
}

[[nodiscard]] static EvaluatedState EvaluateState(
    AnimatorComponent& animator,
    const AnimatorCompiledStateMachine& compiledStateMachine,
    i32 stateIndex,
    f32 deltaTime,
    u64 updateGeneration,
    u32 recursionDepth)
{
    EvaluatedState result{};
    const i32 stateCount = static_cast<i32>(compiledStateMachine.states.size());
    if (stateCount <= 0)
    {
        return result;
    }

    const i32 clampedStateIndex = ClampStateIndex(stateIndex, stateCount);
    if (clampedStateIndex < 0)
    {
        return result;
    }

    // Subgraph output is explicit: no authored state->OutputPose link means no emitted pose.
    if (!HasStateOutputPoseLink(compiledStateMachine, clampedStateIndex))
    {
        return result;
    }

    const AnimatorCompiledState& state = compiledStateMachine.states[static_cast<usize>(clampedStateIndex)];
    result.speedMultiplier = std::max(state.speedMultiplier, 0.0f);
    result.loop = state.loop;

    if (state.motionGraphId.IsValid())
    {
        return EvaluateMotionGraph(
            animator,
            state.motionGraphId,
            result.speedMultiplier,
            result.loop,
            deltaTime,
            updateGeneration,
            recursionDepth + 1u);
    }

    const AnimatorCompiledBlendTree& tree = state.blendTree;
    switch (tree.type)
    {
        case AnimatorBlendTreeType::DirectClip:
        {
            result.clipA = ResolveClipByIndex(animator, tree.clipIndex);
            return result;
        }
        case AnimatorBlendTreeType::Blend1D:
        {
            if (tree.points1D.empty())
            {
                return result;
            }

            if (tree.points1D.size() == 1)
            {
                result.clipA = ResolveClipByIndex(animator, tree.points1D[0].clipIndex);
                return result;
            }

            const f32 x = ResolveNumericParameter(animator, tree.parameterXIndex);
            const AnimatorBlendTree1DPoint* lower = &tree.points1D.front();
            const AnimatorBlendTree1DPoint* upper = &tree.points1D.back();

            if (x <= lower->threshold)
            {
                result.clipA = ResolveClipByIndex(animator, lower->clipIndex);
                return result;
            }
            if (x >= upper->threshold)
            {
                result.clipA = ResolveClipByIndex(animator, upper->clipIndex);
                return result;
            }

            for (usize i = 0; i + 1 < tree.points1D.size(); ++i)
            {
                const AnimatorBlendTree1DPoint& a = tree.points1D[i];
                const AnimatorBlendTree1DPoint& b = tree.points1D[i + 1];
                if (x >= a.threshold && x <= b.threshold)
                {
                    lower = &a;
                    upper = &b;
                    break;
                }
            }

            const f32 denom = std::max(upper->threshold - lower->threshold, 1e-6f);
            result.alpha = std::clamp((x - lower->threshold) / denom, 0.0f, 1.0f);
            result.clipA = ResolveClipByIndex(animator, lower->clipIndex);
            result.clipB = ResolveClipByIndex(animator, upper->clipIndex);
            result.manualBlend = (result.clipA != nullptr && result.clipB != nullptr && result.clipA != result.clipB);
            result.manualBlendFadeDuration = std::max(tree.blendFadeDuration, 0.0f);
            if (!result.manualBlend)
            {
                result.clipA = (result.clipA != nullptr) ? result.clipA : result.clipB;
                result.clipB = nullptr;
                result.alpha = 0.0f;
                result.manualBlendFadeDuration = 0.0f;
            }
            return result;
        }
        case AnimatorBlendTreeType::Blend2D:
        {
            if (tree.points2D.empty())
            {
                return result;
            }

            if (tree.points2D.size() == 1)
            {
                result.clipA = ResolveClipByIndex(animator, tree.points2D[0].clipIndex);
                return result;
            }

            const Vec2 sample(ResolveNumericParameter(animator, tree.parameterXIndex),
                              ResolveNumericParameter(animator, tree.parameterYIndex));

            // Snap to exact source point when very close to avoid numerical jitter.
            static constexpr f32 kNearPointEpsilonSqr = 1e-8f;
            for (const AnimatorBlendTree2DPoint& point : tree.points2D)
            {
                if (sample.DistanceSquared(point.position) <= kNearPointEpsilonSqr)
                {
                    result.clipA = ResolveClipByIndex(animator, point.clipIndex);
                    return result;
                }
            }

            if (tree.uniqueClipIndices2D.empty()
                || tree.pointToUniqueClip2D.size() != tree.points2D.size())
            {
                result.clipA = ResolveClipByIndex(animator, tree.points2D.front().clipIndex);
                return result;
            }

            if (tree.uniqueClipWeights2DScratch.size() != tree.uniqueClipIndices2D.size())
            {
                tree.uniqueClipWeights2DScratch.assign(tree.uniqueClipIndices2D.size(), 0.0f);
            }
            else
            {
                std::fill(
                    tree.uniqueClipWeights2DScratch.begin(),
                    tree.uniqueClipWeights2DScratch.end(),
                    0.0f);
            }

            f32 totalWeight = 0.0f;
            for (usize i = 0; i < tree.points2D.size(); ++i)
            {
                const i32 slot = tree.pointToUniqueClip2D[i];
                if (slot < 0 || static_cast<usize>(slot) >= tree.uniqueClipWeights2DScratch.size())
                {
                    continue;
                }

                const f32 distSqr = std::max(sample.DistanceSquared(tree.points2D[i].position), 1e-8f);
                const f32 weight = 1.0f / distSqr;
                tree.uniqueClipWeights2DScratch[static_cast<usize>(slot)] += weight;
                totalWeight += weight;
            }

            if (totalWeight <= 1e-8f)
            {
                result.clipA = ResolveClipByIndex(animator, tree.uniqueClipIndices2D.front());
                return result;
            }

            i32 topA = -1;
            i32 topB = -1;
            for (i32 i = 0; i < static_cast<i32>(tree.uniqueClipWeights2DScratch.size()); ++i)
            {
                const f32 w = tree.uniqueClipWeights2DScratch[static_cast<usize>(i)];
                if (w <= 0.0f)
                {
                    continue;
                }

                if (topA < 0 || w > tree.uniqueClipWeights2DScratch[static_cast<usize>(topA)])
                {
                    topB = topA;
                    topA = i;
                }
                else if (topB < 0 || w > tree.uniqueClipWeights2DScratch[static_cast<usize>(topB)])
                {
                    topB = i;
                }
            }

            if (topA < 0)
            {
                return result;
            }

            result.clipA = ResolveClipByIndex(animator, tree.uniqueClipIndices2D[static_cast<usize>(topA)]);
            if (topB >= 0)
            {
                result.clipB = ResolveClipByIndex(animator, tree.uniqueClipIndices2D[static_cast<usize>(topB)]);
            }

            result.manualBlend = (result.clipA != nullptr && result.clipB != nullptr && result.clipA != result.clipB);
            if (!result.manualBlend)
            {
                result.clipA = (result.clipA != nullptr) ? result.clipA : result.clipB;
                result.clipB = nullptr;
                result.alpha = 0.0f;
                return result;
            }

            const f32 wA = tree.uniqueClipWeights2DScratch[static_cast<usize>(topA)];
            const f32 wB = tree.uniqueClipWeights2DScratch[static_cast<usize>(topB)];
            const f32 denom = std::max(wA + wB, 1e-6f);
            result.alpha = std::clamp(wB / denom, 0.0f, 1.0f);
            return result;
        }
        default:
            return result;
    }
}

} // namespace

AnimatorSystem::AnimatorSystem()
{
    SetName("AnimatorSystem");

    DeclareWrite<AnimatorComponent>();
    DeclareWrite<AnimationPlayerComponent>();
}

void AnimatorSystem::Initialize()
{
    GEN_LOG_INFO(kLogCategory, "[AnimatorSystem] Initialized");
}

void AnimatorSystem::Shutdown()
{
    GEN_LOG_INFO(kLogCategory, "[AnimatorSystem] Shutdown");
}

void AnimatorSystem::Update(
    f32 deltaTime,
    ECS::Registry& registry,
    [[maybe_unused]] ECS::CommandBuffer& commandBuffer)
{
    ECS::Query<
        ECS::Write<AnimatorComponent>,
        ECS::Write<AnimationPlayerComponent>> query(registry);

    query.ForEach([deltaTime](AnimatorComponent& animator, AnimationPlayerComponent& player)
    {
        ++animator.runtimeEvaluationGeneration;
        const u64 updateGeneration = animator.runtimeEvaluationGeneration;

        const AnimatorStateMachine* rootStateMachine = ResolveRootStateMachine(animator);
        if (rootStateMachine == nullptr)
        {
            if (const PoseSourceNode* rootPoseSourceNode = ResolveConnectedRootPoseSourceNode(animator))
            {
                const EvaluatedState evaluated = EvaluateAuthoredBlendTree(
                    animator,
                    rootPoseSourceNode->blendTree,
                    1.0f,
                    true);

                player.speed = std::max(evaluated.speedMultiplier, 0.0f);
                if (evaluated.manualBlend && evaluated.clipB != nullptr)
                {
                    const bool pairChanged = !player.manualBlend
                        || player.currentClip != evaluated.clipA
                        || player.nextClip != evaluated.clipB;
                    player.currentClip = evaluated.clipA;
                    player.nextClip = evaluated.clipB;
                    player.blendDuration = 1.0f;
                    player.manualBlend = true;
                    player.manualBlendTargetAlpha = std::clamp(evaluated.alpha, 0.0f, 1.0f);
                    player.manualBlendFadeDuration = std::max(evaluated.manualBlendFadeDuration, 0.0f);
                    if (pairChanged)
                    {
                        player.blendTime = player.manualBlendTargetAlpha;
                    }
                    player.nextClipTime = 0.0f;
                }
                else
                {
                    player.currentClip = evaluated.clipA;
                    player.nextClip = nullptr;
                    player.blendDuration = 0.0f;
                    player.blendTime = 0.0f;
                    player.nextClipTime = 0.0f;
                    player.manualBlend = false;
                    player.manualBlendTargetAlpha = 0.0f;
                    player.manualBlendFadeDuration = 0.0f;
                }
                player.selectedClipIndex = std::max(ResolveClipIndexByPointer(animator, evaluated.clipA), 0);

                animator.initialized = false;
                ResetCompiledStateMachine(animator.compiledStateMachine);
                animator.compiledLayers.clear();
                animator.compiledStateMachineLayoutHash = 0ull;
                animator.stateGraphRuntimeInstances.clear();
                UpdateLayerSamples(animator, player);
                return;
            }

            animator.initialized = false;
            ResetCompiledStateMachine(animator.compiledStateMachine);
            animator.compiledLayers.clear();
            animator.compiledStateMachineLayoutHash = 0ull;
            animator.stateGraphRuntimeInstances.clear();
            player.layerSamples.clear();
            return;
        }

        if (rootStateMachine->states.empty())
        {
            if (const ClipNode* rootClipNode = ResolveRootClipNode(animator))
            {
                const AnimationClip* clip = ResolveClipByIndex(animator, rootClipNode->clipIndex);
                player.currentClip = clip;
                player.nextClip = nullptr;
                player.blendDuration = 0.0f;
                player.blendTime = 0.0f;
                player.nextClipTime = 0.0f;
                player.manualBlend = false;
                player.manualBlendTargetAlpha = 0.0f;
                player.manualBlendFadeDuration = 0.0f;
                player.speed = std::max(rootClipNode->playbackSpeed, 0.0f);
                player.selectedClipIndex = std::max(rootClipNode->clipIndex, 0);

                animator.initialized = false;
                ResetCompiledStateMachine(animator.compiledStateMachine);
                animator.compiledLayers.clear();
                animator.compiledStateMachineLayoutHash = 0ull;
                animator.stateGraphRuntimeInstances.clear();
                UpdateLayerSamples(animator, player);
                return;
            }

            animator.initialized = false;
            ResetCompiledStateMachine(animator.compiledStateMachine);
            animator.compiledLayers.clear();
            animator.compiledStateMachineLayoutHash = 0ull;
            animator.stateGraphRuntimeInstances.clear();
            player.layerSamples.clear();
            return;
        }

        EnsureCompiledStateMachine(animator);
        const AnimatorCompiledStateMachine& compiledStateMachine = animator.compiledStateMachine;
        if (compiledStateMachine.states.empty())
        {
            animator.initialized = false;
            player.layerSamples.clear();
            return;
        }

        if (!animator.initialized)
        {
            animator.currentStateIndex = ClampStateIndex(
                compiledStateMachine.defaultStateIndex,
                static_cast<i32>(compiledStateMachine.states.size()));
            if (animator.currentStateIndex < 0)
            {
                animator.currentStateIndex = 0;
            }

            animator.stateTime = 0.0f;
            animator.transitioning = false;
            animator.transitionTime = 0.0f;
            animator.transitionDuration = 0.0f;
            animator.sourceStateIndex = animator.currentStateIndex;
            animator.targetStateIndex = animator.currentStateIndex;
            animator.initialized = true;
        }

        const i32 stateCount = static_cast<i32>(compiledStateMachine.states.size());
        animator.currentStateIndex = ClampStateIndex(animator.currentStateIndex, stateCount);
        if (animator.currentStateIndex < 0)
        {
            player.layerSamples.clear();
            return;
        }

        const EvaluatedState activeState = EvaluateState(
            animator,
            compiledStateMachine,
            animator.currentStateIndex,
            deltaTime,
            updateGeneration,
            0u);

        const TransitionCandidate candidate = SelectTransitionCandidate(
            animator,
            activeState,
            compiledStateMachine,
            stateCount,
            animator.transitioning,
            animator.currentStateIndex,
            animator.targetStateIndex,
            animator.stateTime);
        if (candidate.transition != nullptr)
        {
            const AnimatorCompiledTransition& transition = *candidate.transition;
            const i32 toIndex = candidate.toStateIndex;

            if (transition.duration <= 0.0f)
            {
                animator.currentStateIndex = toIndex;
                animator.stateTime = 0.0f;
                animator.transitioning = false;
                animator.transitionTime = 0.0f;
                animator.transitionDuration = 0.0f;
                animator.sourceStateIndex = animator.currentStateIndex;
                animator.targetStateIndex = animator.currentStateIndex;
            }
            else
            {
                animator.sourceStateIndex = animator.currentStateIndex;
                animator.targetStateIndex = toIndex;
                animator.transitionDuration = transition.duration;
                animator.transitionTime = 0.0f;
                animator.transitioning = true;
            }

            ConsumeTriggerParameters(animator, transition);
        }

        const f32 speedMultiplier = std::max(activeState.speedMultiplier, 0.0f);
        animator.stateTime += deltaTime * speedMultiplier;

        if (animator.transitioning)
        {
            animator.transitionTime += deltaTime;
            if (animator.transitionTime >= animator.transitionDuration)
            {
                animator.currentStateIndex = ClampStateIndex(animator.targetStateIndex, stateCount);
                if (animator.currentStateIndex < 0)
                {
                    animator.currentStateIndex = 0;
                }
                animator.stateTime = 0.0f;
                animator.transitioning = false;
                animator.transitionTime = 0.0f;
                animator.transitionDuration = 0.0f;
                animator.sourceStateIndex = animator.currentStateIndex;
                animator.targetStateIndex = animator.currentStateIndex;
            }
        }

        if (animator.transitioning)
        {
            const EvaluatedState sourceState = EvaluateState(
                animator,
                compiledStateMachine,
                animator.sourceStateIndex,
                deltaTime,
                updateGeneration,
                0u);
            const EvaluatedState targetState = EvaluateState(
                animator,
                compiledStateMachine,
                animator.targetStateIndex,
                deltaTime,
                updateGeneration,
                0u);

            const i32 sourcePrimary = DominantClipIndex(
                ResolveClipIndexByPointer(animator, sourceState.clipA),
                ResolveClipIndexByPointer(animator, sourceState.clipB),
                sourceState.alpha);
            const i32 targetPrimary = DominantClipIndex(
                ResolveClipIndexByPointer(animator, targetState.clipA),
                ResolveClipIndexByPointer(animator, targetState.clipB),
                targetState.alpha);

            const AnimationClip* sourceClip = ResolveClipByIndex(animator, sourcePrimary);
            const AnimationClip* targetClip = ResolveClipByIndex(animator, targetPrimary);
            if (sourceClip == nullptr)
            {
                sourceClip = targetClip;
            }

            const bool wasManualBlend = player.manualBlend;
            player.manualBlend = false;
            const AnimationClip* nextClip = (sourceClip != targetClip) ? targetClip : nullptr;
            const bool pairChanged = wasManualBlend
                || player.currentClip != sourceClip
                || player.nextClip != nextClip;
            player.currentClip = sourceClip;
            player.nextClip = nextClip;
            player.blendDuration = std::max(animator.transitionDuration, 1e-6f);
            player.blendTime = std::clamp(animator.transitionTime, 0.0f, player.blendDuration);
            if (pairChanged)
            {
                player.nextClipTime = 0.0f;
            }
            player.manualBlendTargetAlpha = 0.0f;
            player.manualBlendFadeDuration = 0.0f;
            player.selectedClipIndex = std::max(sourcePrimary, 0);
            UpdateLayerSamples(animator, player);
            return;
        }

        const EvaluatedState evaluated = EvaluateState(
            animator,
            compiledStateMachine,
            animator.currentStateIndex,
            deltaTime,
            updateGeneration,
            0u);
        if (evaluated.clipA == nullptr)
        {
            player.currentClip = nullptr;
            player.nextClip = nullptr;
            player.blendDuration = 0.0f;
            player.blendTime = 0.0f;
            player.nextClipTime = 0.0f;
            player.manualBlend = false;
            player.manualBlendTargetAlpha = 0.0f;
            player.manualBlendFadeDuration = 0.0f;
            UpdateLayerSamples(animator, player);
            return;
        }

        player.speed = std::max(evaluated.speedMultiplier, 0.0f);

        if (evaluated.manualBlend && evaluated.clipB != nullptr)
        {
            const bool pairChanged = !player.manualBlend
                || player.currentClip != evaluated.clipA
                || player.nextClip != evaluated.clipB;
            player.currentClip = evaluated.clipA;
            player.nextClip = evaluated.clipB;
            player.blendDuration = 1.0f;
            player.manualBlend = true;
            player.manualBlendTargetAlpha = std::clamp(evaluated.alpha, 0.0f, 1.0f);
            player.manualBlendFadeDuration = std::max(evaluated.manualBlendFadeDuration, 0.0f);
            if (pairChanged)
            {
                player.blendTime = player.manualBlendTargetAlpha;
            }
            player.nextClipTime = 0.0f;
            player.selectedClipIndex = std::max(ResolveClipIndexByPointer(animator, evaluated.clipA), 0);
            UpdateLayerSamples(animator, player);
            return;
        }

        player.currentClip = evaluated.clipA;
        player.nextClip = nullptr;
        player.blendDuration = 0.0f;
        player.blendTime = 0.0f;
        player.nextClipTime = 0.0f;
        player.manualBlend = false;
        player.manualBlendTargetAlpha = 0.0f;
        player.manualBlendFadeDuration = 0.0f;
        player.selectedClipIndex = std::max(ResolveClipIndexByPointer(animator, evaluated.clipA), 0);
        UpdateLayerSamples(animator, player);
    });
}

} // namespace Genesis::Scene
