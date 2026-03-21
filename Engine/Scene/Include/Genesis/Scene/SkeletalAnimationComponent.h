#pragma once

/// @file SkeletalAnimationComponent.h
/// @brief Skeletal animation data structures and ECS components.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/Mat4x4.h>
#include <Genesis/Core/Math/Quat.h>
#include <Genesis/Core/Math/Vec2.h>
#include <Genesis/Core/Math/Vec3.h>
#include <Genesis/Core/Math/Vec4.h>

#include <algorithm>
#include <string>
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

} // namespace Genesis::Scene
