/// @file AnimationSystem.cpp
/// @brief Skeletal animation clip sampling and final pose matrix evaluation.

#include <Genesis/Scene/AnimationSystem.h>

#include <Genesis/Core/Log/Log.h>
#include <Genesis/ECS/CommandBuffer.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/Scene/ActiveComponent.h>
#include <Genesis/Scene/SkeletalAnimationComponent.h>

#include <algorithm>
#include <cmath>

namespace Genesis::Scene
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Core;

struct BoneSample
{
    Vec3 translation = Vec3::Zero();
    Quat rotation = Quat::Identity();
    Vec3 scale = Vec3::One();
};

[[nodiscard]] static bool BoneIncludedInMask(const std::vector<i32>* maskBoneIndices, u32 boneIndex)
{
    if (maskBoneIndices == nullptr || maskBoneIndices->empty())
    {
        return true;
    }

    return std::binary_search(
        maskBoneIndices->begin(),
        maskBoneIndices->end(),
        static_cast<i32>(boneIndex));
}

[[nodiscard]] static f32 WrapTime(f32 time, f32 duration, bool loop)
{
    if (duration <= 0.0f)
    {
        return 0.0f;
    }

    if (loop)
    {
        const f32 wrapped = std::fmod(time, duration);
        return wrapped < 0.0f ? (wrapped + duration) : wrapped;
    }

    return std::clamp(time, 0.0f, duration);
}

[[nodiscard]] static BoneSample SampleBone(
    const AnimationClip& clip,
    const Skeleton& skeleton,
    u32 boneIndex,
    f32 time)
{
    BoneSample sample{};
    BoneTransform localPose{};

    if (boneIndex < clip.perBone.size())
    {
        localPose = clip.SampleBoneLocalPose(boneIndex, time, &skeleton);
    }
    else if (boneIndex < skeleton.BoneCount())
    {
        localPose = skeleton.bones[boneIndex].bindLocalTransform;
    }
    else
    {
        return sample;
    }

    sample.translation = localPose.translation;
    sample.rotation = localPose.rotation;
    sample.scale = localPose.scale;
    return sample;
}

} // namespace

AnimationSystem::AnimationSystem()
{
    SetName("AnimationSystem");

    DeclareRead<SkeletalMeshComponent>();
    DeclareWrite<SkeletalPoseComponent>();
    DeclareWrite<AnimationPlayerComponent>();
}

void AnimationSystem::Initialize()
{
    GEN_LOG_INFO(kLogCategory, "[AnimationSystem] Initialized");
}

void AnimationSystem::Shutdown()
{
    GEN_LOG_INFO(kLogCategory, "[AnimationSystem] Shutdown");
}

void AnimationSystem::Update(
    f32 deltaTime,
    ECS::Registry& registry,
    [[maybe_unused]] ECS::CommandBuffer& commandBuffer)
{
    ECS::Query<
        ECS::Read<SkeletalMeshComponent>,
        ECS::Write<SkeletalPoseComponent>,
        ECS::Write<AnimationPlayerComponent>> query(registry);

    query.ForEachWithEntity([deltaTime, &registry](
        ECS::Entity entity,
        const SkeletalMeshComponent& mesh,
        SkeletalPoseComponent& pose,
        AnimationPlayerComponent& player)
    {
        if (!Scene::IsEntityActiveInHierarchy(entity, registry))
        {
            return;
        }

        if (!mesh.IsValid())
        {
            pose.poseValid = false;
            return;
        }

        const Skeleton& skeleton = *mesh.skeleton;
        const u32 boneCount = skeleton.BoneCount();
        if (boneCount == 0)
        {
            pose.poseValid = false;
            return;
        }

        pose.localPose.resize(boneCount, Mat4x4::Identity());
        pose.globalPose.resize(boneCount, Mat4x4::Identity());
        pose.finalBoneMatrices.resize(boneCount, Mat4x4::Identity());

        const bool freezeBindPose = player.debugFreezeBindPose;

        if (!freezeBindPose && player.playing && player.currentClip != nullptr)
        {
            player.currentTime += deltaTime * player.speed;
            player.currentTime = WrapTime(
                player.currentTime,
                std::max(player.currentClip->duration, 0.0f),
                player.currentClip->loop);

            if (player.IsBlending())
            {
                if (!player.manualBlend)
                {
                    if (player.nextClip != nullptr)
                    {
                        player.nextClipTime += deltaTime * player.speed;
                        player.nextClipTime = WrapTime(
                            player.nextClipTime,
                            std::max(player.nextClip->duration, 0.0f),
                            player.nextClip->loop);
                    }

                    player.blendTime += deltaTime;
                    if (player.blendTime >= player.blendDuration)
                    {
                        player.currentClip = player.nextClip;
                        player.nextClip = nullptr;
                        player.currentTime = player.nextClipTime;
                        player.nextClipTime = 0.0f;
                        player.blendTime = 0.0f;
                        player.blendDuration = 0.0f;
                    }
                }
                else
                {
                    const f32 targetAlpha = std::clamp(player.manualBlendTargetAlpha, 0.0f, 1.0f);
                    if (player.manualBlendFadeDuration <= 1e-6f)
                    {
                        player.blendTime = targetAlpha;
                    }
                    else
                    {
                        const f32 currentAlpha = std::clamp(player.blendTime, 0.0f, 1.0f);
                        const f32 maxDelta = deltaTime / player.manualBlendFadeDuration;
                        if (targetAlpha > currentAlpha)
                        {
                            player.blendTime = std::min(currentAlpha + maxDelta, targetAlpha);
                        }
                        else
                        {
                            player.blendTime = std::max(currentAlpha - maxDelta, targetAlpha);
                        }
                    }
                }
            }
        }

        const AnimationClip* clipA = freezeBindPose ? nullptr : player.currentClip;
        const f32 timeA = (clipA != nullptr)
            ? WrapTime(player.currentTime, std::max(clipA->duration, 0.0f), clipA->loop)
            : 0.0f;
        const bool blending = !freezeBindPose && player.nextClip != nullptr && player.blendDuration > 0.0f;
        const f32 blendAlpha = blending ? player.BlendAlpha() : 0.0f;

        const AnimationClip* clipB = blending ? player.nextClip : nullptr;
        const f32 timeB = (clipB != nullptr)
            ? (player.manualBlend
                ? WrapTime(player.currentTime, std::max(clipB->duration, 0.0f), clipB->loop)
                : WrapTime(player.nextClipTime, std::max(clipB->duration, 0.0f), clipB->loop))
            : 0.0f;

        const bool hasLayerSamples = !freezeBindPose && !player.layerSamples.empty();
        const bool isolateSingleBone = !freezeBindPose
            && player.debugSoloBoneIndex >= 0
            && static_cast<u32>(player.debugSoloBoneIndex) < boneCount;

        for (u32 boneIndex = 0; boneIndex < boneCount; ++boneIndex)
        {
            const SkeletonBone& bone = skeleton.bones[boneIndex];
            BoneTransform localPose = bone.bindLocalTransform;

            if (!freezeBindPose && clipA != nullptr)
            {
                BoneSample a = SampleBone(*clipA, skeleton, boneIndex, timeA);
                BoneSample blended = a;

                if (blending && clipB != nullptr)
                {
                    const BoneSample b = SampleBone(*clipB, skeleton, boneIndex, timeB);
                    blended.translation = Vec3::Lerp(a.translation, b.translation, blendAlpha);
                    blended.rotation = Quat::Slerp(a.rotation, b.rotation, blendAlpha).Normalized();
                    blended.scale = Vec3::Lerp(a.scale, b.scale, blendAlpha);
                }

                if (hasLayerSamples)
                {
                    for (const AnimationLayerSample& layerSample : player.layerSamples)
                    {
                        if (layerSample.clip == nullptr || layerSample.weight <= 0.0f)
                        {
                            continue;
                        }

                        if (!BoneIncludedInMask(layerSample.boneMaskBoneIndices, boneIndex))
                        {
                            continue;
                        }

                        const f32 layerWeight = std::clamp(layerSample.weight, 0.0f, 1.0f);
                        const f32 layerTime = WrapTime(
                            player.currentTime,
                            std::max(layerSample.clip->duration, 0.0f),
                            layerSample.clip->loop);
                        const BoneSample layerBone = SampleBone(*layerSample.clip, skeleton, boneIndex, layerTime);

                        if (layerSample.additive)
                        {
                            blended.translation += layerBone.translation * layerWeight;
                            const Quat additiveRotation =
                                Quat::Slerp(Quat::Identity(), layerBone.rotation, layerWeight).Normalized();
                            blended.rotation = Quat(blended.rotation * additiveRotation).Normalized();
                            blended.scale += (layerBone.scale - Vec3::One()) * layerWeight;
                        }
                        else
                        {
                            blended.translation = Vec3::Lerp(blended.translation, layerBone.translation, layerWeight);
                            blended.rotation = Quat::Slerp(blended.rotation, layerBone.rotation, layerWeight).Normalized();
                            blended.scale = Vec3::Lerp(blended.scale, layerBone.scale, layerWeight);
                        }
                    }
                }

                if (!isolateSingleBone || static_cast<i32>(boneIndex) == player.debugSoloBoneIndex)
                {
                    localPose.translation = blended.translation;
                    localPose.rotation = blended.rotation.Normalized();
                    localPose.scale = blended.scale;
                }
            }

            pose.localPose[boneIndex] = Mat4x4::TRS(
                localPose.translation,
                localPose.rotation.Normalized(),
                localPose.scale);
        }

        for (u32 boneIndex = 0; boneIndex < boneCount; ++boneIndex)
        {
            const SkeletonBone& bone = skeleton.bones[boneIndex];
            if (bone.parentIndex >= 0 && static_cast<u32>(bone.parentIndex) < boneCount)
            {
                pose.globalPose[boneIndex] = Mat4x4(
                    pose.globalPose[static_cast<u32>(bone.parentIndex)] * pose.localPose[boneIndex]);
            }
            else
            {
                pose.globalPose[boneIndex] = pose.localPose[boneIndex];
            }

            pose.finalBoneMatrices[boneIndex] = Mat4x4(
                pose.globalPose[boneIndex] * bone.inverseBindPose);
        }

        pose.poseValid = true;
    });
}

} // namespace Genesis::Scene
