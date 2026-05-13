#include <Genesis/Scene/SkeletalAnimationBinding.h>

#include <Genesis/Asset/AssetDatabase.h>
#include <Genesis/Asset/AssetDescriptor.h>
#include <Genesis/Asset/AssetLoader.h>
#include <Genesis/Asset/AssetRegistry.h>
#include <Genesis/Asset/GenaReader.h>
#include <Genesis/Asset/RuntimeAssetTags.h>
#include <Genesis/Core/Containers/Span.h>
#include <Genesis/Core/Math/Mat4x4.h>
#include <Genesis/Core/String/StringView.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/Scene/MeshComponent.h>
#include <Genesis/Scene/SkeletalAnimationComponent.h>

#include <glm/gtx/matrix_decompose.hpp>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Genesis::Scene
{

namespace
{

struct CachedMeshView
{
    std::vector<u8> ownedBytes{};
    Asset::GenaMeshView mesh{};
    bool valid = false;
    bool hasSkeletalData = false;
    bool usingStandaloneSkeleton = false;
    Asset::AssetID resolvedSkeletonAssetId = Asset::AssetID::Invalid();
    Skeleton skeleton{};
    std::vector<AnimationClip> clips{};
};

struct CachedAnimationView
{
    std::vector<u8> ownedBytes{};
    Asset::GenaAnimationView animation{};
    bool valid = false;
    bool hasSkeletalData = false;
    bool usingStandaloneSkeleton = false;
    Asset::AssetID resolvedSkeletonAssetId = Asset::AssetID::Invalid();
    Skeleton skeleton{};
    std::vector<AnimationClip> clips{};
    std::unordered_map<u64, std::vector<AnimationClip>> remappedClipsByTargetSkeleton{};
};

struct CachedSkeletonView
{
    std::vector<u8> ownedBytes{};
    Asset::GenaSkeletonView skeletonView{};
    bool valid = false;
    bool hasSkeletalData = false;
    Skeleton skeleton{};
};

static std::unordered_map<u64, CachedMeshView> s_meshViewCache;
static std::unordered_map<u64, CachedAnimationView> s_animationViewCache;
static std::unordered_map<u64, CachedSkeletonView> s_skeletonViewCache;

[[nodiscard]] static bool IsAbsolutePath(const char* path)
{
    if (path == nullptr || path[0] == '\0')
    {
        return false;
    }

    const bool hasDriveLetter =
        (((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) && path[1] == ':');
    return hasDriveLetter || path[0] == '/' || path[0] == '\\';
}

[[nodiscard]] static bool ResolveRuntimePath(const Asset::AssetDescriptor& descriptor,
                                             const char* projectRoot,
                                             char* outPath,
                                             usize outPathSize)
{
    if (outPath == nullptr || outPathSize == 0 || descriptor.runtimePath[0] == '\0')
    {
        return false;
    }

    if (IsAbsolutePath(descriptor.runtimePath) || projectRoot == nullptr || projectRoot[0] == '\0')
    {
        std::snprintf(outPath, outPathSize, "%s", descriptor.runtimePath);
    }
    else
    {
        std::snprintf(outPath, outPathSize, "%s/%s", projectRoot, descriptor.runtimePath);
    }

    for (char* p = outPath; *p != '\0'; ++p)
    {
        if (*p == '\\')
        {
            *p = '/';
        }
    }

    return true;
}

[[nodiscard]] static u64 BuildAssetKey(Asset::AssetID assetId)
{
    if (!assetId.IsValid())
    {
        return 0;
    }

    return assetId.high
        ^ (assetId.low + 0x9e3779b97f4a7c15ull + (assetId.high << 6ull) + (assetId.high >> 2ull));
}

template<typename T>
[[nodiscard]] static Asset::AssetHandleBase ResolveRuntimeAssetHandle(const Asset::AssetDatabase& assetDatabase,
                                                                      Asset::AssetRegistry& assetRegistry,
                                                                      Asset::AssetLoader* assetLoader,
                                                                      const char* projectRoot,
                                                                      Asset::AssetID assetId)
{
    if (!assetId.IsValid())
    {
        return Asset::AssetHandleBase::Invalid();
    }

    const Asset::AssetDescriptor* descriptor = assetDatabase.FindByID(assetId);
    if (descriptor == nullptr || descriptor->runtimePath[0] == '\0')
    {
        return Asset::AssetHandleBase::Invalid();
    }

    char resolvedRuntimePath[1024] = {};
    if (!ResolveRuntimePath(*descriptor, projectRoot, resolvedRuntimePath, sizeof(resolvedRuntimePath)))
    {
        return Asset::AssetHandleBase::Invalid();
    }

    auto registerResult = assetRegistry.RegisterAsset<T>(StringView(resolvedRuntimePath));
    if (registerResult.IsError())
    {
        return Asset::AssetHandleBase::Invalid();
    }

    const Asset::AssetHandleBase handle = registerResult.Value().ToBase();
    const auto stateResult = assetRegistry.GetState(handle);
    if (stateResult.IsOk())
    {
        const Asset::AssetLoadState state = stateResult.Value();
        if ((state == Asset::AssetLoadState::Unloaded || state == Asset::AssetLoadState::Failed)
            && assetLoader != nullptr)
        {
            static_cast<void>(assetLoader->RequestLoad(handle, StringView(resolvedRuntimePath)));
        }
    }

    return handle;
}

[[nodiscard]] static bool TryParseMeshViewFromOwnedBytes(std::vector<u8>& ownedBytes,
                                                         Asset::GenaMeshView& outMesh,
                                                         bool& outValid)
{
    outMesh = Asset::GenaMeshView{};
    outValid = false;

    if (ownedBytes.empty())
    {
        return false;
    }

    const auto docResult = Asset::ParseGenaDocument(Span<const u8>(ownedBytes.data(), ownedBytes.size()));
    if (docResult.IsError())
    {
        return false;
    }

    const auto meshResult = Asset::ParseGenaMesh(docResult.Value());
    if (meshResult.IsError())
    {
        return false;
    }

    outMesh = meshResult.Value();
    outValid = true;
    return true;
}

[[nodiscard]] static bool TryParseAnimationViewFromOwnedBytes(std::vector<u8>& ownedBytes,
                                                              Asset::GenaAnimationView& outAnimation,
                                                              bool& outValid)
{
    outAnimation = Asset::GenaAnimationView{};
    outValid = false;

    if (ownedBytes.empty())
    {
        return false;
    }

    const auto docResult = Asset::ParseGenaDocument(Span<const u8>(ownedBytes.data(), ownedBytes.size()));
    if (docResult.IsError())
    {
        return false;
    }

    const auto animationResult = Asset::ParseGenaAnimation(docResult.Value());
    if (animationResult.IsError())
    {
        return false;
    }

    outAnimation = animationResult.Value();
    outValid = true;
    return true;
}

[[nodiscard]] static bool TryParseSkeletonViewFromOwnedBytes(std::vector<u8>& ownedBytes,
                                                             Asset::GenaSkeletonView& outSkeleton,
                                                             bool& outValid)
{
    outSkeleton = Asset::GenaSkeletonView{};
    outValid = false;

    if (ownedBytes.empty())
    {
        return false;
    }

    const auto docResult = Asset::ParseGenaDocument(Span<const u8>(ownedBytes.data(), ownedBytes.size()));
    if (docResult.IsError())
    {
        return false;
    }

    const auto skeletonResult = Asset::ParseGenaSkeleton(docResult.Value());
    if (skeletonResult.IsError())
    {
        return false;
    }

    outSkeleton = skeletonResult.Value();
    outValid = true;
    return true;
}

[[nodiscard]] static Mat4x4 BuildMat4FromArray(const float* values)
{
    if (values == nullptr)
    {
        return Mat4x4::Identity();
    }

    return Mat4x4(
        values[0], values[1], values[2], values[3],
        values[4], values[5], values[6], values[7],
        values[8], values[9], values[10], values[11],
        values[12], values[13], values[14], values[15]);
}

[[nodiscard]] static bool ReadCStringAtOffset(Span<const u8> table, u32 offset, std::string& outText)
{
    outText.clear();
    if (table.Data() == nullptr || offset >= table.Size())
    {
        return false;
    }

    const char* start = reinterpret_cast<const char*>(table.Data() + offset);
    const usize maxLen = table.Size() - static_cast<usize>(offset);
    usize len = 0;
    while (len < maxLen && start[len] != '\0')
    {
        ++len;
    }

    if (len == maxLen)
    {
        return false;
    }

    outText.assign(start, len);
    return true;
}

[[nodiscard]] static bool TryParseSkeletonFromPackedSections(Asset::AssetID skeletonAssetId,
                                                             u32 skeletonBoneCount,
                                                             Span<const u8> skeletonData,
                                                             Skeleton& outSkeleton)
{
    outSkeleton = Skeleton{};

    if (skeletonBoneCount == 0
        || skeletonData.Data() == nullptr
        || skeletonData.Size() < (static_cast<usize>(skeletonBoneCount) * sizeof(Asset::GenaSkeletonBone)))
    {
        return false;
    }

    outSkeleton.assetId = skeletonAssetId;

    const usize boneTableBytes = static_cast<usize>(skeletonBoneCount) * sizeof(Asset::GenaSkeletonBone);
    const Span<const u8> skeletonStrings(
        skeletonData.Data() + boneTableBytes,
        skeletonData.Size() - boneTableBytes);

    outSkeleton.bones.resize(skeletonBoneCount);
    for (u32 i = 0; i < skeletonBoneCount; ++i)
    {
        Asset::GenaSkeletonBone packed{};
        std::memcpy(
            &packed,
            skeletonData.Data() + (static_cast<usize>(i) * sizeof(Asset::GenaSkeletonBone)),
            sizeof(Asset::GenaSkeletonBone));

        std::string boneName;
        if (!ReadCStringAtOffset(skeletonStrings, packed.nameOffset, boneName))
        {
            boneName = std::string("Bone_") + std::to_string(i);
        }

        SkeletonBone bone{};
        bone.name = boneName;
        bone.parentIndex = packed.parentIndex;
        bone.bindLocalTransform.translation = Vec3(
            packed.bindTranslation[0],
            packed.bindTranslation[1],
            packed.bindTranslation[2]);
        bone.bindLocalTransform.rotation = Quat(
            packed.bindRotation[0],
            packed.bindRotation[1],
            packed.bindRotation[2],
            packed.bindRotation[3]).Normalized();
        bone.bindLocalTransform.scale = Vec3(
            packed.bindScale[0],
            packed.bindScale[1],
            packed.bindScale[2]);
        bone.inverseBindPose = BuildMat4FromArray(packed.inverseBindPose);
        outSkeleton.bones[i] = std::move(bone);
    }

    return true;
}

static void AppendAnimationClipsFromPackedSections(Asset::AssetID clipAssetId,
                                                   u32 animationClipCount,
                                                   Span<const u8> animationData,
                                                   const Skeleton& skeleton,
                                                   std::vector<AnimationClip>& outClips)
{
    outClips.clear();

    if (animationClipCount == 0 || animationData.Data() == nullptr)
    {
        return;
    }

    const usize clipTableBytes = static_cast<usize>(animationClipCount) * sizeof(Asset::GenaAnimationClip);
    if (animationData.Size() < clipTableBytes)
    {
        return;
    }

    std::vector<Asset::GenaAnimationClip> clipMetas(animationClipCount);
    std::memcpy(clipMetas.data(), animationData.Data(), clipTableBytes);

    u32 maxChannelByte = 0;
    for (const Asset::GenaAnimationClip& clipMeta : clipMetas)
    {
        const u64 clipEnd = static_cast<u64>(clipMeta.channelOffset)
            + static_cast<u64>(clipMeta.channelCount) * sizeof(Asset::GenaAnimationChannel);
        if (clipEnd > maxChannelByte)
        {
            maxChannelByte = static_cast<u32>(clipEnd);
        }
    }

    if (maxChannelByte > animationData.Size())
    {
        return;
    }

    const Span<const u8> animationStrings(
        animationData.Data() + maxChannelByte,
        animationData.Size() - maxChannelByte);

    outClips.reserve(animationClipCount);
    for (const Asset::GenaAnimationClip& clipMeta : clipMetas)
    {
        if (clipMeta.channelOffset > animationData.Size())
        {
            continue;
        }

        const usize channelTableSize = static_cast<usize>(clipMeta.channelCount) * sizeof(Asset::GenaAnimationChannel);
        if ((animationData.Size() - clipMeta.channelOffset) < channelTableSize)
        {
            continue;
        }

        std::vector<Asset::GenaAnimationChannel> channels(clipMeta.channelCount);
        if (!channels.empty())
        {
            std::memcpy(channels.data(), animationData.Data() + clipMeta.channelOffset, channelTableSize);
        }

        std::string clipName;
        if (!ReadCStringAtOffset(animationStrings, clipMeta.nameOffset, clipName))
        {
            clipName = "Clip";
        }

        AnimationClip clip{};
        clip.assetId = clipAssetId;
        clip.name = clipName;
        clip.duration = clipMeta.durationSeconds;
        clip.loop = true;
        clip.skeleton = &skeleton;
        clip.skeletonAssetId = skeleton.assetId;
        clip.perBone.resize(skeleton.BoneCount());

        for (const Asset::GenaAnimationChannel& channel : channels)
        {
            if (channel.boneIndex >= clip.perBone.size())
            {
                continue;
            }

            BoneAnimation& dstBone = clip.perBone[channel.boneIndex];

            if (channel.translationOffset <= animationData.Size())
            {
                const usize bytes = static_cast<usize>(channel.translationCount) * sizeof(Asset::GenaVec3Keyframe);
                if ((animationData.Size() - channel.translationOffset) >= bytes)
                {
                    dstBone.translations.reserve(channel.translationCount);
                    for (u32 i = 0; i < channel.translationCount; ++i)
                    {
                        Asset::GenaVec3Keyframe packed{};
                        std::memcpy(
                            &packed,
                            animationData.Data() + channel.translationOffset
                                + (static_cast<usize>(i) * sizeof(Asset::GenaVec3Keyframe)),
                            sizeof(Asset::GenaVec3Keyframe));

                        Vec3Keyframe key{};
                        key.time = packed.timeSeconds;
                        key.value = Vec3(packed.x, packed.y, packed.z);
                        dstBone.translations.push_back(key);
                    }
                }
            }

            if (channel.rotationOffset <= animationData.Size())
            {
                const usize bytes = static_cast<usize>(channel.rotationCount) * sizeof(Asset::GenaQuatKeyframe);
                if ((animationData.Size() - channel.rotationOffset) >= bytes)
                {
                    dstBone.rotations.reserve(channel.rotationCount);
                    for (u32 i = 0; i < channel.rotationCount; ++i)
                    {
                        Asset::GenaQuatKeyframe packed{};
                        std::memcpy(
                            &packed,
                            animationData.Data() + channel.rotationOffset
                                + (static_cast<usize>(i) * sizeof(Asset::GenaQuatKeyframe)),
                            sizeof(Asset::GenaQuatKeyframe));

                        QuatKeyframe key{};
                        key.time = packed.timeSeconds;
                        key.value = Quat(packed.x, packed.y, packed.z, packed.w).Normalized();
                        dstBone.rotations.push_back(key);
                    }
                }
            }

            if (channel.scaleOffset <= animationData.Size())
            {
                const usize bytes = static_cast<usize>(channel.scaleCount) * sizeof(Asset::GenaVec3Keyframe);
                if ((animationData.Size() - channel.scaleOffset) >= bytes)
                {
                    dstBone.scales.reserve(channel.scaleCount);
                    for (u32 i = 0; i < channel.scaleCount; ++i)
                    {
                        Asset::GenaVec3Keyframe packed{};
                        std::memcpy(
                            &packed,
                            animationData.Data() + channel.scaleOffset
                                + (static_cast<usize>(i) * sizeof(Asset::GenaVec3Keyframe)),
                            sizeof(Asset::GenaVec3Keyframe));

                        Vec3Keyframe key{};
                        key.time = packed.timeSeconds;
                        key.value = Vec3(packed.x, packed.y, packed.z);
                        dstBone.scales.push_back(key);
                    }
                }
            }
        }

        outClips.push_back(std::move(clip));
    }
}

[[nodiscard]] static Asset::AssetID ResolveSkeletonDependencyAssetId(Asset::AssetID assetId,
                                                                     const Asset::AssetDatabase& assetDatabase)
{
    if (!assetId.IsValid())
    {
        return Asset::AssetID::Invalid();
    }

    const Asset::AssetDescriptor* descriptor = assetDatabase.FindByID(assetId);
    if (descriptor == nullptr)
    {
        return Asset::AssetID::Invalid();
    }

    for (u32 i = 0; i < descriptor->dependencyCount; ++i)
    {
        const Asset::AssetID dependency = descriptor->dependencies[i];
        if (!dependency.IsValid())
        {
            continue;
        }

        const Asset::AssetDescriptor* dependencyDescriptor = assetDatabase.FindByID(dependency);
        if (dependencyDescriptor != nullptr && dependencyDescriptor->assetType == Asset::GenaAssetType::Skeleton)
        {
            return dependency;
        }
    }

    return Asset::AssetID::Invalid();
}

[[nodiscard]] static bool AreSkeletonLayoutsCompatible(const Skeleton& meshSkeleton,
                                                       const Skeleton& animationSkeleton);

[[nodiscard]] static bool IsAssimpFbxHelperBoneName(std::string_view boneName)
{
    return boneName.find("_$AssimpFbx$_") != std::string_view::npos;
}

[[nodiscard]] static std::string CanonicalizeBoneName(std::string_view boneName)
{
    const size_t marker = boneName.find("_$AssimpFbx$_");
    if (marker == std::string_view::npos)
    {
        return std::string(boneName);
    }

    return std::string(boneName.substr(0, marker));
}

[[nodiscard]] static i32 FindCollapsedCanonicalParentIndex(const Skeleton& skeleton, u32 boneIndex)
{
    if (boneIndex >= skeleton.BoneCount())
    {
        return -1;
    }

    const std::string boneCanonical = CanonicalizeBoneName(skeleton.bones[static_cast<usize>(boneIndex)].name);
    i32 parentIndex = skeleton.bones[static_cast<usize>(boneIndex)].parentIndex;
    while (parentIndex >= 0 && static_cast<u32>(parentIndex) < skeleton.BoneCount())
    {
        const std::string parentCanonical = CanonicalizeBoneName(
            skeleton.bones[static_cast<usize>(parentIndex)].name);
        if (parentCanonical != boneCanonical)
        {
            return parentIndex;
        }

        parentIndex = skeleton.bones[static_cast<usize>(parentIndex)].parentIndex;
    }

    return -1;
}

[[nodiscard]] static int GetBoneTrackPriority(std::string_view sourceBoneName,
                                              std::string_view targetBoneName)
{
    if (sourceBoneName == targetBoneName)
    {
        return 2;
    }

    return IsAssimpFbxHelperBoneName(sourceBoneName) ? 0 : 1;
}

[[nodiscard]] static i32 GetBoneHierarchyDepth(const Skeleton& skeleton, u32 boneIndex)
{
    if (boneIndex >= skeleton.BoneCount())
    {
        return -1;
    }

    i32 depth = 0;
    i32 parentIndex = skeleton.bones[static_cast<usize>(boneIndex)].parentIndex;
    while (parentIndex >= 0 && static_cast<u32>(parentIndex) < skeleton.BoneCount())
    {
        ++depth;
        parentIndex = skeleton.bones[static_cast<usize>(parentIndex)].parentIndex;
    }

    return depth;
}

[[nodiscard]] static bool IsBoneAncestor(const Skeleton& skeleton, u32 ancestorBoneIndex, u32 descendantBoneIndex)
{
    if (ancestorBoneIndex >= skeleton.BoneCount() || descendantBoneIndex >= skeleton.BoneCount())
    {
        return false;
    }

    i32 parentIndex = skeleton.bones[static_cast<usize>(descendantBoneIndex)].parentIndex;
    while (parentIndex >= 0 && static_cast<u32>(parentIndex) < skeleton.BoneCount())
    {
        if (static_cast<u32>(parentIndex) == ancestorBoneIndex)
        {
            return true;
        }

        parentIndex = skeleton.bones[static_cast<usize>(parentIndex)].parentIndex;
    }

    return false;
}

static void CopyPreferredBoneTrackComponents(const BoneAnimation& source,
                                             int priority,
                                             BoneAnimation& target,
                                             int& translationPriority,
                                             int& rotationPriority,
                                             int& scalePriority)
{
    if (!source.translations.empty() && priority > translationPriority)
    {
        target.translations = source.translations;
        translationPriority = priority;
    }

    if (!source.rotations.empty() && priority > rotationPriority)
    {
        target.rotations = source.rotations;
        rotationPriority = priority;
    }

    if (!source.scales.empty() && priority > scalePriority)
    {
        target.scales = source.scales;
        scalePriority = priority;
    }
}

static void AppendBoneTrackSampleTimes(const BoneAnimation& source, std::vector<f32>& outTimes)
{
    outTimes.reserve(outTimes.size() + source.translations.size() + source.rotations.size() + source.scales.size());
    for (const Vec3Keyframe& key : source.translations)
    {
        outTimes.push_back(key.time);
    }

    for (const QuatKeyframe& key : source.rotations)
    {
        outTimes.push_back(key.time);
    }

    for (const Vec3Keyframe& key : source.scales)
    {
        outTimes.push_back(key.time);
    }
}

[[nodiscard]] static Mat4x4 BuildCollapsedBindLocalMatrix(const Skeleton& sourceSkeleton,
                                                          const std::vector<u32>& sourceBoneIndices)
{
    Mat4x4 collapsedBind = Mat4x4::Identity();
    for (u32 sourceBoneIndex : sourceBoneIndices)
    {
        if (sourceBoneIndex >= sourceSkeleton.BoneCount())
        {
            continue;
        }

        collapsedBind = Mat4x4(
            collapsedBind.Glm()
            * sourceSkeleton.bones[static_cast<usize>(sourceBoneIndex)].bindLocalTransform.ToMatrix().Glm());
    }

    return collapsedBind;
}

[[nodiscard]] static bool ShouldRebaseCollapsedTrackToTargetBind(const Skeleton& targetSkeleton,
                                                                 u32 targetBoneIndex,
                                                                 const Mat4x4& sourceBindLocal,
                                                                 const Mat4x4& targetBindLocal)
{
    if (targetBoneIndex >= targetSkeleton.BoneCount())
    {
        return false;
    }

    // The validated mismatch lives in the top root chain where equivalent
    // global basis is distributed across different local root bones.
    const i32 targetDepth = GetBoneHierarchyDepth(targetSkeleton, targetBoneIndex);
    if (targetDepth < 0 || targetDepth > 1)
    {
        return false;
    }

    return !sourceBindLocal.ApproxEqual(targetBindLocal, 1e-3f);
}

[[nodiscard]] static bool TryBuildCollapsedBoneTrack(const AnimationClip& sourceClip,
                                                     const Skeleton& sourceSkeleton,
                                                     const std::vector<u32>& sourceBoneIndices,
                                                     const Skeleton& targetSkeleton,
                                                     u32 targetBoneIndex,
                                                     const BoneTransform& targetBindLocal,
                                                     BoneAnimation& outTrack)
{
    outTrack = BoneAnimation{};

    std::vector<f32> sampleTimes{};
    for (u32 sourceBoneIndex : sourceBoneIndices)
    {
        if (static_cast<usize>(sourceBoneIndex) >= sourceClip.perBone.size())
        {
            continue;
        }

        AppendBoneTrackSampleTimes(sourceClip.perBone[static_cast<usize>(sourceBoneIndex)], sampleTimes);
    }

    if (sampleTimes.empty())
    {
        return false;
    }

    std::sort(sampleTimes.begin(), sampleTimes.end());
    sampleTimes.erase(
        std::unique(
            sampleTimes.begin(),
            sampleTimes.end(),
            [](f32 a, f32 b)
            {
                return Genesis::ApproxEqual(a, b, 1e-5f);
            }),
        sampleTimes.end());

    outTrack.translations.reserve(sampleTimes.size());
    outTrack.rotations.reserve(sampleTimes.size());
    outTrack.scales.reserve(sampleTimes.size());

    const Mat4x4 sourceBindLocal = BuildCollapsedBindLocalMatrix(sourceSkeleton, sourceBoneIndices);
    const Mat4x4 targetBindLocalMatrix = targetBindLocal.ToMatrix();
    const Mat4x4 sourceBindLocalInverse = sourceBindLocal.Inverse();
    const bool shouldRebaseCollapsedTrack = ShouldRebaseCollapsedTrackToTargetBind(
        targetSkeleton,
        targetBoneIndex,
        sourceBindLocal,
        targetBindLocalMatrix);

    Quat previousRotation = Quat::Identity();
    bool hasPreviousRotation = false;

    for (f32 sampleTime : sampleTimes)
    {
        Mat4x4 collapsedLocal = Mat4x4::Identity();
        for (u32 sourceBoneIndex : sourceBoneIndices)
        {
            const BoneTransform sampledLocal = sourceClip.SampleBoneLocalPose(sourceBoneIndex, sampleTime, &sourceSkeleton);
            const Mat4x4 sampledLocalMatrix = sampledLocal.ToMatrix();
            collapsedLocal = Mat4x4(collapsedLocal.Glm() * sampledLocalMatrix.Glm());
        }

        const Mat4x4 remappedLocal = shouldRebaseCollapsedTrack
            ? Mat4x4(
                targetBindLocalMatrix.Glm()
                * sourceBindLocalInverse.Glm()
                * collapsedLocal.Glm())
            : collapsedLocal;

        glm::vec3 scale{};
        glm::quat rotation{};
        glm::vec3 translation{};
        glm::vec3 skew{};
        glm::vec4 perspective{};
        if (!glm::decompose(remappedLocal.Glm(), scale, rotation, translation, skew, perspective))
        {
            return false;
        }

        Quat collapsedRotation = Quat(rotation).Normalized();
        if (hasPreviousRotation && collapsedRotation.Dot(previousRotation) < 0.0f)
        {
            collapsedRotation = Quat(
                -collapsedRotation.x,
                -collapsedRotation.y,
                -collapsedRotation.z,
                -collapsedRotation.w);
        }

        outTrack.translations.push_back(Vec3Keyframe{
            sampleTime,
            Vec3(translation.x, translation.y, translation.z)});
        outTrack.rotations.push_back(QuatKeyframe{
            sampleTime,
            collapsedRotation});
        outTrack.scales.push_back(Vec3Keyframe{
            sampleTime,
            Vec3(scale.x, scale.y, scale.z)});

        previousRotation = collapsedRotation;
        hasPreviousRotation = true;
    }

    return !outTrack.translations.empty() || !outTrack.rotations.empty() || !outTrack.scales.empty();
}

[[nodiscard]] static const std::vector<AnimationClip>* GetOrBuildRemappedAnimationClips(
    CachedAnimationView& animationCache,
    const Skeleton& targetSkeleton)
{
    if (!animationCache.hasSkeletalData || animationCache.clips.empty() || targetSkeleton.BoneCount() == 0)
    {
        return nullptr;
    }

    const u64 targetSkeletonKey = BuildAssetKey(targetSkeleton.assetId);
    auto remappedIt = animationCache.remappedClipsByTargetSkeleton.find(targetSkeletonKey);
    if (remappedIt != animationCache.remappedClipsByTargetSkeleton.end())
    {
        return remappedIt->second.empty() ? nullptr : &remappedIt->second;
    }

    std::unordered_map<std::string, std::vector<u32>> sourceBonesByCanonicalName{};
    sourceBonesByCanonicalName.reserve(animationCache.skeleton.BoneCount());
    for (u32 sourceBoneIndex = 0; sourceBoneIndex < animationCache.skeleton.BoneCount(); ++sourceBoneIndex)
    {
        sourceBonesByCanonicalName[CanonicalizeBoneName(
            animationCache.skeleton.bones[static_cast<usize>(sourceBoneIndex)].name)]
            .push_back(sourceBoneIndex);
    }

    std::vector<std::vector<u32>> remapCandidates(targetSkeleton.BoneCount());
    for (u32 targetBoneIndex = 0; targetBoneIndex < targetSkeleton.BoneCount(); ++targetBoneIndex)
    {
        const SkeletonBone& targetBone = targetSkeleton.bones[static_cast<usize>(targetBoneIndex)];
        const std::string targetCanonical = CanonicalizeBoneName(targetBone.name);
        const auto candidateIt = sourceBonesByCanonicalName.find(targetCanonical);
        if (candidateIt == sourceBonesByCanonicalName.end() || candidateIt->second.empty())
        {
            continue;
        }

        const std::string targetParentCanonical =
            (targetBone.parentIndex >= 0 && static_cast<u32>(targetBone.parentIndex) < targetSkeleton.BoneCount())
            ? CanonicalizeBoneName(targetSkeleton.bones[static_cast<usize>(targetBone.parentIndex)].name)
            : std::string{};

        std::vector<u32>& matchingCandidates = remapCandidates[static_cast<usize>(targetBoneIndex)];
        matchingCandidates.reserve(candidateIt->second.size());
        for (u32 sourceBoneIndex : candidateIt->second)
        {
            const i32 sourceParentIndex = FindCollapsedCanonicalParentIndex(animationCache.skeleton, sourceBoneIndex);
            const std::string sourceParentCanonical =
                (sourceParentIndex >= 0 && static_cast<u32>(sourceParentIndex) < animationCache.skeleton.BoneCount())
                ? CanonicalizeBoneName(animationCache.skeleton.bones[static_cast<usize>(sourceParentIndex)].name)
                : std::string{};
            if (sourceParentCanonical == targetParentCanonical)
            {
                matchingCandidates.push_back(sourceBoneIndex);
            }
        }

        if (matchingCandidates.empty())
        {
            continue;
        }

        std::sort(
            matchingCandidates.begin(),
            matchingCandidates.end(),
            [&](u32 a, u32 b)
            {
                if (IsBoneAncestor(animationCache.skeleton, a, b))
                {
                    return true;
                }

                if (IsBoneAncestor(animationCache.skeleton, b, a))
                {
                    return false;
                }

                const i32 aDepth = GetBoneHierarchyDepth(animationCache.skeleton, a);
                const i32 bDepth = GetBoneHierarchyDepth(animationCache.skeleton, b);
                if (aDepth != bDepth)
                {
                    return aDepth < bDepth;
                }

                const int aPriority = GetBoneTrackPriority(
                    animationCache.skeleton.bones[static_cast<usize>(a)].name,
                    targetBone.name);
                const int bPriority = GetBoneTrackPriority(
                    animationCache.skeleton.bones[static_cast<usize>(b)].name,
                    targetBone.name);
                if (aPriority != bPriority)
                {
                    return aPriority > bPriority;
                }

                return a < b;
            });
    }

    std::vector<AnimationClip> remappedClips{};
    remappedClips.reserve(animationCache.clips.size());
    for (const AnimationClip& sourceClip : animationCache.clips)
    {
        AnimationClip remappedClip{};
        remappedClip.assetId = sourceClip.assetId;
        remappedClip.skeletonAssetId = targetSkeleton.assetId;
        remappedClip.skeleton = &targetSkeleton;
        remappedClip.name = sourceClip.name;
        remappedClip.duration = sourceClip.duration;
        remappedClip.loop = sourceClip.loop;
        remappedClip.perBone.resize(targetSkeleton.BoneCount());
        bool hasAnyMappedTrack = false;

        for (u32 targetBoneIndex = 0; targetBoneIndex < targetSkeleton.BoneCount(); ++targetBoneIndex)
        {
            BoneAnimation mergedTrack{};

            const SkeletonBone& targetBone = targetSkeleton.bones[static_cast<usize>(targetBoneIndex)];
            const std::vector<u32>& sourceBoneIndices = remapCandidates[static_cast<usize>(targetBoneIndex)];
                if (!TryBuildCollapsedBoneTrack(
                    sourceClip,
                    animationCache.skeleton,
                    sourceBoneIndices,
                        targetSkeleton,
                        targetBoneIndex,
                    targetBone.bindLocalTransform,
                    mergedTrack))
            {
                int translationPriority = -1;
                int rotationPriority = -1;
                int scalePriority = -1;

                for (u32 sourceBoneIndex : sourceBoneIndices)
                {
                    if (static_cast<usize>(sourceBoneIndex) >= sourceClip.perBone.size())
                    {
                        continue;
                    }

                    const int priority = GetBoneTrackPriority(
                        animationCache.skeleton.bones[static_cast<usize>(sourceBoneIndex)].name,
                        targetBone.name);
                    CopyPreferredBoneTrackComponents(
                        sourceClip.perBone[static_cast<usize>(sourceBoneIndex)],
                        priority,
                        mergedTrack,
                        translationPriority,
                        rotationPriority,
                        scalePriority);
                }
            }

            remappedClip.perBone[static_cast<usize>(targetBoneIndex)] = std::move(mergedTrack);
            if (!remappedClip.perBone[static_cast<usize>(targetBoneIndex)].translations.empty()
                || !remappedClip.perBone[static_cast<usize>(targetBoneIndex)].rotations.empty()
                || !remappedClip.perBone[static_cast<usize>(targetBoneIndex)].scales.empty())
            {
                hasAnyMappedTrack = true;
            }
        }

        if (hasAnyMappedTrack)
        {
            remappedClips.push_back(std::move(remappedClip));
        }
    }

    auto inserted = animationCache.remappedClipsByTargetSkeleton.insert_or_assign(
        targetSkeletonKey,
        std::move(remappedClips));
    return inserted.first->second.empty() ? nullptr : &inserted.first->second;
}

[[nodiscard]] static const std::vector<AnimationClip>* ResolveCompatibleAnimationClips(
    CachedAnimationView& animationCache,
    const Skeleton& targetSkeleton)
{
    if (AreSkeletonLayoutsCompatible(targetSkeleton, animationCache.skeleton))
    {
        return &animationCache.clips;
    }

    return GetOrBuildRemappedAnimationClips(animationCache, targetSkeleton);
}

[[nodiscard]] static bool AreSkeletonLayoutsCompatible(const Skeleton& meshSkeleton,
                                                       const Skeleton& animationSkeleton)
{
    return meshSkeleton.IsLayoutCompatible(animationSkeleton);
}

[[nodiscard]] static const CachedSkeletonView* GetOrLoadCachedSkeletonAsset(Asset::AssetID skeletonAssetId,
                                                                            const Asset::AssetDatabase& assetDatabase,
                                                                            Asset::AssetRegistry& assetRegistry,
                                                                            Asset::AssetLoader* assetLoader,
                                                                            const char* projectRoot)
{
    if (!skeletonAssetId.IsValid())
    {
        return nullptr;
    }

    const u64 skeletonKey = BuildAssetKey(skeletonAssetId);
    const auto cacheIt = s_skeletonViewCache.find(skeletonKey);
    if (cacheIt != s_skeletonViewCache.end() && cacheIt->second.hasSkeletalData)
    {
        return &cacheIt->second;
    }

    const Asset::AssetHandleBase handle = ResolveRuntimeAssetHandle<Asset::GenaRuntimeAssetTag>(
        assetDatabase,
        assetRegistry,
        assetLoader,
        projectRoot,
        skeletonAssetId);
    if (!handle.IsValid())
    {
        return nullptr;
    }

    const auto stateResult = assetRegistry.GetState(handle);
    if (stateResult.IsError() || stateResult.Value() != Asset::AssetLoadState::Loaded)
    {
        return nullptr;
    }

    const auto dataResult = assetRegistry.GetBinaryData(handle);
    if (dataResult.IsError())
    {
        return nullptr;
    }

    const Span<const u8> data = dataResult.Value();
    if (data.Data() == nullptr || data.Size() == 0)
    {
        return nullptr;
    }

    CachedSkeletonView cached{};
    cached.ownedBytes.assign(data.Data(), data.Data() + data.Size());
    if (!TryParseSkeletonViewFromOwnedBytes(cached.ownedBytes, cached.skeletonView, cached.valid))
    {
        return nullptr;
    }

    cached.hasSkeletalData = TryParseSkeletonFromPackedSections(
        skeletonAssetId,
        cached.skeletonView.skeletonBoneCount,
        cached.skeletonView.skeletonData,
        cached.skeleton);
    s_skeletonViewCache.insert_or_assign(skeletonKey, std::move(cached));

    const auto inserted = s_skeletonViewCache.find(skeletonKey);
    if (inserted == s_skeletonViewCache.end() || !inserted->second.hasSkeletalData)
    {
        return nullptr;
    }

    return &inserted->second;
}

static bool RebuildMeshSkeletalData(CachedMeshView& cache,
                                    Asset::AssetID meshAssetId,
                                    Asset::AssetID preferredSkeletonAssetId,
                                    const CachedSkeletonView* preferredSkeleton)
{
    cache.skeleton = Skeleton{};
    cache.clips.clear();

    const Asset::AssetID effectiveSkeletonAssetId =
        preferredSkeletonAssetId.IsValid() ? preferredSkeletonAssetId : meshAssetId;

    if (preferredSkeleton != nullptr && preferredSkeleton->hasSkeletalData)
    {
        cache.skeleton = preferredSkeleton->skeleton;
        cache.skeleton.assetId = effectiveSkeletonAssetId;
    }
    else if (!TryParseSkeletonFromPackedSections(
                    effectiveSkeletonAssetId,
                    cache.mesh.skeletonBoneCount,
                    cache.mesh.skeletonData,
                    cache.skeleton))
    {
        cache.hasSkeletalData = false;
        cache.resolvedSkeletonAssetId = Asset::AssetID::Invalid();
        cache.usingStandaloneSkeleton = false;
        return false;
    }

    AppendAnimationClipsFromPackedSections(
        meshAssetId,
        cache.mesh.animationClipCount,
        cache.mesh.animationData,
        cache.skeleton,
        cache.clips);
    cache.hasSkeletalData = true;
    cache.resolvedSkeletonAssetId = effectiveSkeletonAssetId;
    cache.usingStandaloneSkeleton = (preferredSkeleton != nullptr && preferredSkeleton->hasSkeletalData);
    return true;
}

static bool RebuildAnimationSkeletalData(CachedAnimationView& cache,
                                         Asset::AssetID animationAssetId,
                                         Asset::AssetID preferredSkeletonAssetId,
                                         const CachedSkeletonView* preferredSkeleton)
{
    cache.skeleton = Skeleton{};
    cache.clips.clear();
    cache.remappedClipsByTargetSkeleton.clear();

    const Asset::AssetID effectiveSkeletonAssetId =
        preferredSkeletonAssetId.IsValid() ? preferredSkeletonAssetId : animationAssetId;

    if (preferredSkeleton != nullptr && preferredSkeleton->hasSkeletalData)
    {
        cache.skeleton = preferredSkeleton->skeleton;
        cache.skeleton.assetId = effectiveSkeletonAssetId;
    }
    else if (!TryParseSkeletonFromPackedSections(
                    effectiveSkeletonAssetId,
                    cache.animation.skeletonBoneCount,
                    cache.animation.skeletonData,
                    cache.skeleton))
    {
        cache.hasSkeletalData = false;
        cache.resolvedSkeletonAssetId = Asset::AssetID::Invalid();
        cache.usingStandaloneSkeleton = false;
        return false;
    }

    AppendAnimationClipsFromPackedSections(
        animationAssetId,
        cache.animation.animationClipCount,
        cache.animation.animationData,
        cache.skeleton,
        cache.clips);
    cache.hasSkeletalData = true;
    cache.resolvedSkeletonAssetId = effectiveSkeletonAssetId;
    cache.usingStandaloneSkeleton = (preferredSkeleton != nullptr && preferredSkeleton->hasSkeletalData);
    return true;
}

[[nodiscard]] static const CachedMeshView* GetOrLoadCachedMeshAsset(Asset::AssetID meshAssetId,
                                                                    const Asset::AssetDatabase& assetDatabase,
                                                                    Asset::AssetRegistry& assetRegistry,
                                                                    Asset::AssetLoader* assetLoader,
                                                                    const char* projectRoot)
{
    if (!meshAssetId.IsValid())
    {
        return nullptr;
    }

    const u64 meshKey = BuildAssetKey(meshAssetId);
    auto cacheIt = s_meshViewCache.find(meshKey);
    if (cacheIt == s_meshViewCache.end())
    {
        const Asset::AssetHandleBase handle = ResolveRuntimeAssetHandle<Asset::GenaRuntimeAssetTag>(
            assetDatabase,
            assetRegistry,
            assetLoader,
            projectRoot,
            meshAssetId);
        if (!handle.IsValid())
        {
            return nullptr;
        }

        const auto stateResult = assetRegistry.GetState(handle);
        if (stateResult.IsError() || stateResult.Value() != Asset::AssetLoadState::Loaded)
        {
            return nullptr;
        }

        const auto dataResult = assetRegistry.GetBinaryData(handle);
        if (dataResult.IsError())
        {
            return nullptr;
        }

        const Span<const u8> data = dataResult.Value();
        if (data.Data() == nullptr || data.Size() == 0)
        {
            return nullptr;
        }

        CachedMeshView cached{};
        cached.ownedBytes.assign(data.Data(), data.Data() + data.Size());
        if (!TryParseMeshViewFromOwnedBytes(cached.ownedBytes, cached.mesh, cached.valid))
        {
            return nullptr;
        }

        s_meshViewCache.insert_or_assign(meshKey, std::move(cached));
        cacheIt = s_meshViewCache.find(meshKey);
    }

    if (cacheIt == s_meshViewCache.end() || !cacheIt->second.valid)
    {
        return nullptr;
    }

    CachedMeshView& cache = cacheIt->second;
    const Asset::AssetID preferredSkeletonAssetId = ResolveSkeletonDependencyAssetId(meshAssetId, assetDatabase);
    const CachedSkeletonView* preferredSkeleton = GetOrLoadCachedSkeletonAsset(
        preferredSkeletonAssetId,
        assetDatabase,
        assetRegistry,
        assetLoader,
        projectRoot);
    const bool wantsStandaloneSkeleton = (preferredSkeleton != nullptr && preferredSkeleton->hasSkeletalData);
    const Asset::AssetID effectiveSkeletonAssetId =
        preferredSkeletonAssetId.IsValid() ? preferredSkeletonAssetId : meshAssetId;

    if (!cache.hasSkeletalData
        || cache.resolvedSkeletonAssetId != effectiveSkeletonAssetId
        || cache.usingStandaloneSkeleton != wantsStandaloneSkeleton)
    {
        (void)RebuildMeshSkeletalData(cache, meshAssetId, preferredSkeletonAssetId, preferredSkeleton);
    }

    return cache.hasSkeletalData ? &cache : nullptr;
}

[[nodiscard]] static CachedAnimationView* GetOrLoadCachedAnimationAsset(Asset::AssetID animationAssetId,
                                                                        const Asset::AssetDatabase& assetDatabase,
                                                                        Asset::AssetRegistry& assetRegistry,
                                                                        Asset::AssetLoader* assetLoader,
                                                                        const char* projectRoot)
{
    if (!animationAssetId.IsValid())
    {
        return nullptr;
    }

    const u64 animationKey = BuildAssetKey(animationAssetId);
    auto cacheIt = s_animationViewCache.find(animationKey);
    if (cacheIt == s_animationViewCache.end())
    {
        const Asset::AssetHandleBase handle = ResolveRuntimeAssetHandle<Asset::GenaRuntimeAssetTag>(
            assetDatabase,
            assetRegistry,
            assetLoader,
            projectRoot,
            animationAssetId);
        if (!handle.IsValid())
        {
            return nullptr;
        }

        const auto stateResult = assetRegistry.GetState(handle);
        if (stateResult.IsError() || stateResult.Value() != Asset::AssetLoadState::Loaded)
        {
            return nullptr;
        }

        const auto dataResult = assetRegistry.GetBinaryData(handle);
        if (dataResult.IsError())
        {
            return nullptr;
        }

        const Span<const u8> data = dataResult.Value();
        if (data.Data() == nullptr || data.Size() == 0)
        {
            return nullptr;
        }

        CachedAnimationView cached{};
        cached.ownedBytes.assign(data.Data(), data.Data() + data.Size());
        if (!TryParseAnimationViewFromOwnedBytes(cached.ownedBytes, cached.animation, cached.valid))
        {
            return nullptr;
        }

        s_animationViewCache.insert_or_assign(animationKey, std::move(cached));
        cacheIt = s_animationViewCache.find(animationKey);
    }

    if (cacheIt == s_animationViewCache.end() || !cacheIt->second.valid)
    {
        return nullptr;
    }

    CachedAnimationView& cache = cacheIt->second;
    const Asset::AssetID preferredSkeletonAssetId = ResolveSkeletonDependencyAssetId(animationAssetId, assetDatabase);
    const CachedSkeletonView* preferredSkeleton = GetOrLoadCachedSkeletonAsset(
        preferredSkeletonAssetId,
        assetDatabase,
        assetRegistry,
        assetLoader,
        projectRoot);
    const bool wantsStandaloneSkeleton = (preferredSkeleton != nullptr && preferredSkeleton->hasSkeletalData);
    const Asset::AssetID effectiveSkeletonAssetId =
        preferredSkeletonAssetId.IsValid() ? preferredSkeletonAssetId : animationAssetId;

    if (!cache.hasSkeletalData
        || cache.resolvedSkeletonAssetId != effectiveSkeletonAssetId
        || cache.usingStandaloneSkeleton != wantsStandaloneSkeleton)
    {
        (void)RebuildAnimationSkeletalData(cache, animationAssetId, preferredSkeletonAssetId, preferredSkeleton);
    }

    return cache.hasSkeletalData ? &cache : nullptr;
}

static void AppendUniqueAnimationAssetId(std::vector<Asset::AssetID>& outAssetIds, Asset::AssetID assetId)
{
    if (!assetId.IsValid())
    {
        return;
    }

    if (std::find(outAssetIds.begin(), outAssetIds.end(), assetId) != outAssetIds.end())
    {
        return;
    }

    outAssetIds.push_back(assetId);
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

[[nodiscard]] static const AnimatorStateMachine* ResolveBindingStateMachine(const AnimatorComponent& animator)
{
    if (const NodeGraph* rootGraph = animator.graphAsset.graphAsset.GetRootGraph())
    {
        if (const StateGraphNode* node = ResolveConnectedStateGraphNode(animator, *rootGraph))
        {
            return &node->stateMachine;
        }

        if (ResolveConnectedPoseSourceNode(animator, *rootGraph) != nullptr)
        {
            return nullptr;
        }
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

static void CollectBlendTreeReferencedAnimationAssetIds(const AnimatorBlendTree& blendTree,
                                                        std::vector<Asset::AssetID>& outAssetIds)
{
    AppendUniqueAnimationAssetId(outAssetIds, blendTree.clipAssetId);
    for (const AnimatorBlendTree1DPoint& point : blendTree.points1D)
    {
        AppendUniqueAnimationAssetId(outAssetIds, point.animationAssetId);
    }
    for (const AnimatorBlendTree2DPoint& point : blendTree.points2D)
    {
        AppendUniqueAnimationAssetId(outAssetIds, point.animationAssetId);
    }
}

static void CollectAnimatorReferencedAnimationAssetIds(const AnimatorComponent& animator,
                                                       std::vector<Asset::AssetID>& outAssetIds)
{
    const AnimatorStateMachine* stateMachine = ResolveBindingStateMachine(animator);
    if (stateMachine != nullptr)
    {
        for (const AnimatorState& state : stateMachine->states)
        {
            CollectBlendTreeReferencedAnimationAssetIds(state.blendTree, outAssetIds);
        }
    }

    for (const PoseSourceNode& poseSourceNode : animator.graphAsset.poseSourceNodes)
    {
        CollectBlendTreeReferencedAnimationAssetIds(poseSourceNode.blendTree, outAssetIds);
    }
}

} // namespace

void RefreshSkeletalAnimationBindings(ECS::Registry& registry,
                                     const Asset::AssetDatabase& assetDatabase,
                                     Asset::AssetRegistry& assetRegistry,
                                     Asset::AssetLoader* assetLoader,
                                     const char* projectRoot)
{
    ECS::Query<ECS::Read<MeshComponent>> query(registry);
    query.ForEachWithEntity(
        [&](ECS::Entity entity, const MeshComponent& mesh)
        {
            SkeletalMeshComponent* skeletalMeshComp =
                registry.TryGetComponent<SkeletalMeshComponent>(entity);
            AnimatorComponent* animatorComp =
                registry.TryGetComponent<AnimatorComponent>(entity);
            AnimationPlayerComponent* animationPlayerComp =
                registry.TryGetComponent<AnimationPlayerComponent>(entity);

            if (skeletalMeshComp == nullptr && animatorComp == nullptr && animationPlayerComp == nullptr)
            {
                return;
            }

            const Skeleton* resolvedMeshSkeleton = nullptr;
            const std::vector<AnimationClip>* resolvedClips = nullptr;

            const CachedMeshView* cachedSkeletalAsset = GetOrLoadCachedMeshAsset(
                mesh.meshAssetId,
                assetDatabase,
                assetRegistry,
                assetLoader,
                projectRoot);
            if (cachedSkeletalAsset != nullptr)
            {
                resolvedMeshSkeleton = &cachedSkeletalAsset->skeleton;
                resolvedClips = &cachedSkeletalAsset->clips;
            }

            CachedAnimationView* cachedAnimationAsset = nullptr;
            Asset::AssetID resolvedClipSourceAssetId = mesh.meshAssetId;
            if (animationPlayerComp != nullptr && animationPlayerComp->animationAssetId.IsValid())
            {
                cachedAnimationAsset = GetOrLoadCachedAnimationAsset(
                    animationPlayerComp->animationAssetId,
                    assetDatabase,
                    assetRegistry,
                    assetLoader,
                    projectRoot);
            }

            if (cachedAnimationAsset != nullptr)
            {
                const std::vector<AnimationClip>* compatibleClips =
                    (resolvedMeshSkeleton != nullptr)
                    ? ResolveCompatibleAnimationClips(*cachedAnimationAsset, *resolvedMeshSkeleton)
                    : nullptr;
                if (compatibleClips != nullptr)
                {
                    resolvedClips = compatibleClips;
                    resolvedClipSourceAssetId = animationPlayerComp->animationAssetId;
                }
            }

            if (skeletalMeshComp != nullptr)
            {
                skeletalMeshComp->skeleton = resolvedMeshSkeleton;
                skeletalMeshComp->skeletonAssetId =
                    (resolvedMeshSkeleton != nullptr)
                    ? resolvedMeshSkeleton->assetId
                    : Asset::AssetID::Invalid();
            }

            if (animatorComp != nullptr)
            {
                animatorComp->clipLibrary.clear();
                std::vector<Asset::AssetID> appendedAssetIds{};
                if (resolvedClips != nullptr)
                {
                    animatorComp->clipLibrary.reserve(resolvedClips->size());
                    AppendUniqueAnimationAssetId(appendedAssetIds, resolvedClipSourceAssetId);
                    for (const AnimationClip& clip : *resolvedClips)
                    {
                        animatorComp->clipLibrary.push_back(&clip);
                    }
                }

                std::vector<Asset::AssetID> referencedAnimationAssets{};
                CollectAnimatorReferencedAnimationAssetIds(*animatorComp, referencedAnimationAssets);
                for (Asset::AssetID referencedAssetId : referencedAnimationAssets)
                {
                    if (std::find(appendedAssetIds.begin(), appendedAssetIds.end(), referencedAssetId)
                        != appendedAssetIds.end())
                    {
                        continue;
                    }

                    CachedAnimationView* referencedAnimationAsset = GetOrLoadCachedAnimationAsset(
                        referencedAssetId,
                        assetDatabase,
                        assetRegistry,
                        assetLoader,
                        projectRoot);
                    if (referencedAnimationAsset == nullptr || resolvedMeshSkeleton == nullptr)
                    {
                        continue;
                    }

                    const std::vector<AnimationClip>* compatibleReferencedClips =
                        ResolveCompatibleAnimationClips(*referencedAnimationAsset, *resolvedMeshSkeleton);
                    if (compatibleReferencedClips == nullptr)
                    {
                        continue;
                    }

                    AppendUniqueAnimationAssetId(appendedAssetIds, referencedAssetId);
                    animatorComp->clipLibrary.reserve(
                        animatorComp->clipLibrary.size() + compatibleReferencedClips->size());
                    for (const AnimationClip& clip : *compatibleReferencedClips)
                    {
                        animatorComp->clipLibrary.push_back(&clip);
                    }
                }
            }

            if (animationPlayerComp != nullptr)
            {
                if (animatorComp != nullptr)
                {
                    const auto clipInLibrary = [&](const AnimationClip* candidate) -> bool
                    {
                        if (candidate == nullptr)
                        {
                            return false;
                        }

                        return std::find(
                                   animatorComp->clipLibrary.begin(),
                                   animatorComp->clipLibrary.end(),
                                   candidate)
                            != animatorComp->clipLibrary.end();
                    };

                    const bool currentValid = clipInLibrary(animationPlayerComp->currentClip);
                    const bool nextValid = clipInLibrary(animationPlayerComp->nextClip);
                    if (!currentValid)
                    {
                        animationPlayerComp->currentClip = nullptr;
                    }
                    if (!nextValid)
                    {
                        animationPlayerComp->nextClip = nullptr;
                    }
                    if (!currentValid || !nextValid)
                    {
                        animationPlayerComp->blendDuration = 0.0f;
                        animationPlayerComp->blendTime = 0.0f;
                    }
                }
                else if (resolvedClips != nullptr && !resolvedClips->empty())
                {
                    animationPlayerComp->selectedClipIndex = std::clamp(
                        animationPlayerComp->selectedClipIndex,
                        0,
                        static_cast<i32>(resolvedClips->size() - 1u));

                    const AnimationClip* selectedClip =
                        &(*resolvedClips)[static_cast<usize>(animationPlayerComp->selectedClipIndex)];
                    if (animationPlayerComp->currentClip != selectedClip)
                    {
                        animationPlayerComp->currentClip = selectedClip;
                        animationPlayerComp->nextClip = nullptr;
                        animationPlayerComp->currentTime = 0.0f;
                        animationPlayerComp->blendDuration = 0.0f;
                        animationPlayerComp->blendTime = 0.0f;
                    }
                }
                else
                {
                    animationPlayerComp->currentClip = nullptr;
                    animationPlayerComp->nextClip = nullptr;
                    animationPlayerComp->selectedClipIndex = 0;
                }
            }
        });
}

void ClearSkeletalAnimationBindingCaches()
{
    s_meshViewCache.clear();
    s_animationViewCache.clear();
    s_skeletonViewCache.clear();
}

} // namespace Genesis::Scene