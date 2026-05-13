#pragma once

/// @file SkeletalAnimationComponent.h
/// @brief Skeletal animation data structures and ECS components.

#include <Genesis/Core/Types.h>
#include <Genesis/Asset/AssetID.h>
#include <Genesis/Core/Math/Mat4x4.h>
#include <Genesis/Core/Math/Quat.h>
#include <Genesis/Core/Math/Vec2.h>
#include <Genesis/Core/Math/Vec3.h>
#include <Genesis/Core/Math/Vec4.h>
#include <Genesis/Scene/NodeGraph.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace Genesis::Scene
{

struct BoneTransform
{
    Vec3 translation = Vec3::Zero();
    Quat rotation = Quat::Identity();
    Vec3 scale = Vec3::One();

    [[nodiscard]] Mat4x4 ToMatrix() const
    {
        return Mat4x4::TRS(translation, rotation, scale);
    }
};

struct SkeletonBone
{
    std::string name{};
    i32         parentIndex = -1;
    BoneTransform bindLocalTransform{};
    Mat4x4      inverseBindPose = Mat4x4::Identity();
};

struct Skeleton
{
    Asset::AssetID              assetId = Asset::AssetID::Invalid();
    std::vector<SkeletonBone> bones{};

    [[nodiscard]] u32 BoneCount() const
    {
        return static_cast<u32>(bones.size());
    }

    [[nodiscard]] i32 FindBoneIndex(std::string_view boneName) const
    {
        for (u32 i = 0; i < BoneCount(); ++i)
        {
            if (bones[static_cast<usize>(i)].name == boneName)
            {
                return static_cast<i32>(i);
            }
        }

        return -1;
    }

    [[nodiscard]] bool IsLayoutCompatible(const Skeleton& other) const
    {
        if (BoneCount() == 0 || BoneCount() != other.BoneCount())
        {
            return false;
        }

        for (u32 i = 0; i < BoneCount(); ++i)
        {
            const SkeletonBone& a = bones[static_cast<usize>(i)];
            const SkeletonBone& b = other.bones[static_cast<usize>(i)];
            if (a.parentIndex != b.parentIndex || a.name != b.name)
            {
                return false;
            }
        }

        return true;
    }
};

struct SkeletonAsset
{
    Skeleton skeleton{};
};

struct SkeletalVertex
{
    Vec3 position = Vec3::Zero();
    Vec3 normal = Vec3::Up();
    Vec2 uv = Vec2::Zero();
    Vec4 tangent = Vec4(1.0f, 0.0f, 0.0f, 1.0f);
    u32  boneIndices[4] = {0, 0, 0, 0};
    f32  boneWeights[4] = {1.0f, 0.0f, 0.0f, 0.0f};
};

struct SkeletalMesh
{
    std::vector<SkeletalVertex> vertices{};
    std::vector<u32>            indices{};
    Asset::AssetID              skeletonAssetId = Asset::AssetID::Invalid();
    const Skeleton*             skeleton = nullptr;
};

struct Vec3Keyframe
{
    f32  time = 0.0f;
    Vec3 value = Vec3::Zero();
};

struct QuatKeyframe
{
    f32  time = 0.0f;
    Quat value = Quat::Identity();
};

struct BoneAnimation
{
    std::vector<Vec3Keyframe> translations{};
    std::vector<QuatKeyframe> rotations{};
    std::vector<Vec3Keyframe> scales{};
};

struct AnimationClip
{
    Asset::AssetID              assetId = Asset::AssetID::Invalid();
    Asset::AssetID              skeletonAssetId = Asset::AssetID::Invalid();
    const Skeleton*             skeleton = nullptr;
    std::string                name{};
    f32                        duration = 0.0f;
    bool                       loop = true;
    std::vector<BoneAnimation> perBone{};

    [[nodiscard]] f32 WrapTime(f32 timeSeconds) const
    {
        if (duration <= 0.0f)
        {
            return 0.0f;
        }

        if (loop)
        {
            const f32 wrapped = std::fmod(timeSeconds, duration);
            return wrapped < 0.0f ? (wrapped + duration) : wrapped;
        }

        return std::clamp(timeSeconds, 0.0f, duration);
    }

    [[nodiscard]] BoneTransform SampleBoneLocalPose(
        u32 boneIndex,
        f32 timeSeconds,
        const Skeleton* skeletonOverride = nullptr) const
    {
        BoneTransform result{};
        const Skeleton* bindSkeleton = (skeletonOverride != nullptr) ? skeletonOverride : skeleton;
        const usize boneIdx = static_cast<usize>(boneIndex);
        if (bindSkeleton != nullptr && boneIdx < bindSkeleton->bones.size())
        {
            result = bindSkeleton->bones[boneIdx].bindLocalTransform;
        }

        if (boneIdx >= perBone.size())
        {
            return result;
        }

        const auto sampleVec3 = [](const std::vector<Vec3Keyframe>& keys,
                                   f32 sampleTime,
                                   Vec3 defaultValue) -> Vec3
        {
            if (keys.empty())
            {
                return defaultValue;
            }
            if (keys.size() == 1 || sampleTime <= keys.front().time)
            {
                return keys.front().value;
            }
            if (sampleTime >= keys.back().time)
            {
                return keys.back().value;
            }

            for (usize i = 0; i + 1 < keys.size(); ++i)
            {
                const Vec3Keyframe& a = keys[i];
                const Vec3Keyframe& b = keys[i + 1];
                if (sampleTime >= a.time && sampleTime <= b.time)
                {
                    const f32 span = std::max(b.time - a.time, 1e-6f);
                    const f32 alpha = std::clamp((sampleTime - a.time) / span, 0.0f, 1.0f);
                    return Vec3::Lerp(a.value, b.value, alpha);
                }
            }

            return keys.back().value;
        };

        const auto sampleQuat = [](const std::vector<QuatKeyframe>& keys,
                                   f32 sampleTime,
                                   Quat defaultValue) -> Quat
        {
            if (keys.empty())
            {
                return defaultValue.Normalized();
            }
            if (keys.size() == 1 || sampleTime <= keys.front().time)
            {
                return keys.front().value.Normalized();
            }
            if (sampleTime >= keys.back().time)
            {
                return keys.back().value.Normalized();
            }

            for (usize i = 0; i + 1 < keys.size(); ++i)
            {
                const QuatKeyframe& a = keys[i];
                const QuatKeyframe& b = keys[i + 1];
                if (sampleTime >= a.time && sampleTime <= b.time)
                {
                    const f32 span = std::max(b.time - a.time, 1e-6f);
                    const f32 alpha = std::clamp((sampleTime - a.time) / span, 0.0f, 1.0f);
                    return Quat::Slerp(a.value.Normalized(), b.value.Normalized(), alpha).Normalized();
                }
            }

            return keys.back().value.Normalized();
        };

        const BoneAnimation& track = perBone[boneIdx];
        const f32 t = WrapTime(timeSeconds);

        const Vec3 defaultTranslation = result.translation;
        const Quat defaultRotation = result.rotation;
        const Vec3 defaultScale = result.scale;

        result.translation = sampleVec3(track.translations, t, defaultTranslation);
        result.rotation = sampleQuat(track.rotations, t, defaultRotation).Normalized();
        result.scale = sampleVec3(track.scales, t, defaultScale);
        return result;
    }
};

struct AnimationClipAsset
{
    AnimationClip clip{};
};

struct Pose
{
    std::vector<BoneTransform> localBones{};

    void ResizeForSkeleton(const Skeleton& skeleton)
    {
        localBones.resize(skeleton.BoneCount());
    }

    [[nodiscard]] bool IsCompatible(const Skeleton& skeleton) const
    {
        return localBones.size() == static_cast<usize>(skeleton.BoneCount());
    }
};

struct SkeletonDebugLine
{
    Vec3 start = Vec3::Zero();
    Vec3 end = Vec3::Zero();
};

[[nodiscard]] inline std::vector<SkeletonDebugLine> BuildSkeletonDebugLines(
    const Skeleton& skeleton,
    const std::vector<Mat4x4>& globalPose,
    const Mat4x4* worldTransform = nullptr)
{
    std::vector<SkeletonDebugLine> lines{};
    if (globalPose.size() < skeleton.bones.size() || skeleton.BoneCount() < 2)
    {
        return lines;
    }

    lines.reserve(skeleton.BoneCount() - 1u);
    for (u32 boneIndex = 0; boneIndex < skeleton.BoneCount(); ++boneIndex)
    {
        const SkeletonBone& bone = skeleton.bones[static_cast<usize>(boneIndex)];
        if (bone.parentIndex < 0 || static_cast<u32>(bone.parentIndex) >= skeleton.BoneCount())
        {
            continue;
        }

        Vec3 parentPosition = globalPose[static_cast<usize>(bone.parentIndex)].GetTranslation();
        Vec3 childPosition = globalPose[static_cast<usize>(boneIndex)].GetTranslation();
        if (worldTransform != nullptr)
        {
            parentPosition = worldTransform->TransformPoint(parentPosition);
            childPosition = worldTransform->TransformPoint(childPosition);
        }

        SkeletonDebugLine line{};
        line.start = parentPosition;
        line.end = childPosition;
        lines.push_back(line);
    }

    return lines;
}

struct SkeletalMeshComponent
{
    Asset::AssetID skeletonAssetId = Asset::AssetID::Invalid();
    const Skeleton* skeleton = nullptr;

    [[nodiscard]] bool IsValid() const
    {
        // Pointer lifetime is owned externally (asset/runtime caches). Do not
        // dereference here so stale pointers from hot-reload cannot crash callers.
        return skeleton != nullptr;
    }
};

struct SkeletalPoseComponent
{
    std::vector<Mat4x4> localPose{};
    std::vector<Mat4x4> globalPose{};
    std::vector<Mat4x4> finalBoneMatrices{};
    bool                poseValid = false;
};

struct AnimationLayerSample
{
    const AnimationClip*         clip = nullptr;
    f32                          weight = 1.0f;
    bool                         additive = false;
    const std::vector<i32>* boneMaskBoneIndices = nullptr;
};

struct AnimationPlayerComponent
{
    const AnimationClip* currentClip = nullptr;
    const AnimationClip* nextClip = nullptr;

    Asset::AssetID animationAssetId = Asset::AssetID::Invalid();

    i32  selectedClipIndex = 0;

    f32  currentTime = 0.0f;
    f32  nextClipTime = 0.0f;
    f32  speed = 1.0f;
    bool playing = true;

    f32  blendDuration = 0.0f;
    f32  blendTime = 0.0f;
    bool manualBlend = false;
    f32  manualBlendTargetAlpha = 0.0f;
    f32  manualBlendFadeDuration = 0.0f;

    bool debugFreezeBindPose = false;
    bool debugDrawSkeleton = false;
    i32  debugSoloBoneIndex = -1;

    // Optional runtime overlay layers applied after base clip blending.
    std::vector<AnimationLayerSample> layerSamples{};

    [[nodiscard]] bool IsBlending() const
    {
        return nextClip != nullptr && blendDuration > 0.0f;
    }

    [[nodiscard]] f32 BlendAlpha() const
    {
        if (!IsBlending())
        {
            return 0.0f;
        }

        const f32 alpha = std::clamp(blendTime / blendDuration, 0.0f, 1.0f);
        if (manualBlend)
        {
            return alpha;
        }

        // Ease state-transition crossfades without altering authored blend-tree weights.
        return alpha * alpha * (3.0f - (2.0f * alpha));
    }
};

enum class AnimatorParameterType : u8
{
    Float = 0,
    Int,
    Bool,
    Trigger,
};

struct AnimatorParameter
{
    std::string          name{};
    AnimatorParameterType type = AnimatorParameterType::Float;
    f32                  floatValue = 0.0f;
    i32                  intValue = 0;
    bool                 boolValue = false;
    bool                 triggerArmed = false;
};

enum class AnimatorConditionOp : u8
{
    Greater = 0,
    Less,
    Equal,
    NotEqual,
    True,
    False,
};

struct AnimatorCondition
{
    std::string        parameter{};
    AnimatorConditionOp op = AnimatorConditionOp::Equal;
    f32                floatValue = 0.0f;
    i32                intValue = 0;
    bool               boolValue = false;
};

enum class AnimatorBlendTreeType : u8
{
    DirectClip = 0,
    Blend1D,
    Blend2D,
};

struct AnimatorBlendTree1DPoint
{
    f32 threshold = 0.0f;
    Asset::AssetID animationAssetId = Asset::AssetID::Invalid();
    i32 clipIndex = -1;
};

struct AnimatorBlendTree2DPoint
{
    Vec2 position = Vec2::Zero();
    Asset::AssetID animationAssetId = Asset::AssetID::Invalid();
    i32  clipIndex = -1;
};

struct AnimatorBlendTree
{
    AnimatorBlendTreeType type = AnimatorBlendTreeType::DirectClip;

    Asset::AssetID clipAssetId = Asset::AssetID::Invalid();
    i32         clipIndex = -1;
    std::string parameterX{};
    std::string parameterY{};
    f32         blendFadeDuration = 0.15f;

    std::vector<AnimatorBlendTree1DPoint> points1D{};
    std::vector<AnimatorBlendTree2DPoint> points2D{};
};

struct AnimatorState
{
    std::string      name{};
    AnimatorBlendTree blendTree{};
    Asset::AssetID   motionGraphId = Asset::AssetID::Invalid();
    f32              speedMultiplier = 1.0f;
    bool             loop = true;
};

struct AnimatorTransition
{
    i32 fromStateIndex = -1;
    i32 toStateIndex = -1;

    f32  duration = 0.15f;
    bool hasExitTime = false;
    f32  exitTime = 0.0f;
    bool canInterrupt = false;

    std::vector<AnimatorCondition> conditions{};
};

struct AnimatorStateMachine
{
    std::vector<AnimatorState>      states{};
    std::vector<AnimatorTransition> transitions{};
    i32                             defaultStateIndex = 0;
};

struct ClipNode
{
    i32 clipIndex = -1;
    f32 playbackSpeed = 1.0f;
    bool loop = true;
};

struct StateMachineNode
{
    AnimatorStateMachine stateMachine{};
};

struct AnimationGraph
{
    std::vector<ClipNode> clipNodes{};
    std::vector<StateMachineNode> stateMachineNodes{};

    i32 rootClipNodeIndex = -1;
    i32 rootStateMachineNodeIndex = -1;

    [[nodiscard]] const ClipNode* GetRootClipNode() const
    {
        if (rootClipNodeIndex < 0 || static_cast<usize>(rootClipNodeIndex) >= clipNodes.size())
        {
            return nullptr;
        }

        return &clipNodes[static_cast<usize>(rootClipNodeIndex)];
    }

    [[nodiscard]] const StateMachineNode* GetRootStateMachineNode() const
    {
        if (rootStateMachineNodeIndex < 0
            || static_cast<usize>(rootStateMachineNodeIndex) >= stateMachineNodes.size())
        {
            return nullptr;
        }

        return &stateMachineNodes[static_cast<usize>(rootStateMachineNodeIndex)];
    }
};

struct OutputPoseNode
{
    static constexpr const char* kTypeName = "OutputPoseNode";

    Asset::AssetID nodeId = Asset::AssetID::Invalid();
    Asset::AssetID poseInputPinId = Asset::AssetID::Invalid();
};

struct PoseSourceNode
{
    static constexpr const char* kDirectClipTypeName = "DirectClipNode";
    static constexpr const char* kBlend1DTypeName = "Blend1DNode";
    static constexpr const char* kBlend2DTypeName = "Blend2DNode";

    Asset::AssetID    nodeId = Asset::AssetID::Invalid();
    Asset::AssetID    poseOutputPinId = Asset::AssetID::Invalid();
    std::string       name{};
    AnimatorBlendTree blendTree{};
};

struct StateGraphNode
{
    static constexpr const char* kTypeName = "StateGraphNode";

    Asset::AssetID       nodeId = Asset::AssetID::Invalid();
    Asset::AssetID       poseOutputPinId = Asset::AssetID::Invalid();
    Asset::AssetID       subGraphId = Asset::AssetID::Invalid();
    std::string          name{};
    AnimatorStateMachine stateMachine{};
};

struct AnimationGraphAsset
{
    GraphAsset                  graphAsset{};
    std::vector<OutputPoseNode> outputPoseNodes{};
    std::vector<PoseSourceNode> poseSourceNodes{};
    std::vector<StateGraphNode> stateGraphNodes{};

    [[nodiscard]] OutputPoseNode* FindOutputPoseNode(Asset::AssetID nodeId)
    {
        for (OutputPoseNode& node : outputPoseNodes)
        {
            if (node.nodeId == nodeId)
            {
                return &node;
            }
        }

        return nullptr;
    }

    [[nodiscard]] const OutputPoseNode* FindOutputPoseNode(Asset::AssetID nodeId) const
    {
        for (const OutputPoseNode& node : outputPoseNodes)
        {
            if (node.nodeId == nodeId)
            {
                return &node;
            }
        }

        return nullptr;
    }

    [[nodiscard]] StateGraphNode* FindStateGraphNode(Asset::AssetID nodeId)
    {
        for (StateGraphNode& node : stateGraphNodes)
        {
            if (node.nodeId == nodeId)
            {
                return &node;
            }
        }

        return nullptr;
    }

    [[nodiscard]] const StateGraphNode* FindStateGraphNode(Asset::AssetID nodeId) const
    {
        for (const StateGraphNode& node : stateGraphNodes)
        {
            if (node.nodeId == nodeId)
            {
                return &node;
            }
        }

        return nullptr;
    }

    [[nodiscard]] PoseSourceNode* FindPoseSourceNode(Asset::AssetID nodeId)
    {
        for (PoseSourceNode& node : poseSourceNodes)
        {
            if (node.nodeId == nodeId)
            {
                return &node;
            }
        }

        return nullptr;
    }

    [[nodiscard]] const PoseSourceNode* FindPoseSourceNode(Asset::AssetID nodeId) const
    {
        for (const PoseSourceNode& node : poseSourceNodes)
        {
            if (node.nodeId == nodeId)
            {
                return &node;
            }
        }

        return nullptr;
    }
};

[[nodiscard]] inline const char* PoseSourceNodeTypeName(AnimatorBlendTreeType type)
{
    switch (type)
    {
        case AnimatorBlendTreeType::DirectClip: return PoseSourceNode::kDirectClipTypeName;
        case AnimatorBlendTreeType::Blend1D: return PoseSourceNode::kBlend1DTypeName;
        case AnimatorBlendTreeType::Blend2D: return PoseSourceNode::kBlend2DTypeName;
        default: return PoseSourceNode::kDirectClipTypeName;
    }
}

[[nodiscard]] inline bool IsPoseSourceNodeType(const std::string& type)
{
    return type == PoseSourceNode::kDirectClipTypeName
        || type == PoseSourceNode::kBlend1DTypeName
        || type == PoseSourceNode::kBlend2DTypeName;
}

[[nodiscard]] inline AnimatorBlendTreeType PoseSourceBlendTreeTypeFromNodeType(const std::string& type)
{
    if (type == PoseSourceNode::kBlend1DTypeName)
    {
        return AnimatorBlendTreeType::Blend1D;
    }

    if (type == PoseSourceNode::kBlend2DTypeName)
    {
        return AnimatorBlendTreeType::Blend2D;
    }

    return AnimatorBlendTreeType::DirectClip;
}

struct AnimationGraphInstance
{
    GraphInstance graphInstance{};
};

[[nodiscard]] inline GraphNode BuildOutputPoseGraphNode(const OutputPoseNode& outputPoseNode)
{
    GraphNode graphNode{};
    graphNode.id = outputPoseNode.nodeId;
    graphNode.type = OutputPoseNode::kTypeName;
    graphNode.name = "Output Pose";
    graphNode.position = Vec2(640.0f, 180.0f);
    graphNode.size = Vec2(220.0f, 94.0f);
    graphNode.deletable = false;

    GraphPin inputPin{};
    inputPin.id = outputPoseNode.poseInputPinId;
    inputPin.name = "Pose";
    inputPin.direction = PinDirection::Input;
    inputPin.type = PinType::Pose;
    inputPin.nodeId = graphNode.id;
    graphNode.inputs.push_back(static_cast<GraphPin&&>(inputPin));

    return graphNode;
}

[[nodiscard]] inline GraphNode BuildStateGraphGraphNode(const StateGraphNode& stateGraphNode)
{
    GraphNode graphNode{};
    graphNode.id = stateGraphNode.nodeId;
    graphNode.type = StateGraphNode::kTypeName;
    graphNode.name = stateGraphNode.name.empty() ? "State Graph" : stateGraphNode.name;
    graphNode.position = Vec2(300.0f, 180.0f);
    graphNode.size = Vec2(240.0f, 94.0f);
    graphNode.subGraphId = stateGraphNode.subGraphId;

    GraphPin outputPin{};
    outputPin.id = stateGraphNode.poseOutputPinId;
    outputPin.name = "Pose";
    outputPin.direction = PinDirection::Output;
    outputPin.type = PinType::Pose;
    outputPin.nodeId = graphNode.id;
    graphNode.outputs.push_back(static_cast<GraphPin&&>(outputPin));

    return graphNode;
}

[[nodiscard]] inline GraphNode BuildPoseSourceGraphNode(const PoseSourceNode& poseSourceNode)
{
    GraphNode graphNode{};
    graphNode.id = poseSourceNode.nodeId;
    graphNode.type = PoseSourceNodeTypeName(poseSourceNode.blendTree.type);
    graphNode.name = poseSourceNode.name.empty() ? "State" : poseSourceNode.name;
    graphNode.position = Vec2(300.0f, 180.0f);
    graphNode.size = Vec2(240.0f, 94.0f);

    GraphPin outputPin{};
    outputPin.id = poseSourceNode.poseOutputPinId;
    outputPin.name = "Pose";
    outputPin.direction = PinDirection::Output;
    outputPin.type = PinType::Pose;
    outputPin.nodeId = graphNode.id;
    graphNode.outputs.push_back(static_cast<GraphPin&&>(outputPin));

    return graphNode;
}

[[nodiscard]] inline AnimationGraphAsset CreateDefaultAnimationGraphAsset()
{
    AnimationGraphAsset asset{};

    NodeGraph mainGraph{};
    mainGraph.id = GenerateGraphId();
    mainGraph.name = "Main Graph";

    OutputPoseNode outputPoseNode{};
    outputPoseNode.nodeId = GenerateGraphId();
    outputPoseNode.poseInputPinId = GenerateGraphId();
    mainGraph.nodes.push_back(BuildOutputPoseGraphNode(outputPoseNode));

    asset.graphAsset.rootGraphId = mainGraph.id;
    asset.graphAsset.graphs.push_back(static_cast<NodeGraph&&>(mainGraph));
    asset.outputPoseNodes.push_back(static_cast<OutputPoseNode&&>(outputPoseNode));

    return asset;
}

[[nodiscard]] inline bool SampleAnimationClipPose(
    const AnimationClip& clip,
    const Skeleton& skeleton,
    f32 timeSeconds,
    Pose& outPose)
{
    if (skeleton.BoneCount() == 0)
    {
        outPose.localBones.clear();
        return false;
    }

    outPose.ResizeForSkeleton(skeleton);
    for (u32 boneIndex = 0; boneIndex < skeleton.BoneCount(); ++boneIndex)
    {
        if (boneIndex < clip.perBone.size())
        {
            outPose.localBones[static_cast<usize>(boneIndex)] =
                clip.SampleBoneLocalPose(boneIndex, timeSeconds, &skeleton);
        }
        else
        {
            outPose.localBones[static_cast<usize>(boneIndex)] = skeleton.bones[static_cast<usize>(boneIndex)].bindLocalTransform;
        }
    }

    return true;
}

struct AnimationGraphEvaluateContext
{
    const Skeleton* skeleton = nullptr;
    const std::vector<const AnimationClip*>* clipLibrary = nullptr;
    f32 sampleTimeSeconds = 0.0f;
    i32 stateMachineStateIndex = -1;
    f32 blendParameterX = 0.0f;
    f32 blendParameterY = 0.0f;
};

[[nodiscard]] inline bool EvaluateClipNodePose(
    const ClipNode& clipNode,
    const AnimationGraphEvaluateContext& context,
    Pose& outPose)
{
    if (context.skeleton == nullptr || context.clipLibrary == nullptr)
    {
        return false;
    }

    if (clipNode.clipIndex < 0 || static_cast<usize>(clipNode.clipIndex) >= context.clipLibrary->size())
    {
        return false;
    }

    const AnimationClip* clip = (*context.clipLibrary)[static_cast<usize>(clipNode.clipIndex)];
    if (clip == nullptr)
    {
        return false;
    }

    AnimationClip sampledClip = *clip;
    sampledClip.loop = clipNode.loop;

    return SampleAnimationClipPose(
        sampledClip,
        *context.skeleton,
        context.sampleTimeSeconds * std::max(clipNode.playbackSpeed, 0.0f),
        outPose);
}

[[nodiscard]] inline bool EvaluateStateMachineNodePose(
    const StateMachineNode& stateMachineNode,
    const AnimationGraphEvaluateContext& context,
    Pose& outPose)
{
    if (stateMachineNode.stateMachine.states.empty() || context.clipLibrary == nullptr)
    {
        return false;
    }

    i32 stateIndex = stateMachineNode.stateMachine.defaultStateIndex;
    if (context.stateMachineStateIndex >= 0)
    {
        stateIndex = context.stateMachineStateIndex;
    }
    stateIndex = std::clamp(stateIndex, 0, static_cast<i32>(stateMachineNode.stateMachine.states.size()) - 1);

    const AnimatorState& state = stateMachineNode.stateMachine.states[static_cast<usize>(stateIndex)];
    i32 clipIndex = state.blendTree.clipIndex;

    if (state.blendTree.type == AnimatorBlendTreeType::Blend1D && !state.blendTree.points1D.empty())
    {
        f32 bestDistance = std::numeric_limits<f32>::max();
        for (const AnimatorBlendTree1DPoint& point : state.blendTree.points1D)
        {
            const f32 distance = std::abs(point.threshold - context.blendParameterX);
            if (distance < bestDistance)
            {
                bestDistance = distance;
                clipIndex = point.clipIndex;
            }
        }
    }
    else if (state.blendTree.type == AnimatorBlendTreeType::Blend2D && !state.blendTree.points2D.empty())
    {
        const Vec2 sample(context.blendParameterX, context.blendParameterY);
        f32 bestDistanceSqr = std::numeric_limits<f32>::max();
        for (const AnimatorBlendTree2DPoint& point : state.blendTree.points2D)
        {
            const f32 distanceSqr = sample.DistanceSquared(point.position);
            if (distanceSqr < bestDistanceSqr)
            {
                bestDistanceSqr = distanceSqr;
                clipIndex = point.clipIndex;
            }
        }
    }

    ClipNode clipNode{};
    clipNode.clipIndex = clipIndex;
    clipNode.playbackSpeed = std::max(state.speedMultiplier, 0.0f);
    clipNode.loop = state.loop;
    return EvaluateClipNodePose(clipNode, context, outPose);
}

[[nodiscard]] inline bool EvaluateAnimationGraphPose(
    const AnimationGraph& graph,
    const AnimationGraphEvaluateContext& context,
    Pose& outPose)
{
    if (const StateMachineNode* stateMachineNode = graph.GetRootStateMachineNode())
    {
        return EvaluateStateMachineNodePose(*stateMachineNode, context, outPose);
    }

    if (const ClipNode* clipNode = graph.GetRootClipNode())
    {
        return EvaluateClipNodePose(*clipNode, context, outPose);
    }

    return false;
}

struct AnimatorParameterLookupEntry
{
    u64 nameHash = 0ull;
    i32 parameterIndex = -1;
};

struct AnimatorLayer
{
    std::string      name{};
    i32              clipIndex = -1;
    f32              weight = 1.0f;
    bool             additive = false;
    bool             enabled = false;
    std::vector<i32> boneMaskBoneIndices{};
};

struct AnimatorCompiledLayer
{
    i32              clipIndex = -1;
    f32              weight = 1.0f;
    bool             additive = false;
    bool             enabled = false;
    std::vector<i32> boneMaskBoneIndices{};
};

struct AnimatorCompiledCondition
{
    i32                parameterIndex = -1;
    AnimatorConditionOp op = AnimatorConditionOp::Equal;
    f32                floatValue = 0.0f;
    i32                intValue = 0;
    bool               boolValue = false;
};

struct AnimatorCompiledTransition
{
    i32 fromStateIndex = -1;
    i32 toStateIndex = -1;

    f32  duration = 0.15f;
    bool hasExitTime = false;
    f32  exitTime = 0.0f;
    bool canInterrupt = false;

    std::vector<AnimatorCompiledCondition> conditions{};
};

struct AnimatorCompiledBlendTree
{
    AnimatorBlendTreeType type = AnimatorBlendTreeType::DirectClip;

    i32 clipIndex = -1;
    i32 parameterXIndex = -1;
    i32 parameterYIndex = -1;
    f32 blendFadeDuration = 0.15f;

    std::vector<AnimatorBlendTree1DPoint> points1D{};
    std::vector<AnimatorBlendTree2DPoint> points2D{};

    // 2D runtime cache: per-point clip slot mapping and unique clip list.
    std::vector<i32> pointToUniqueClip2D{};
    std::vector<i32> uniqueClipIndices2D{};
    mutable std::vector<f32> uniqueClipWeights2DScratch{};
};

struct AnimatorCompiledState
{
    AnimatorCompiledBlendTree blendTree{};
    Asset::AssetID            motionGraphId = Asset::AssetID::Invalid();
    f32                       speedMultiplier = 1.0f;
    bool                      loop = true;
};

struct AnimatorCompiledStateMachine
{
    std::vector<AnimatorCompiledState>      states{};
    std::vector<AnimatorCompiledTransition> transitions{};
    i32                                     defaultStateIndex = 0;
};

struct AnimatorStateGraphRuntimeInstance
{
    Asset::AssetID             nodeId = Asset::AssetID::Invalid();
    AnimatorCompiledStateMachine compiledStateMachine{};
    u64                        compiledStateMachineLayoutHash = 0ull;
    u64                        lastEvaluationGeneration = 0ull;

    i32  currentStateIndex = -1;
    i32  sourceStateIndex = -1;
    i32  targetStateIndex = -1;
    f32  stateTime = 0.0f;
    f32  transitionTime = 0.0f;
    f32  transitionDuration = 0.0f;
    bool transitioning = false;
    bool initialized = false;
};

struct AnimatorComponent
{
    AnimationGraphAsset graphAsset = CreateDefaultAnimationGraphAsset();
    AnimationGraphInstance graphInstance{};

    AnimationGraph graph{};
    AnimatorStateMachine stateMachine{};
    std::vector<AnimatorParameter> parameters{};
    std::vector<AnimatorLayer>     layers{};

    // Optional authored controller asset reference for external graph ownership.
    Asset::AssetID                 controllerAssetId{};

    // Runtime-only cache for fast parameter name resolution.
    mutable std::vector<AnimatorParameterLookupEntry> parameterLookup{};
    mutable u64                                       parameterLookupLayoutHash = 0ull;

    // Runtime-only compiled graph cache with resolved parameter indices.
    mutable AnimatorCompiledStateMachine compiledStateMachine{};
    mutable u64                          compiledStateMachineLayoutHash = 0ull;
    mutable std::vector<AnimatorCompiledLayer> compiledLayers{};
    std::vector<AnimatorStateGraphRuntimeInstance> stateGraphRuntimeInstances{};
    u64                                             runtimeEvaluationGeneration = 0ull;

    // Clip pointers are authored by mesh/asset integration code each frame.
    std::vector<const AnimationClip*> clipLibrary{};

    i32  currentStateIndex = -1;
    i32  sourceStateIndex = -1;
    i32  targetStateIndex = -1;
    f32  stateTime = 0.0f;
    f32  transitionTime = 0.0f;
    f32  transitionDuration = 0.0f;
    bool transitioning = false;
    bool initialized = false;
};

} // namespace Genesis::Scene
