#pragma once

/// @file SkeletalAnimationGlm.h
/// @brief Minimal GLM-based skeletal animation sampling and skinning helpers.

#include <Genesis/Scene/SkeletalAnimationComponent.h>

#include <algorithm>
#include <vector>

namespace Genesis::Scene
{

struct GlmBoneTransform
{
    glm::vec3 translation = glm::vec3(0.0f);
    glm::quat rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    glm::vec3 scale = glm::vec3(1.0f);
};

namespace Detail
{

[[nodiscard]] inline glm::vec3 SampleVec3Track(
    const std::vector<Vec3Keyframe>& keys,
    f32 sampleTime,
    const glm::vec3& defaultValue)
{
    if (keys.empty())
    {
        return defaultValue;
    }

    if (keys.size() == 1 || sampleTime <= keys.front().time)
    {
        return keys.front().value.Glm();
    }

    if (sampleTime >= keys.back().time)
    {
        return keys.back().value.Glm();
    }

    for (usize i = 0; i + 1 < keys.size(); ++i)
    {
        const Vec3Keyframe& a = keys[i];
        const Vec3Keyframe& b = keys[i + 1];
        if (sampleTime >= a.time && sampleTime <= b.time)
        {
            const f32 span = std::max(b.time - a.time, 1e-6f);
            const f32 alpha = std::clamp((sampleTime - a.time) / span, 0.0f, 1.0f);
            return glm::mix(a.value.Glm(), b.value.Glm(), alpha);
        }
    }

    return keys.back().value.Glm();
}

[[nodiscard]] inline glm::quat SampleQuatTrack(
    const std::vector<QuatKeyframe>& keys,
    f32 sampleTime,
    const glm::quat& defaultValue)
{
    if (keys.empty())
    {
        return glm::normalize(defaultValue);
    }

    if (keys.size() == 1 || sampleTime <= keys.front().time)
    {
        return glm::normalize(keys.front().value.Glm());
    }

    if (sampleTime >= keys.back().time)
    {
        return glm::normalize(keys.back().value.Glm());
    }

    for (usize i = 0; i + 1 < keys.size(); ++i)
    {
        const QuatKeyframe& a = keys[i];
        const QuatKeyframe& b = keys[i + 1];
        if (sampleTime >= a.time && sampleTime <= b.time)
        {
            const f32 span = std::max(b.time - a.time, 1e-6f);
            const f32 alpha = std::clamp((sampleTime - a.time) / span, 0.0f, 1.0f);

            glm::quat qa = glm::normalize(a.value.Glm());
            glm::quat qb = glm::normalize(b.value.Glm());
            if (glm::dot(qa, qb) < 0.0f)
            {
                qb = -qb;
            }

            return glm::normalize(glm::slerp(qa, qb, alpha));
        }
    }

    return glm::normalize(keys.back().value.Glm());
}

[[nodiscard]] inline glm::mat4 ComposeTRS(const GlmBoneTransform& transform)
{
    return glm::translate(glm::mat4(1.0f), transform.translation)
         * glm::mat4_cast(transform.rotation)
         * glm::scale(glm::mat4(1.0f), transform.scale);
}

inline void ResolveGlobalBoneRecursive(
    usize boneIndex,
    const Skeleton& skeleton,
    const std::vector<glm::mat4>& localPose,
    std::vector<glm::mat4>& globalPose,
    std::vector<u8>& resolveState)
{
    if (resolveState[boneIndex] == 2u)
    {
        return;
    }

    if (resolveState[boneIndex] == 1u)
    {
        globalPose[boneIndex] = localPose[boneIndex];
        resolveState[boneIndex] = 2u;
        return;
    }

    resolveState[boneIndex] = 1u;

    const SkeletonBone& bone = skeleton.bones[boneIndex];
    if (bone.parentIndex >= 0 && static_cast<usize>(bone.parentIndex) < skeleton.bones.size())
    {
        const usize parentIndex = static_cast<usize>(bone.parentIndex);
        ResolveGlobalBoneRecursive(parentIndex, skeleton, localPose, globalPose, resolveState);
        globalPose[boneIndex] = globalPose[parentIndex] * localPose[boneIndex];
    }
    else
    {
        globalPose[boneIndex] = localPose[boneIndex];
    }

    resolveState[boneIndex] = 2u;
}

} // namespace Detail

[[nodiscard]] inline std::vector<GlmBoneTransform> SampleAnimationLocalTransformsGlm(
    const Skeleton& skeleton,
    const AnimationClip& clip,
    f32 timeSeconds)
{
    const usize boneCount = skeleton.bones.size();
    std::vector<GlmBoneTransform> localTransforms(boneCount);
    if (boneCount == 0)
    {
        return localTransforms;
    }

    const f32 sampleTime = clip.WrapTime(timeSeconds);

    for (usize boneIndex = 0; boneIndex < boneCount; ++boneIndex)
    {
        const SkeletonBone& bone = skeleton.bones[boneIndex];

        GlmBoneTransform transform{};
        transform.translation = bone.bindLocalTransform.translation.Glm();
        transform.rotation = glm::normalize(bone.bindLocalTransform.rotation.Glm());
        transform.scale = bone.bindLocalTransform.scale.Glm();

        if (boneIndex < clip.perBone.size())
        {
            const BoneAnimation& track = clip.perBone[boneIndex];
            transform.translation = Detail::SampleVec3Track(track.translations, sampleTime, transform.translation);
            transform.rotation = Detail::SampleQuatTrack(track.rotations, sampleTime, transform.rotation);
            transform.scale = Detail::SampleVec3Track(track.scales, sampleTime, transform.scale);
        }

        localTransforms[boneIndex] = transform;
    }

    return localTransforms;
}

[[nodiscard]] inline std::vector<glm::mat4> BuildLocalPoseMatricesGlm(
    const std::vector<GlmBoneTransform>& localTransforms)
{
    std::vector<glm::mat4> localPose(localTransforms.size(), glm::mat4(1.0f));
    for (usize boneIndex = 0; boneIndex < localTransforms.size(); ++boneIndex)
    {
        localPose[boneIndex] = Detail::ComposeTRS(localTransforms[boneIndex]);
    }

    return localPose;
}

[[nodiscard]] inline std::vector<glm::mat4> BuildGlobalPoseMatricesGlm(
    const Skeleton& skeleton,
    const std::vector<glm::mat4>& localPose)
{
    const usize boneCount = skeleton.bones.size();
    std::vector<glm::mat4> globalPose(boneCount, glm::mat4(1.0f));
    if (boneCount == 0 || localPose.size() != boneCount)
    {
        return globalPose;
    }

    std::vector<u8> resolveState(boneCount, 0u);
    for (usize boneIndex = 0; boneIndex < boneCount; ++boneIndex)
    {
        Detail::ResolveGlobalBoneRecursive(boneIndex, skeleton, localPose, globalPose, resolveState);
    }

    return globalPose;
}

[[nodiscard]] inline std::vector<glm::mat4> BuildFinalSkinningMatricesGlm(
    const Skeleton& skeleton,
    const std::vector<glm::mat4>& globalPose)
{
    const usize boneCount = skeleton.bones.size();
    std::vector<glm::mat4> finalMatrices(boneCount, glm::mat4(1.0f));
    if (boneCount == 0 || globalPose.size() != boneCount)
    {
        return finalMatrices;
    }

    for (usize boneIndex = 0; boneIndex < boneCount; ++boneIndex)
    {
        finalMatrices[boneIndex] = globalPose[boneIndex] * skeleton.bones[boneIndex].inverseBindPose.Glm();
    }

    return finalMatrices;
}

[[nodiscard]] inline std::vector<glm::mat4> EvaluateSkinningMatricesGlm(
    const Skeleton& skeleton,
    const AnimationClip& clip,
    f32 timeSeconds)
{
    const std::vector<GlmBoneTransform> localTransforms =
        SampleAnimationLocalTransformsGlm(skeleton, clip, timeSeconds);
    const std::vector<glm::mat4> localPose = BuildLocalPoseMatricesGlm(localTransforms);
    const std::vector<glm::mat4> globalPose = BuildGlobalPoseMatricesGlm(skeleton, localPose);
    return BuildFinalSkinningMatricesGlm(skeleton, globalPose);
}

} // namespace Genesis::Scene
