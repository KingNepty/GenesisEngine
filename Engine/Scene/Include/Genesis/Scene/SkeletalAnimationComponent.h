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

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace Genesis::Scene
{

struct SkeletonBone
{
    std::string name{};
    i32         parentIndex = -1;
    Mat4x4      inverseBindPose = Mat4x4::Identity();
};

struct Skeleton
{
    std::vector<SkeletonBone> bones{};

    [[nodiscard]] u32 BoneCount() const
    {
        return static_cast<u32>(bones.size());
    }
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
    std::string                name{};
    f32                        duration = 0.0f;
    bool                       loop = true;
    std::vector<BoneAnimation> perBone{};
};

struct SkeletalMeshComponent
{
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

    i32  selectedClipIndex = 0;

    f32  currentTime = 0.0f;
    f32  speed = 1.0f;
    bool playing = true;

    f32  blendDuration = 0.0f;
    f32  blendTime = 0.0f;
    bool manualBlend = false;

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

        return std::clamp(blendTime / blendDuration, 0.0f, 1.0f);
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
    i32 clipIndex = -1;
};

struct AnimatorBlendTree2DPoint
{
    Vec2 position = Vec2::Zero();
    i32  clipIndex = -1;
};

struct AnimatorBlendTree
{
    AnimatorBlendTreeType type = AnimatorBlendTreeType::DirectClip;

    i32         clipIndex = -1;
    std::string parameterX{};
    std::string parameterY{};

    std::vector<AnimatorBlendTree1DPoint> points1D{};
    std::vector<AnimatorBlendTree2DPoint> points2D{};
};

struct AnimatorState
{
    std::string      name{};
    AnimatorBlendTree blendTree{};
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
    f32                       speedMultiplier = 1.0f;
    bool                      loop = true;
};

struct AnimatorCompiledStateMachine
{
    std::vector<AnimatorCompiledState>      states{};
    std::vector<AnimatorCompiledTransition> transitions{};
    i32                                     defaultStateIndex = 0;
};

struct AnimatorComponent
{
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
