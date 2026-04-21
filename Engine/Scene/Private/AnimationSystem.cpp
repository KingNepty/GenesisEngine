/// @file AnimationSystem.cpp
/// @brief Skeletal animation clip sampling and final pose matrix evaluation.

#include <Genesis/Scene/AnimationSystem.h>

#include <Genesis/Core/Log/Log.h>
#include <Genesis/ECS/CommandBuffer.h>
#include <Genesis/ECS/Query.h>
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

[[nodiscard]] static Vec3 SampleVec3Track(const std::vector<Vec3Keyframe>& keys, f32 t, Vec3 defaultValue)
{
    if (keys.empty())
    {
        return defaultValue;
    }

    if (keys.size() == 1 || t <= keys.front().time)
    {
        return keys.front().value;
    }

    if (t >= keys.back().time)
    {
        return keys.back().value;
    }

    for (usize i = 0; i + 1 < keys.size(); ++i)
    {
        const Vec3Keyframe& a = keys[i];
        const Vec3Keyframe& b = keys[i + 1];
        if (t >= a.time && t <= b.time)
        {
            const f32 span = std::max(b.time - a.time, 1e-6f);
            const f32 alpha = std::clamp((t - a.time) / span, 0.0f, 1.0f);
            return Vec3::Lerp(a.value, b.value, alpha);
        }
    }

    return keys.back().value;
}

[[nodiscard]] static Quat SampleQuatTrack(const std::vector<QuatKeyframe>& keys, f32 t, Quat defaultValue)
{
    if (keys.empty())
    {
        return defaultValue;
    }

    if (keys.size() == 1 || t <= keys.front().time)
    {
        return keys.front().value;
    }

    if (t >= keys.back().time)
    {
        return keys.back().value;
    }

    for (usize i = 0; i + 1 < keys.size(); ++i)
    {
        const QuatKeyframe& a = keys[i];
        const QuatKeyframe& b = keys[i + 1];
        if (t >= a.time && t <= b.time)
        {
            const f32 span = std::max(b.time - a.time, 1e-6f);
            const f32 alpha = std::clamp((t - a.time) / span, 0.0f, 1.0f);
            return Quat::Slerp(a.value, b.value, alpha);
        }
    }

    return keys.back().value;
}

[[nodiscard]] static BoneSample SampleBone(const AnimationClip& clip, u32 boneIndex, f32 time)
{
    BoneSample sample{};
    if (boneIndex >= clip.perBone.size())
    {
        return sample;
    }

    const BoneAnimation& track = clip.perBone[boneIndex];
    sample.translation = SampleVec3Track(track.translations, time, Vec3::Zero());
    sample.rotation = SampleQuatTrack(track.rotations, time, Quat::Identity());
    sample.scale = SampleVec3Track(track.scales, time, Vec3::One());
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

    query.ForEach([deltaTime](
        const SkeletalMeshComponent& mesh,
        SkeletalPoseComponent& pose,
        AnimationPlayerComponent& player)
    {
        if (!mesh.IsValid() || player.currentClip == nullptr)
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

        if (player.playing)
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
                    player.blendTime += deltaTime;
                    if (player.blendTime >= player.blendDuration)
                    {
                        player.currentClip = player.nextClip;
                        player.nextClip = nullptr;
                        player.currentTime = 0.0f;
                        player.blendTime = 0.0f;
                        player.blendDuration = 0.0f;
                    }
                }
                else
                {
                    player.blendTime = std::clamp(player.blendTime, 0.0f, std::max(player.blendDuration, 0.0f));
                }
            }
        }

        const AnimationClip& clipA = *player.currentClip;
        const f32 timeA = WrapTime(player.currentTime, std::max(clipA.duration, 0.0f), clipA.loop);
        const bool blending = player.nextClip != nullptr && player.blendDuration > 0.0f;
        const f32 blendAlpha = blending ? player.BlendAlpha() : 0.0f;

        const AnimationClip* clipB = player.nextClip;
        const f32 timeB = blending
            ? WrapTime(player.currentTime, std::max(clipB->duration, 0.0f), clipB->loop)
            : 0.0f;

        const bool hasLayerSamples = !player.layerSamples.empty();

        for (u32 boneIndex = 0; boneIndex < boneCount; ++boneIndex)
        {
            BoneSample a = SampleBone(clipA, boneIndex, timeA);
            BoneSample blended = a;

            if (blending)
            {
                const BoneSample b = SampleBone(*clipB, boneIndex, timeB);
                blended.translation = Vec3::Lerp(a.translation, b.translation, blendAlpha);
                blended.rotation = Quat::Slerp(a.rotation, b.rotation, blendAlpha);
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
                    const BoneSample layerBone = SampleBone(*layerSample.clip, boneIndex, layerTime);

                    if (layerSample.additive)
                    {
                        blended.translation += layerBone.translation * layerWeight;
                        const Quat additiveRotation = Quat::Slerp(Quat::Identity(), layerBone.rotation, layerWeight);
                        blended.rotation = Quat(blended.rotation * additiveRotation);
                        blended.scale += (layerBone.scale - Vec3::One()) * layerWeight;
                    }
                    else
                    {
                        blended.translation = Vec3::Lerp(blended.translation, layerBone.translation, layerWeight);
                        blended.rotation = Quat::Slerp(blended.rotation, layerBone.rotation, layerWeight);
                        blended.scale = Vec3::Lerp(blended.scale, layerBone.scale, layerWeight);
                    }
                }
            }

            pose.localPose[boneIndex] = Mat4x4::TRS(
                blended.translation,
                blended.rotation,
                blended.scale);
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
