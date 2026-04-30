#include <Genesis/Asset/GenaFormat.h>

#include <assimp/Importer.hpp>
#include <assimp/material.h>
#include <assimp/postprocess.h>
#include <assimp/scene.h>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#include <cstdint>
#include <cstring>
#include <cctype>
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <unordered_map>
#include <unordered_set>
#include <string>
#include <utility>
#include <vector>

namespace
{

using namespace Genesis::Asset;

struct MeshVertex
{
    float px;
    float py;
    float pz;
    float nx;
    float ny;
    float nz;
    float u;
    float v;
    float tx;
    float ty;
    float tz;
    float tw;
    std::uint32_t boneIndices[4] = {0, 0, 0, 0};
    float boneWeights[4] = {1.0f, 0.0f, 0.0f, 0.0f};
};

struct ImportedBone
{
    std::string name{};
    std::int32_t parentIndex = -1;
    aiMatrix4x4 inverseBindPose{};
    aiVector3D bindTranslation{0.0f, 0.0f, 0.0f};
    aiQuaternion bindRotation{};
    aiVector3D bindScale{1.0f, 1.0f, 1.0f};
};

struct ImportedVec3Key
{
    float timeSeconds = 0.0f;
    aiVector3D value{0.0f, 0.0f, 0.0f};
};

struct ImportedQuatKey
{
    float timeSeconds = 0.0f;
    aiQuaternion value{};
};

struct ImportedBoneTrack
{
    std::uint32_t boneIndex = 0;
    std::vector<ImportedVec3Key> translations{};
    std::vector<ImportedQuatKey> rotations{};
    std::vector<ImportedVec3Key> scales{};
};

struct ImportedAnimationClip
{
    std::string name{};
    float durationSeconds = 0.0f;
    std::vector<ImportedBoneTrack> channels{};
};

struct ImportedSubMesh
{
    std::uint32_t indexOffset = 0;
    std::uint32_t indexCount = 0;
    std::uint32_t materialIndex = 0;
    float boundsMinX = std::numeric_limits<float>::max();
    float boundsMinY = std::numeric_limits<float>::max();
    float boundsMinZ = std::numeric_limits<float>::max();
    float boundsMaxX = std::numeric_limits<float>::lowest();
    float boundsMaxY = std::numeric_limits<float>::lowest();
    float boundsMaxZ = std::numeric_limits<float>::lowest();
    char name[64] = {};
};

struct ImportedNodeInstance
{
    std::string nodeName{};
    std::uint32_t meshIndex = 0;
    std::uint32_t materialIndex = 0;
    aiMatrix4x4 worldTransform{};
};

enum class WindFallbackMode : std::uint8_t
{
    Uniform = 0,
    Gradient,
    Random,
};

[[nodiscard]] std::uint32_t HashWindVertexSeed(std::uint32_t value)
{
    value ^= value >> 16;
    value *= 0x7feb352dU;
    value ^= value >> 15;
    value *= 0x846ca68bU;
    value ^= value >> 16;
    return value;
}

[[nodiscard]] float HashToUnitFloat(std::uint32_t seed)
{
    const std::uint32_t hashed = HashWindVertexSeed(seed);
    return static_cast<float>(hashed & 0x00FFFFFFu) / static_cast<float>(0x00FFFFFFu);
}

[[nodiscard]] GenaWindDistribution ToWindDistribution(WindFallbackMode mode)
{
    switch (mode)
    {
        case WindFallbackMode::Uniform:
            return GenaWindDistribution::Uniform;
        case WindFallbackMode::Gradient:
            return GenaWindDistribution::Gradient;
        case WindFallbackMode::Random:
            return GenaWindDistribution::Random;
        default:
            return GenaWindDistribution::Gradient;
    }
}

void CompactContiguousSubMeshesByMaterial(std::vector<ImportedSubMesh>& subMeshes)
{
    if (subMeshes.size() <= 1)
    {
        return;
    }

    std::vector<ImportedSubMesh> compacted;
    compacted.reserve(subMeshes.size());
    compacted.push_back(subMeshes.front());

    for (std::size_t i = 1; i < subMeshes.size(); ++i)
    {
        ImportedSubMesh& prev = compacted.back();
        const ImportedSubMesh& current = subMeshes[i];

        const std::uint64_t prevRangeEnd = static_cast<std::uint64_t>(prev.indexOffset)
            + static_cast<std::uint64_t>(prev.indexCount);
        const bool contiguous = prevRangeEnd == static_cast<std::uint64_t>(current.indexOffset);
        const bool sameMaterial = prev.materialIndex == current.materialIndex;
        if (contiguous && sameMaterial)
        {
            const std::uint64_t mergedCount = static_cast<std::uint64_t>(prev.indexCount)
                + static_cast<std::uint64_t>(current.indexCount);
            if (mergedCount <= std::numeric_limits<std::uint32_t>::max())
            {
                prev.indexCount = static_cast<std::uint32_t>(mergedCount);
                prev.boundsMinX = std::min(prev.boundsMinX, current.boundsMinX);
                prev.boundsMinY = std::min(prev.boundsMinY, current.boundsMinY);
                prev.boundsMinZ = std::min(prev.boundsMinZ, current.boundsMinZ);
                prev.boundsMaxX = std::max(prev.boundsMaxX, current.boundsMaxX);
                prev.boundsMaxY = std::max(prev.boundsMaxY, current.boundsMaxY);
                prev.boundsMaxZ = std::max(prev.boundsMaxZ, current.boundsMaxZ);
                continue;
            }
        }

        compacted.push_back(current);
    }

    subMeshes.swap(compacted);
}

enum class ResolvedTextureKind : std::uint8_t
{
    None = 0,
    ExternalFile,
    Embedded,
};

struct ResolvedTextureRef
{
    ResolvedTextureKind kind = ResolvedTextureKind::None;
    std::filesystem::path filePath{};
    unsigned int embeddedIndex = 0;
    std::string rawReference;
};

[[nodiscard]] bool TryResolveExistingTexturePath(
    const std::filesystem::path& inputPath,
    const std::string& rawTexPath,
    std::filesystem::path& outPath)
{
    if (rawTexPath.empty())
    {
        return false;
    }

    std::error_code ec;
    auto existsPath = [&](const std::filesystem::path& path) -> bool
    {
        if (path.empty())
        {
            return false;
        }

        ec.clear();
        if (std::filesystem::exists(path, ec) && !ec)
        {
            outPath = std::filesystem::weakly_canonical(path, ec);
            if (ec)
            {
                outPath = path;
            }
            return true;
        }
        return false;
    };

    std::filesystem::path candidate(rawTexPath);
    if (existsPath(candidate))
    {
        return true;
    }

    if (!candidate.is_absolute())
    {
        if (existsPath(inputPath.parent_path() / candidate))
        {
            return true;
        }
    }

    // DCC tools often bake absolute texture paths from another machine.
    // Fallback by file name near the source mesh when that path is stale.
    const std::filesystem::path fileName = candidate.filename();
    if (fileName.empty())
    {
        return false;
    }

    const std::filesystem::path meshDir = inputPath.parent_path();
    if (existsPath(meshDir / fileName))
    {
        return true;
    }

    static constexpr const char* kCommonTextureDirs[] =
    {
        "textures",
        "Textures",
        "texture",
        "Texture",
        "maps",
        "Maps",
        "materials",
        "Materials",
    };
    for (const char* subdir : kCommonTextureDirs)
    {
        if (existsPath(meshDir / subdir / fileName))
        {
            return true;
        }
    }

    ec.clear();
    for (const std::filesystem::directory_entry& entry : std::filesystem::recursive_directory_iterator(meshDir, ec))
    {
        if (ec)
        {
            break;
        }
        if (!entry.is_regular_file())
        {
            continue;
        }
        if (entry.path().filename() == fileName)
        {
            outPath = entry.path();
            return true;
        }
    }

    return false;
}

[[nodiscard]] bool IsMirroredTransform(const aiMatrix4x4& transform)
{
    // Compute determinant of upper-left 3x3 to detect handedness flips.
    const float a00 = transform.a1;
    const float a01 = transform.a2;
    const float a02 = transform.a3;
    const float a10 = transform.b1;
    const float a11 = transform.b2;
    const float a12 = transform.b3;
    const float a20 = transform.c1;
    const float a21 = transform.c2;
    const float a22 = transform.c3;

    const float det =
        a00 * (a11 * a22 - a12 * a21)
        - a01 * (a10 * a22 - a12 * a20)
        + a02 * (a10 * a21 - a11 * a20);

    return det < 0.0f;
}

[[nodiscard]] std::string ToNodeName(const aiString& name)
{
    return std::string(name.C_Str() != nullptr ? name.C_Str() : "");
}

void CollectSceneNodes(
    const aiNode* node,
    std::unordered_map<std::string, const aiNode*>& outByName,
    std::unordered_map<std::string, std::string>& outParentByName)
{
    if (node == nullptr)
    {
        return;
    }

    const std::string nodeName = ToNodeName(node->mName);
    outByName[nodeName] = node;
    if (node->mParent != nullptr)
    {
        outParentByName[nodeName] = ToNodeName(node->mParent->mName);
    }

    for (unsigned int i = 0; i < node->mNumChildren; ++i)
    {
        CollectSceneNodes(node->mChildren[i], outByName, outParentByName);
    }
}

[[nodiscard]] bool ExtractSkeleton(
    const aiScene* scene,
    float scaleFactor,
    std::vector<ImportedBone>& outBones,
    std::unordered_map<std::string, std::uint32_t>& outBoneIndexByName)
{
    outBones.clear();
    outBoneIndexByName.clear();

    if (scene == nullptr || scene->mRootNode == nullptr)
    {
        return false;
    }

    std::unordered_map<std::string, const aiNode*> nodeByName;
    std::unordered_map<std::string, std::string> parentByName;
    CollectSceneNodes(scene->mRootNode, nodeByName, parentByName);

    std::unordered_set<std::string> included;
    std::unordered_map<std::string, aiMatrix4x4> inverseBindByName;

    for (unsigned int meshIndex = 0; meshIndex < scene->mNumMeshes; ++meshIndex)
    {
        const aiMesh* mesh = scene->mMeshes[meshIndex];
        if (mesh == nullptr || !mesh->HasBones())
        {
            continue;
        }

        for (unsigned int boneIdx = 0; boneIdx < mesh->mNumBones; ++boneIdx)
        {
            const aiBone* bone = mesh->mBones[boneIdx];
            if (bone == nullptr)
            {
                continue;
            }

            const std::string boneName = ToNodeName(bone->mName);
            if (boneName.empty())
            {
                continue;
            }

            included.insert(boneName);
            inverseBindByName[boneName] = bone->mOffsetMatrix;

            std::string cursor = boneName;
            while (true)
            {
                const auto parentIt = parentByName.find(cursor);
                if (parentIt == parentByName.end() || parentIt->second.empty())
                {
                    break;
                }

                const std::string& parentName = parentIt->second;
                if (!included.insert(parentName).second)
                {
                    break;
                }
                cursor = parentName;
            }
        }
    }

    if (included.empty() && scene->mNumAnimations > 0)
    {
        for (unsigned int animIndex = 0; animIndex < scene->mNumAnimations; ++animIndex)
        {
            const aiAnimation* animation = scene->mAnimations[animIndex];
            if (animation == nullptr)
            {
                continue;
            }

            for (unsigned int channelIndex = 0; channelIndex < animation->mNumChannels; ++channelIndex)
            {
                const aiNodeAnim* channel = animation->mChannels[channelIndex];
                if (channel == nullptr)
                {
                    continue;
                }

                const std::string boneName = ToNodeName(channel->mNodeName);
                if (boneName.empty())
                {
                    continue;
                }

                included.insert(boneName);

                std::string cursor = boneName;
                while (true)
                {
                    const auto parentIt = parentByName.find(cursor);
                    if (parentIt == parentByName.end() || parentIt->second.empty())
                    {
                        break;
                    }

                    const std::string& parentName = parentIt->second;
                    if (!included.insert(parentName).second)
                    {
                        break;
                    }
                    cursor = parentName;
                }
            }
        }
    }

    if (included.empty())
    {
        return false;
    }

    std::vector<std::string> ordered;
    ordered.reserve(included.size());

    std::function<void(const aiNode*)> walk = [&](const aiNode* node)
    {
        if (node == nullptr)
        {
            return;
        }

        const std::string nodeName = ToNodeName(node->mName);
        if (!nodeName.empty() && included.find(nodeName) != included.end())
        {
            ordered.push_back(nodeName);
        }

        for (unsigned int i = 0; i < node->mNumChildren; ++i)
        {
            walk(node->mChildren[i]);
        }
    };
    walk(scene->mRootNode);

    if (ordered.empty())
    {
        return false;
    }

    outBones.resize(ordered.size());
    for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(ordered.size()); ++i)
    {
        outBoneIndexByName[ordered[i]] = i;
    }

    for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(ordered.size()); ++i)
    {
        ImportedBone bone{};
        bone.name = ordered[i];

        const auto parentIt = parentByName.find(bone.name);
        if (parentIt != parentByName.end())
        {
            const auto parentIndexIt = outBoneIndexByName.find(parentIt->second);
            if (parentIndexIt != outBoneIndexByName.end())
            {
                bone.parentIndex = static_cast<std::int32_t>(parentIndexIt->second);
            }
        }

        const auto invIt = inverseBindByName.find(bone.name);
        bone.inverseBindPose = (invIt != inverseBindByName.end()) ? invIt->second : aiMatrix4x4();
        bone.inverseBindPose.a4 *= scaleFactor;
        bone.inverseBindPose.b4 *= scaleFactor;
        bone.inverseBindPose.c4 *= scaleFactor;

        const auto nodeIt = nodeByName.find(bone.name);
        if (nodeIt != nodeByName.end() && nodeIt->second != nullptr)
        {
            nodeIt->second->mTransformation.Decompose(
                bone.bindScale,
                bone.bindRotation,
                bone.bindTranslation);
            bone.bindTranslation *= scaleFactor;
        }

        outBones[i] = bone;
    }

    return true;
}

void AddInfluence(MeshVertex& vertex, std::uint32_t boneIndex, float weight)
{
    if (weight <= 0.0f)
    {
        return;
    }

    int insertSlot = -1;
    float minWeight = std::numeric_limits<float>::max();
    int minSlot = 0;

    for (int i = 0; i < 4; ++i)
    {
        if (vertex.boneWeights[i] == 0.0f)
        {
            insertSlot = i;
            break;
        }

        if (vertex.boneWeights[i] < minWeight)
        {
            minWeight = vertex.boneWeights[i];
            minSlot = i;
        }
    }

    if (insertSlot < 0)
    {
        if (weight <= minWeight)
        {
            return;
        }
        insertSlot = minSlot;
    }

    vertex.boneIndices[insertSlot] = boneIndex;
    vertex.boneWeights[insertSlot] = weight;
}

void NormalizeInfluences(MeshVertex& vertex)
{
    float sum = 0.0f;
    for (int i = 0; i < 4; ++i)
    {
        sum += vertex.boneWeights[i];
    }

    if (sum <= 1e-6f)
    {
        vertex.boneIndices[0] = 0;
        vertex.boneWeights[0] = 1.0f;
        vertex.boneIndices[1] = 0;
        vertex.boneWeights[1] = 0.0f;
        vertex.boneIndices[2] = 0;
        vertex.boneWeights[2] = 0.0f;
        vertex.boneIndices[3] = 0;
        vertex.boneWeights[3] = 0.0f;
        return;
    }

    const float inv = 1.0f / sum;
    for (int i = 0; i < 4; ++i)
    {
        vertex.boneWeights[i] *= inv;
    }
}

[[nodiscard]] float ResolveTicksPerSecond(const aiAnimation* animation)
{
    if (animation != nullptr && animation->mTicksPerSecond > 0.0)
    {
        return static_cast<float>(animation->mTicksPerSecond);
    }
    return 25.0f;
}

[[nodiscard]] float ResolveClipDurationSeconds(const aiAnimation* animation, float ticksPerSecond)
{
    if (animation == nullptr)
    {
        return 0.0f;
    }

    double durationTicks = animation->mDuration;
    if (durationTicks <= 0.0)
    {
        for (unsigned int i = 0; i < animation->mNumChannels; ++i)
        {
            const aiNodeAnim* channel = animation->mChannels[i];
            if (channel == nullptr)
            {
                continue;
            }

            if (channel->mNumPositionKeys > 0)
            {
                durationTicks = std::max(durationTicks, channel->mPositionKeys[channel->mNumPositionKeys - 1].mTime);
            }
            if (channel->mNumRotationKeys > 0)
            {
                durationTicks = std::max(durationTicks, channel->mRotationKeys[channel->mNumRotationKeys - 1].mTime);
            }
            if (channel->mNumScalingKeys > 0)
            {
                durationTicks = std::max(durationTicks, channel->mScalingKeys[channel->mNumScalingKeys - 1].mTime);
            }
        }
    }

    return static_cast<float>(durationTicks / static_cast<double>(ticksPerSecond));
}


[[nodiscard]] bool ImportTexture(
    const std::filesystem::path& inputPath,
    const std::filesystem::path& outputPath);

[[nodiscard]] bool ImportEmbeddedTexture(
    const aiScene* scene,
    unsigned int embeddedIndex,
    const std::filesystem::path& outputPath);

[[nodiscard]] bool ImportEmbeddedTextureAsImage(
    const aiScene* scene,
    unsigned int embeddedIndex,
    const std::filesystem::path& outputPath);

[[nodiscard]] bool WriteGenaFile(
    const std::filesystem::path& outputPath,
    GenaAssetType type,
    const void* typeMetadata,
    std::size_t typeMetadataSize,
    const std::vector<std::uint8_t>& payload);

[[nodiscard]] bool WriteNodeInstancingManifest(
    const std::filesystem::path& outputPath,
    const std::vector<ImportedNodeInstance>& instances);

void AppendNodeMeshes(
    const aiScene* scene,
    const aiNode* node,
    const aiMatrix4x4& parentTransform,
    float scaleFactor,
    bool flipUvV,
    WindFallbackMode windFallbackMode,
    std::vector<MeshVertex>& outVertices,
    std::vector<std::uint32_t>& outIndices,
    const std::unordered_map<std::string, std::uint32_t>* boneIndexByName,
    std::vector<ImportedSubMesh>* outSubMeshes,
    std::unordered_set<unsigned int>* outMaterialSlots,
    std::vector<ImportedNodeInstance>* outNodeInstances,
    bool* outHasAuthoredWindMask)
{
    if (!scene || !node)
    {
        return;
    }

    const aiMatrix4x4 worldTransform = parentTransform * node->mTransformation;
    aiMatrix3x3 normalTransform(worldTransform);
    normalTransform.Inverse();
    normalTransform.Transpose();
    const bool flipWinding = IsMirroredTransform(worldTransform);

    for (unsigned int meshRefIndex = 0; meshRefIndex < node->mNumMeshes; ++meshRefIndex)
    {
        const unsigned int meshIndex = node->mMeshes[meshRefIndex];
        if (meshIndex >= scene->mNumMeshes)
        {
            continue;
        }

        const aiMesh* mesh = scene->mMeshes[meshIndex];
        if (!mesh || mesh->mNumVertices == 0)
        {
            continue;
        }

        if (outNodeInstances != nullptr)
        {
            ImportedNodeInstance instance{};
            instance.nodeName = ToNodeName(node->mName);
            if (instance.nodeName.empty())
            {
                instance.nodeName = "Node";
            }
            instance.meshIndex = meshIndex;
            instance.materialIndex = mesh->mMaterialIndex;
            instance.worldTransform = worldTransform;
            outNodeInstances->push_back(std::move(instance));
        }

        unsigned int uvChannel = 0;
        bool hasUv = false;
        for (unsigned int channel = 0; channel < AI_MAX_NUMBER_OF_TEXTURECOORDS; ++channel)
        {
            if (mesh->HasTextureCoords(channel))
            {
                uvChannel = channel;
                hasUv = true;
                break;
            }
        }

        if (outMaterialSlots && mesh->mMaterialIndex < scene->mNumMaterials)
        {
            outMaterialSlots->insert(mesh->mMaterialIndex);
        }

        const std::uint32_t baseVertex = static_cast<std::uint32_t>(outVertices.size());
        outVertices.reserve(outVertices.size() + mesh->mNumVertices);

        bool meshHasVertexColorMask = false;
        for (unsigned int colorChannel = 0; colorChannel < AI_MAX_NUMBER_OF_COLOR_SETS; ++colorChannel)
        {
            if (mesh->HasVertexColors(colorChannel))
            {
                meshHasVertexColorMask = true;
                break;
            }
        }
        if (meshHasVertexColorMask && outHasAuthoredWindMask != nullptr)
        {
            *outHasAuthoredWindMask = true;
        }

        float minVertexY = std::numeric_limits<float>::max();
        float maxVertexY = std::numeric_limits<float>::lowest();
        if (!meshHasVertexColorMask)
        {
            for (unsigned int vertexIndex = 0; vertexIndex < mesh->mNumVertices; ++vertexIndex)
            {
                aiVector3D transformedPosition = worldTransform * mesh->mVertices[vertexIndex];
                transformedPosition *= scaleFactor;
                minVertexY = std::min(minVertexY, transformedPosition.y);
                maxVertexY = std::max(maxVertexY, transformedPosition.y);
            }
            if (minVertexY > maxVertexY)
            {
                minVertexY = 0.0f;
                maxVertexY = 1.0f;
            }
        }

        for (unsigned int vertexIndex = 0; vertexIndex < mesh->mNumVertices; ++vertexIndex)
        {
            MeshVertex vertex{};

            aiVector3D transformedPosition = worldTransform * mesh->mVertices[vertexIndex];
            transformedPosition *= scaleFactor;
            vertex.px = transformedPosition.x;
            vertex.py = transformedPosition.y;
            vertex.pz = transformedPosition.z;

            if (mesh->HasNormals())
            {
                aiVector3D transformedNormal = normalTransform * mesh->mNormals[vertexIndex];
                transformedNormal.Normalize();
                vertex.nx = transformedNormal.x;
                vertex.ny = transformedNormal.y;
                vertex.nz = transformedNormal.z;
            }

            if (hasUv)
            {
                vertex.u = mesh->mTextureCoords[uvChannel][vertexIndex].x;
                const float sourceV = mesh->mTextureCoords[uvChannel][vertexIndex].y;
                vertex.v = flipUvV ? (1.0f - sourceV) : sourceV;
            }

            if (mesh->HasTangentsAndBitangents())
            {
                const aiVector3D tangent = mesh->mTangents[vertexIndex];
                vertex.tx = tangent.x;
                vertex.ty = tangent.y;
                vertex.tz = tangent.z;
            }
            else
            {
                vertex.tx = 1.0f;
                vertex.ty = 0.0f;
                vertex.tz = 0.0f;
            }

            float windMask = 1.0f;
            if (meshHasVertexColorMask)
            {
                const aiColor4D& color = mesh->mColors[0][vertexIndex];
                windMask = std::clamp(color.r, 0.0f, 1.0f);
            }
            else
            {
                switch (windFallbackMode)
                {
                    case WindFallbackMode::Uniform:
                        windMask = 1.0f;
                        break;
                    case WindFallbackMode::Gradient:
                    {
                        const float denom = std::max(maxVertexY - minVertexY, 1.0e-4f);
                        windMask = std::clamp((vertex.py - minVertexY) / denom, 0.0f, 1.0f);
                        break;
                    }
                    case WindFallbackMode::Random:
                    {
                        const std::uint32_t seed =
                            (meshIndex * 73856093u) ^ (vertexIndex * 19349663u) ^ 0x9E3779B9u;
                        windMask = HashToUnitFloat(seed);
                        break;
                    }
                    default:
                        windMask = 1.0f;
                        break;
                }
            }

            vertex.tw = windMask;

            outVertices.push_back(vertex);
        }

        if (mesh->HasBones() && boneIndexByName != nullptr)
        {
            for (unsigned int vertexIndex = 0; vertexIndex < mesh->mNumVertices; ++vertexIndex)
            {
                MeshVertex& vertex = outVertices[baseVertex + static_cast<std::uint32_t>(vertexIndex)];
                vertex.boneIndices[0] = 0;
                vertex.boneIndices[1] = 0;
                vertex.boneIndices[2] = 0;
                vertex.boneIndices[3] = 0;
                vertex.boneWeights[0] = 0.0f;
                vertex.boneWeights[1] = 0.0f;
                vertex.boneWeights[2] = 0.0f;
                vertex.boneWeights[3] = 0.0f;
            }

            for (unsigned int boneIdx = 0; boneIdx < mesh->mNumBones; ++boneIdx)
            {
                const aiBone* bone = mesh->mBones[boneIdx];
                if (bone == nullptr)
                {
                    continue;
                }

                const std::string boneName = ToNodeName(bone->mName);
                const auto mapIt = boneIndexByName->find(boneName);
                if (mapIt == boneIndexByName->end())
                {
                    continue;
                }

                const std::uint32_t skeletonBoneIndex = mapIt->second;
                for (unsigned int weightIdx = 0; weightIdx < bone->mNumWeights; ++weightIdx)
                {
                    const aiVertexWeight& influence = bone->mWeights[weightIdx];
                    if (influence.mVertexId >= mesh->mNumVertices)
                    {
                        continue;
                    }

                    MeshVertex& vertex = outVertices[baseVertex + static_cast<std::uint32_t>(influence.mVertexId)];
                    AddInfluence(vertex, skeletonBoneIndex, influence.mWeight);
                }
            }

            for (unsigned int vertexIndex = 0; vertexIndex < mesh->mNumVertices; ++vertexIndex)
            {
                NormalizeInfluences(outVertices[baseVertex + static_cast<std::uint32_t>(vertexIndex)]);
            }
        }

        outIndices.reserve(outIndices.size() + (mesh->mNumFaces * 3u));
        const std::uint32_t subMeshIndexOffset = static_cast<std::uint32_t>(outIndices.size());
        ImportedSubMesh subMesh{};
        subMesh.indexOffset = subMeshIndexOffset;
        subMesh.materialIndex = mesh->mMaterialIndex;

        const char* authoredName = nullptr;
        if (mesh->mName.length > 0 && mesh->mName.C_Str()[0] != '\0')
        {
            authoredName = mesh->mName.C_Str();
        }
        else if (node->mName.length > 0 && node->mName.C_Str()[0] != '\0')
        {
            authoredName = node->mName.C_Str();
        }
        else
        {
            authoredName = "SubMesh";
        }

        const std::size_t authoredNameLen = std::strlen(authoredName);
        const std::size_t copyLen = std::min(authoredNameLen, sizeof(subMesh.name) - 1);
        std::memcpy(subMesh.name, authoredName, copyLen);
        subMesh.name[copyLen] = '\0';

        const auto expandBounds = [&subMesh](const MeshVertex& vertex)
        {
            subMesh.boundsMinX = std::min(subMesh.boundsMinX, vertex.px);
            subMesh.boundsMinY = std::min(subMesh.boundsMinY, vertex.py);
            subMesh.boundsMinZ = std::min(subMesh.boundsMinZ, vertex.pz);
            subMesh.boundsMaxX = std::max(subMesh.boundsMaxX, vertex.px);
            subMesh.boundsMaxY = std::max(subMesh.boundsMaxY, vertex.py);
            subMesh.boundsMaxZ = std::max(subMesh.boundsMaxZ, vertex.pz);
        };

        for (unsigned int faceIndex = 0; faceIndex < mesh->mNumFaces; ++faceIndex)
        {
            const aiFace& face = mesh->mFaces[faceIndex];
            if (face.mNumIndices != 3)
            {
                continue;
            }

            if (face.mIndices[0] >= mesh->mNumVertices
                || face.mIndices[1] >= mesh->mNumVertices
                || face.mIndices[2] >= mesh->mNumVertices)
            {
                continue;
            }

            const std::uint32_t i0 = baseVertex + static_cast<std::uint32_t>(face.mIndices[0]);
            const std::uint32_t i1 = baseVertex + static_cast<std::uint32_t>(face.mIndices[1]);
            const std::uint32_t i2 = baseVertex + static_cast<std::uint32_t>(face.mIndices[2]);

            if (flipWinding)
            {
                outIndices.push_back(i0);
                outIndices.push_back(i2);
                outIndices.push_back(i1);
            }
            else
            {
                outIndices.push_back(i0);
                outIndices.push_back(i1);
                outIndices.push_back(i2);
            }

            expandBounds(outVertices[i0]);
            expandBounds(outVertices[i1]);
            expandBounds(outVertices[i2]);
        }

        subMesh.indexCount = static_cast<std::uint32_t>(outIndices.size()) - subMeshIndexOffset;
        if (outSubMeshes && subMesh.indexCount > 0)
        {
            outSubMeshes->push_back(subMesh);
        }
    }

    for (unsigned int childIndex = 0; childIndex < node->mNumChildren; ++childIndex)
    {
        AppendNodeMeshes(
            scene,
            node->mChildren[childIndex],
            worldTransform,
            scaleFactor,
            flipUvV,
            windFallbackMode,
            outVertices,
            outIndices,
            boneIndexByName,
            outSubMeshes,
            outMaterialSlots,
            outNodeInstances,
            outHasAuthoredWindMask);
    }
}

[[nodiscard]] bool WriteNodeInstancingManifest(
    const std::filesystem::path& outputPath,
    const std::vector<ImportedNodeInstance>& instances)
{
    std::error_code ec;
    const std::filesystem::path parent = outputPath.parent_path();
    if (!parent.empty())
    {
        std::filesystem::create_directories(parent, ec);
        if (ec)
        {
            std::cerr << "Failed to create instance manifest directory: " << parent.string() << "\n";
            return false;
        }
    }

    std::ofstream out(outputPath, std::ios::trunc);
    if (!out.is_open())
    {
        std::cerr << "Failed to open instance manifest output: " << outputPath.string() << "\n";
        return false;
    }

    out << "GENESIS_INSTANCE_MANIFEST 1\n";
    out << "COUNT " << instances.size() << "\n";
    out << "# nodeName meshIndex materialIndex m00 m01 m02 m03 m10 m11 m12 m13 m20 m21 m22 m23 m30 m31 m32 m33\n";
    for (const ImportedNodeInstance& instance : instances)
    {
        out << "I "
            << instance.nodeName << ' '
            << instance.meshIndex << ' '
            << instance.materialIndex;

        const aiMatrix4x4& m = instance.worldTransform;
        out << ' ' << m.a1 << ' ' << m.a2 << ' ' << m.a3 << ' ' << m.a4
            << ' ' << m.b1 << ' ' << m.b2 << ' ' << m.b3 << ' ' << m.b4
            << ' ' << m.c1 << ' ' << m.c2 << ' ' << m.c3 << ' ' << m.c4
            << ' ' << m.d1 << ' ' << m.d2 << ' ' << m.d3 << ' ' << m.d4
            << "\n";
    }

    return true;
}

[[nodiscard]] std::string SanitizeToken(const std::string& value)
{
    std::string sanitized;
    sanitized.reserve(value.size());
    for (char c : value)
    {
        const bool alphaNum = (c >= 'a' && c <= 'z')
                            || (c >= 'A' && c <= 'Z')
                            || (c >= '0' && c <= '9');
        if (alphaNum || c == '_' || c == '-')
        {
            sanitized.push_back(c);
        }
        else
        {
            sanitized.push_back('_');
        }
    }

    if (sanitized.empty())
    {
        return "slot";
    }
    return sanitized;
}

[[nodiscard]] bool TryResolveMaterialTexturePath(
    const aiScene* scene,
    const std::filesystem::path& inputPath,
    const aiMaterial* material,
    ResolvedTextureRef& outTextureRef)
{
    if (!scene || !material)
    {
        return false;
    }

    aiString texturePath;
    bool hasTexture = false;

#ifdef AI_MATKEY_BASE_COLOR_TEXTURE
    if (material->GetTextureCount(aiTextureType_BASE_COLOR) > 0
        && material->GetTexture(aiTextureType_BASE_COLOR, 0, &texturePath) == AI_SUCCESS)
    {
        hasTexture = true;
    }
#endif

    if (!hasTexture
        && material->GetTextureCount(aiTextureType_DIFFUSE) > 0
        && material->GetTexture(aiTextureType_DIFFUSE, 0, &texturePath) == AI_SUCCESS)
    {
        hasTexture = true;
    }

    if (!hasTexture)
    {
        return false;
    }

    const std::string rawTexPath(texturePath.C_Str());
    if (rawTexPath.empty())
    {
        return false;
    }

    outTextureRef = ResolvedTextureRef{};
    outTextureRef.rawReference = rawTexPath;

    if (rawTexPath[0] == '*')
    {
        if (rawTexPath.size() < 2)
        {
            return false;
        }

        unsigned int embeddedIndex = 0;
        for (std::size_t i = 1; i < rawTexPath.size(); ++i)
        {
            const char c = rawTexPath[i];
            if (c < '0' || c > '9')
            {
                return false;
            }
            embeddedIndex = embeddedIndex * 10u + static_cast<unsigned int>(c - '0');
        }

        if (embeddedIndex >= scene->mNumTextures)
        {
            return false;
        }

        outTextureRef.kind = ResolvedTextureKind::Embedded;
        outTextureRef.embeddedIndex = embeddedIndex;
        return true;
    }

    std::filesystem::path resolvedPath;
    if (!TryResolveExistingTexturePath(inputPath, rawTexPath, resolvedPath))
    {
        return false;
    }

    outTextureRef.kind = ResolvedTextureKind::ExternalFile;
    outTextureRef.filePath = resolvedPath;
    return true;
}

[[nodiscard]] bool TryResolveMaterialNormalTexturePath(
    const aiScene* scene,
    const std::filesystem::path& inputPath,
    const aiMaterial* material,
    ResolvedTextureRef& outTextureRef)
{
    if (!scene || !material)
    {
        return false;
    }

    aiString texturePath;
    bool hasTexture = false;

    if (material->GetTextureCount(aiTextureType_NORMALS) > 0
        && material->GetTexture(aiTextureType_NORMALS, 0, &texturePath) == AI_SUCCESS)
    {
        hasTexture = true;
    }

    if (!hasTexture
        && material->GetTextureCount(aiTextureType_HEIGHT) > 0
        && material->GetTexture(aiTextureType_HEIGHT, 0, &texturePath) == AI_SUCCESS)
    {
        hasTexture = true;
    }

    if (!hasTexture)
    {
        return false;
    }

    const std::string rawTexPath(texturePath.C_Str());
    if (rawTexPath.empty())
    {
        return false;
    }

    outTextureRef = ResolvedTextureRef{};
    outTextureRef.rawReference = rawTexPath;

    if (rawTexPath[0] == '*')
    {
        if (rawTexPath.size() < 2)
        {
            return false;
        }

        unsigned int embeddedIndex = 0;
        for (std::size_t i = 1; i < rawTexPath.size(); ++i)
        {
            const char c = rawTexPath[i];
            if (c < '0' || c > '9')
            {
                return false;
            }
            embeddedIndex = embeddedIndex * 10u + static_cast<unsigned int>(c - '0');
        }

        if (embeddedIndex >= scene->mNumTextures)
        {
            return false;
        }

        outTextureRef.kind = ResolvedTextureKind::Embedded;
        outTextureRef.embeddedIndex = embeddedIndex;
        return true;
    }

    std::filesystem::path resolvedPath;
    if (!TryResolveExistingTexturePath(inputPath, rawTexPath, resolvedPath))
    {
        return false;
    }

    outTextureRef.kind = ResolvedTextureKind::ExternalFile;
    outTextureRef.filePath = resolvedPath;
    return true;
}

[[nodiscard]] bool ImportTextureFromRgbaPixels(
    const std::uint8_t* rgbaPixels,
    int width,
    int height,
    const std::string& sourceLabel,
    const std::filesystem::path& outputPath)
{
    if (!rgbaPixels || width <= 0 || height <= 0)
    {
        return false;
    }

    const std::size_t pixelBytes = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u;
    std::vector<std::uint8_t> payload(pixelBytes);
    std::memcpy(payload.data(), rgbaPixels, pixelBytes);

    GenaTextureMetadata textureMetadata{};
    textureMetadata.width = static_cast<std::uint32_t>(width);
    textureMetadata.height = static_cast<std::uint32_t>(height);
    textureMetadata.mipCount = 1;
    textureMetadata.format = static_cast<std::uint32_t>(GenaTextureFormat::RGBA8Unorm);
    textureMetadata.pixelDataOffset = 0;
    textureMetadata.pixelDataSize = static_cast<std::uint32_t>(pixelBytes);

    if (!WriteGenaFile(outputPath, GenaAssetType::Texture, &textureMetadata, sizeof(textureMetadata), payload))
    {
        return false;
    }

    std::cout << "Imported texture: " << sourceLabel << " -> " << outputPath.string() << "\n";
    std::cout << "  Size: " << width << "x" << height << " RGBA8\n";
    return true;
}

[[nodiscard]] bool ExportTextureFromRgbaPixelsAsPng(
    const std::uint8_t* rgbaPixels,
    int width,
    int height,
    const std::filesystem::path& outputPath,
    const std::string& sourceLabel)
{
    if (!rgbaPixels || width <= 0 || height <= 0)
    {
        return false;
    }

    std::filesystem::create_directories(outputPath.parent_path());
    const std::string outputUtf8 = outputPath.string();
    const int strideBytes = width * 4;
    const int writeOk = stbi_write_png(outputUtf8.c_str(), width, height, 4, rgbaPixels, strideBytes);
    if (writeOk == 0)
    {
        std::cerr << "Failed to write extracted texture image: " << outputPath.string() << "\n";
        return false;
    }

    std::cout << "Extracted texture: " << sourceLabel << " -> " << outputPath.string() << "\n";
    std::cout << "  Size: " << width << "x" << height << " RGBA8\n";
    return true;
}

[[nodiscard]] bool ImportEmbeddedTexture(
    const aiScene* scene,
    unsigned int embeddedIndex,
    const std::filesystem::path& outputPath)
{
    if (!scene || embeddedIndex >= scene->mNumTextures)
    {
        return false;
    }

    const aiTexture* texture = scene->mTextures[embeddedIndex];
    if (!texture)
    {
        return false;
    }

    if (texture->mHeight == 0)
    {
        const int compressedBytes = static_cast<int>(texture->mWidth);
        if (compressedBytes <= 0)
        {
            return false;
        }

        int width = 0;
        int height = 0;
        int channels = 0;
        stbi_uc* pixels = stbi_load_from_memory(
            reinterpret_cast<const stbi_uc*>(texture->pcData),
            compressedBytes,
            &width,
            &height,
            &channels,
            4);
        if (!pixels)
        {
            std::cerr << "Failed to decode embedded compressed texture *" << embeddedIndex << "\n";
            return false;
        }

        const bool ok = ImportTextureFromRgbaPixels(
            pixels,
            width,
            height,
            std::string("embedded*") + std::to_string(embeddedIndex),
            outputPath);
        stbi_image_free(pixels);
        return ok;
    }

    const int width = static_cast<int>(texture->mWidth);
    const int height = static_cast<int>(texture->mHeight);
    if (width <= 0 || height <= 0)
    {
        return false;
    }

    const std::size_t pixelCount = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    std::vector<std::uint8_t> rgba(pixelCount * 4u);
    for (std::size_t i = 0; i < pixelCount; ++i)
    {
        const aiTexel texel = texture->pcData[i];
        rgba[i * 4u + 0u] = texel.r;
        rgba[i * 4u + 1u] = texel.g;
        rgba[i * 4u + 2u] = texel.b;
        rgba[i * 4u + 3u] = texel.a;
    }

    return ImportTextureFromRgbaPixels(
        rgba.data(),
        width,
        height,
        std::string("embedded*") + std::to_string(embeddedIndex),
        outputPath);
}

[[nodiscard]] bool ImportEmbeddedTextureAsImage(
    const aiScene* scene,
    unsigned int embeddedIndex,
    const std::filesystem::path& outputPath)
{
    if (!scene || embeddedIndex >= scene->mNumTextures)
    {
        return false;
    }

    const aiTexture* texture = scene->mTextures[embeddedIndex];
    if (!texture)
    {
        return false;
    }

    if (texture->mHeight == 0)
    {
        const int compressedBytes = static_cast<int>(texture->mWidth);
        if (compressedBytes <= 0)
        {
            return false;
        }

        int width = 0;
        int height = 0;
        int channels = 0;
        stbi_uc* pixels = stbi_load_from_memory(
            reinterpret_cast<const stbi_uc*>(texture->pcData),
            compressedBytes,
            &width,
            &height,
            &channels,
            4);
        if (!pixels)
        {
            std::cerr << "Failed to decode embedded compressed texture *" << embeddedIndex << "\n";
            return false;
        }

        const bool ok = ExportTextureFromRgbaPixelsAsPng(
            pixels,
            width,
            height,
            outputPath,
            std::string("embedded*") + std::to_string(embeddedIndex));
        stbi_image_free(pixels);
        return ok;
    }

    const int width = static_cast<int>(texture->mWidth);
    const int height = static_cast<int>(texture->mHeight);
    if (width <= 0 || height <= 0)
    {
        return false;
    }

    const std::size_t pixelCount = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    std::vector<std::uint8_t> rgba(pixelCount * 4u);
    for (std::size_t i = 0; i < pixelCount; ++i)
    {
        const aiTexel texel = texture->pcData[i];
        rgba[i * 4u + 0u] = texel.r;
        rgba[i * 4u + 1u] = texel.g;
        rgba[i * 4u + 2u] = texel.b;
        rgba[i * 4u + 3u] = texel.a;
    }

    return ExportTextureFromRgbaPixelsAsPng(
        rgba.data(),
        width,
        height,
        outputPath,
        std::string("embedded*") + std::to_string(embeddedIndex));
}

[[nodiscard]] bool ExportExternalTextureAsImage(
    const std::filesystem::path& sourceTexturePath,
    const std::filesystem::path& outputPath)
{
    std::filesystem::create_directories(outputPath.parent_path());
    std::error_code ec;
    std::filesystem::copy_file(
        sourceTexturePath,
        outputPath,
        std::filesystem::copy_options::overwrite_existing,
        ec);
    if (!ec)
    {
        std::cout << "Extracted texture: " << sourceTexturePath.string() << " -> " << outputPath.string() << "\n";
        return true;
    }

    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_uc* pixels = stbi_load(sourceTexturePath.string().c_str(), &width, &height, &channels, 4);
    if (!pixels)
    {
        return false;
    }

    const bool ok = ExportTextureFromRgbaPixelsAsPng(
        pixels,
        width,
        height,
        outputPath,
        sourceTexturePath.string());
    stbi_image_free(pixels);
    return ok;
}

void WriteMaterialSlotGmat(
    const std::filesystem::path& outputPath,
    const aiMaterial* material,
    const std::string& albedoTextureFileName,
    const std::string& normalTextureFileName)
{
    if (!material)
    {
        return;
    }

    // Preserve authored material values on reimport. Existing extracted material
    // files should only be replaced when explicitly edited by the user.
    if (std::filesystem::exists(outputPath))
    {
        return;
    }

    std::filesystem::create_directories(outputPath.parent_path());

    aiColor4D baseColor(1.0f, 1.0f, 1.0f, 1.0f);
#ifdef AI_MATKEY_BASE_COLOR
    if (aiGetMaterialColor(material, AI_MATKEY_BASE_COLOR, &baseColor) != AI_SUCCESS)
#endif
    {
        static_cast<void>(aiGetMaterialColor(material, AI_MATKEY_COLOR_DIFFUSE, &baseColor));
    }

    float roughness = 0.5f;
    float metallic = 0.0f;
    float specular = 0.5f;
    static_cast<void>(aiGetMaterialFloat(material, AI_MATKEY_ROUGHNESS_FACTOR, &roughness));
    static_cast<void>(aiGetMaterialFloat(material, AI_MATKEY_METALLIC_FACTOR, &metallic));
    static_cast<void>(aiGetMaterialFloat(material, AI_MATKEY_SPECULAR_FACTOR, &specular));

    std::ofstream file(outputPath, std::ios::binary);
    if (!file.is_open())
    {
        std::cerr << "Failed to write material slot file: " << outputPath.string() << "\n";
        return;
    }

    file << "GENESIS_GMAT 1\n";
    file << "materialType=0\n";
    file << "alphaType=0\n";
    file << "roughness=" << roughness << "\n";
    file << "specular=" << specular << "\n";
    file << "metallic=" << metallic << "\n";
    file << "alphaCutoff=0.5\n";
    file << "baseColor="
         << baseColor.r << " "
         << baseColor.g << " "
         << baseColor.b << " "
         << baseColor.a << "\n";
    file << "textureIndex=0\n";
    if (!albedoTextureFileName.empty())
    {
        file << "albedoTexture=" << albedoTextureFileName << "\n";
    }
    if (!normalTextureFileName.empty())
    {
        file << "normalTexture=" << normalTextureFileName << "\n";
    }
}

void ImportMaterialSlotsAndTextures(
    const aiScene* scene,
    const std::filesystem::path& inputPath,
    const std::filesystem::path& extractionRoot,
    bool extractTextures,
    bool extractMaterials,
    const std::vector<unsigned int>& compactToSourceMaterialSlots)
{
    if (!scene || compactToSourceMaterialSlots.empty() || (!extractTextures && !extractMaterials))
    {
        return;
    }

    const std::filesystem::path outputDir = extractionRoot;
    std::filesystem::create_directories(outputDir);
    const std::string meshStem = SanitizeToken(inputPath.stem().string());

    // Clear previous generated texture artifacts for this mesh so slot mapping
    // stays one-to-one across reimports, but keep existing material files.
    {
        std::error_code ec;
        for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(outputDir, ec))
        {
            if (ec || !entry.is_regular_file())
            {
                continue;
            }

            const std::string fileName = entry.path().filename().string();
            const std::string prefix = meshStem + "_mat";
            if (fileName.rfind(prefix, 0) != 0)
            {
                continue;
            }

            const std::string ext = entry.path().extension().string();
            if (ext == ".gmat")
            {
                continue;
            }

            if (!extractTextures)
            {
                continue;
            }

            std::filesystem::remove(entry.path(), ec);
            ec.clear();
        }
    }

    std::unordered_map<std::string, std::string> importedTextureOutputs;

    for (unsigned int compactSlotIndex = 0;
         compactSlotIndex < static_cast<unsigned int>(compactToSourceMaterialSlots.size());
         ++compactSlotIndex)
    {
        const unsigned int sourceSlotIndex = compactToSourceMaterialSlots[compactSlotIndex];
        if (sourceSlotIndex >= scene->mNumMaterials)
        {
            continue;
        }

        const aiMaterial* material = scene->mMaterials[sourceSlotIndex];
        if (!material)
        {
            continue;
        }

        aiString materialName;
        const bool hasName = material->Get(AI_MATKEY_NAME, materialName) == AI_SUCCESS;
        const std::string slotName = hasName ? materialName.C_Str() : ("slot" + std::to_string(compactSlotIndex));
        const std::string sanitizedSlotName = SanitizeToken(slotName);

        std::string albedoTextureFileName;
        std::string normalTextureFileName;

        const auto importTextureForSlot = [&](const ResolvedTextureRef& textureRef,
                                              const char* mapSuffix,
                                              std::string& outTextureFileName)
        {
            std::string sourceTextureKey;
            std::string texStem;
            bool importOk = false;
            std::string importErrorLabel;

            if (textureRef.kind == ResolvedTextureKind::ExternalFile)
            {
                sourceTextureKey = std::string("file:") + textureRef.filePath.generic_string();
                texStem = SanitizeToken(textureRef.filePath.stem().string());
                importErrorLabel = textureRef.filePath.string();
            }
            else if (textureRef.kind == ResolvedTextureKind::Embedded)
            {
                sourceTextureKey = std::string("embedded:") + std::to_string(textureRef.embeddedIndex);
                texStem = std::string("embedded") + std::to_string(textureRef.embeddedIndex);
                importErrorLabel = std::string("embedded*") + std::to_string(textureRef.embeddedIndex);
            }
            else
            {
                sourceTextureKey.clear();
            }

            if (sourceTextureKey.empty())
            {
                return;
            }

            sourceTextureKey += std::string("|") + mapSuffix;

            auto importedIt = importedTextureOutputs.find(sourceTextureKey);
            if (importedIt != importedTextureOutputs.end())
            {
                outTextureFileName = importedIt->second;
            }
            else if (extractTextures)
            {
                const std::string textureOutputFileName =
                    [&]() -> std::string
                    {
                        std::string ext = ".png";
                        if (textureRef.kind == ResolvedTextureKind::ExternalFile)
                        {
                            ext = textureRef.filePath.extension().string();
                            if (ext.empty())
                            {
                                ext = ".png";
                            }
                        }
                        return meshStem + "_mat" + std::to_string(compactSlotIndex) + "_" + texStem + "_" + mapSuffix + ext;
                    }();
                const std::filesystem::path textureOutputPath = outputDir / textureOutputFileName;
                const std::filesystem::path legacyGenaPath =
                    outputDir / (meshStem + "_mat" + std::to_string(compactSlotIndex) + "_" + texStem + "_" + mapSuffix + ".gena");
                const std::filesystem::path legacyGenaSidecar =
                    outputDir / (meshStem + "_mat" + std::to_string(compactSlotIndex) + "_" + texStem + "_" + mapSuffix + ".gena.genasset");

                std::error_code removeEc;
                std::filesystem::remove(legacyGenaPath, removeEc);
                removeEc.clear();
                std::filesystem::remove(legacyGenaSidecar, removeEc);

                if (textureRef.kind == ResolvedTextureKind::ExternalFile)
                {
                    importOk = ExportExternalTextureAsImage(textureRef.filePath, textureOutputPath);
                }
                else if (textureRef.kind == ResolvedTextureKind::Embedded)
                {
                    importOk = ImportEmbeddedTextureAsImage(scene, textureRef.embeddedIndex, textureOutputPath);
                }

                if (importOk)
                {
                    outTextureFileName = textureOutputFileName;
                    importedTextureOutputs.emplace(sourceTextureKey, textureOutputFileName);
                }
                else
                {
                    std::cerr << "Warning: failed to auto-import texture for material slot "
                              << compactSlotIndex << " (" << mapSuffix << ") from " << importErrorLabel << "\n";
                }
            }
        };

        ResolvedTextureRef albedoRef{};
        if (TryResolveMaterialTexturePath(scene, inputPath, material, albedoRef))
        {
            importTextureForSlot(albedoRef, "albedo", albedoTextureFileName);
        }
        else if (material->GetTextureCount(aiTextureType_DIFFUSE) > 0
#ifdef AI_MATKEY_BASE_COLOR_TEXTURE
                 || material->GetTextureCount(aiTextureType_BASE_COLOR) > 0
#endif
        )
        {
            std::cerr << "Warning: failed to resolve albedo texture for material slot "
                  << compactSlotIndex << " (" << sanitizedSlotName << ")\n";
        }

        ResolvedTextureRef normalRef{};
        if (TryResolveMaterialNormalTexturePath(scene, inputPath, material, normalRef))
        {
            importTextureForSlot(normalRef, "normal", normalTextureFileName);
        }
        else if (material->GetTextureCount(aiTextureType_NORMALS) > 0
                 || material->GetTextureCount(aiTextureType_HEIGHT) > 0)
        {
            std::cerr << "Warning: failed to resolve normal texture for material slot "
                      << compactSlotIndex << " (" << sanitizedSlotName << ")\n";
        }

        if (extractMaterials)
        {
            const std::filesystem::path gmatPath =
                outputDir / (meshStem + "_mat" + std::to_string(compactSlotIndex) + "_" + sanitizedSlotName + ".gmat");
            WriteMaterialSlotGmat(gmatPath, material, albedoTextureFileName, normalTextureFileName);
            std::cout << "Imported material slot: " << compactSlotIndex
                      << " (source " << sourceSlotIndex << ") -> " << gmatPath.string() << "\n";
        }
    }
}

void ExtractAnimationClips(
    const aiScene* scene,
    float scaleFactor,
    const std::unordered_map<std::string, std::uint32_t>& boneIndexByName,
    std::vector<ImportedAnimationClip>& outClips)
{
    outClips.clear();

    if (scene == nullptr || scene->mNumAnimations == 0 || boneIndexByName.empty())
    {
        return;
    }

    outClips.reserve(scene->mNumAnimations);
    for (unsigned int animIndex = 0; animIndex < scene->mNumAnimations; ++animIndex)
    {
        const aiAnimation* animation = scene->mAnimations[animIndex];
        if (animation == nullptr)
        {
            continue;
        }

        ImportedAnimationClip clip{};
        clip.name = ToNodeName(animation->mName);
        if (clip.name.empty())
        {
            clip.name = std::string("Anim_") + std::to_string(animIndex);
        }

        const float ticksPerSecond = ResolveTicksPerSecond(animation);
        clip.durationSeconds = std::max(ResolveClipDurationSeconds(animation, ticksPerSecond), 0.0f);

        clip.channels.reserve(animation->mNumChannels);
        for (unsigned int channelIndex = 0; channelIndex < animation->mNumChannels; ++channelIndex)
        {
            const aiNodeAnim* channel = animation->mChannels[channelIndex];
            if (channel == nullptr)
            {
                continue;
            }

            const std::string boneName = ToNodeName(channel->mNodeName);
            const auto boneIt = boneIndexByName.find(boneName);
            if (boneIt == boneIndexByName.end())
            {
                continue;
            }

            ImportedBoneTrack track{};
            track.boneIndex = boneIt->second;

            track.translations.reserve(channel->mNumPositionKeys);
            for (unsigned int i = 0; i < channel->mNumPositionKeys; ++i)
            {
                ImportedVec3Key key{};
                key.timeSeconds = static_cast<float>(channel->mPositionKeys[i].mTime / ticksPerSecond);
                key.value = channel->mPositionKeys[i].mValue;
                key.value *= scaleFactor;
                track.translations.push_back(key);
            }

            track.rotations.reserve(channel->mNumRotationKeys);
            for (unsigned int i = 0; i < channel->mNumRotationKeys; ++i)
            {
                ImportedQuatKey key{};
                key.timeSeconds = static_cast<float>(channel->mRotationKeys[i].mTime / ticksPerSecond);
                key.value = channel->mRotationKeys[i].mValue;
                track.rotations.push_back(key);
            }

            track.scales.reserve(channel->mNumScalingKeys);
            for (unsigned int i = 0; i < channel->mNumScalingKeys; ++i)
            {
                ImportedVec3Key key{};
                key.timeSeconds = static_cast<float>(channel->mScalingKeys[i].mTime / ticksPerSecond);
                key.value = channel->mScalingKeys[i].mValue;
                track.scales.push_back(key);
            }

            clip.channels.push_back(std::move(track));
        }

        std::sort(
            clip.channels.begin(),
            clip.channels.end(),
            [](const ImportedBoneTrack& a, const ImportedBoneTrack& b)
            {
                return a.boneIndex < b.boneIndex;
            });

        outClips.push_back(std::move(clip));
    }
}

struct PackedSkeletalAnimationData
{
    std::vector<std::uint8_t> skeleton{};
    std::vector<std::uint8_t> animation{};
    std::uint32_t skeletonBoneCount = 0;
    std::uint32_t animationClipCount = 0;
};

void BuildPackedSkeletalAnimationData(
    const std::vector<ImportedBone>& skeletonBones,
    const std::vector<ImportedAnimationClip>& animationClips,
    PackedSkeletalAnimationData& outData)
{
    outData = PackedSkeletalAnimationData{};
    outData.skeletonBoneCount = static_cast<std::uint32_t>(skeletonBones.size());
    outData.animationClipCount = static_cast<std::uint32_t>(animationClips.size());

    if (!skeletonBones.empty())
    {
        std::vector<std::string> skeletonNames;
        skeletonNames.reserve(skeletonBones.size());
        std::size_t skeletonStringBytes = 0;
        for (const ImportedBone& bone : skeletonBones)
        {
            skeletonNames.push_back(bone.name);
            skeletonStringBytes += bone.name.size() + 1u;
        }

        const std::size_t skeletonTableBytes = skeletonBones.size() * sizeof(GenaSkeletonBone);
        outData.skeleton.resize(skeletonTableBytes + skeletonStringBytes);

        std::size_t skeletonStringCursor = 0;
        const std::size_t skeletonStringBase = skeletonTableBytes;
        for (std::size_t i = 0; i < skeletonBones.size(); ++i)
        {
            GenaSkeletonBone packed{};
            packed.parentIndex = skeletonBones[i].parentIndex;
            packed.nameOffset = static_cast<std::uint32_t>(skeletonStringCursor);

            const aiMatrix4x4& ibp = skeletonBones[i].inverseBindPose;
            packed.inverseBindPose[0] = ibp.a1; packed.inverseBindPose[1] = ibp.a2; packed.inverseBindPose[2] = ibp.a3; packed.inverseBindPose[3] = ibp.a4;
            packed.inverseBindPose[4] = ibp.b1; packed.inverseBindPose[5] = ibp.b2; packed.inverseBindPose[6] = ibp.b3; packed.inverseBindPose[7] = ibp.b4;
            packed.inverseBindPose[8] = ibp.c1; packed.inverseBindPose[9] = ibp.c2; packed.inverseBindPose[10] = ibp.c3; packed.inverseBindPose[11] = ibp.c4;
            packed.inverseBindPose[12] = ibp.d1; packed.inverseBindPose[13] = ibp.d2; packed.inverseBindPose[14] = ibp.d3; packed.inverseBindPose[15] = ibp.d4;

            packed.bindTranslation[0] = skeletonBones[i].bindTranslation.x;
            packed.bindTranslation[1] = skeletonBones[i].bindTranslation.y;
            packed.bindTranslation[2] = skeletonBones[i].bindTranslation.z;

            packed.bindRotation[0] = skeletonBones[i].bindRotation.x;
            packed.bindRotation[1] = skeletonBones[i].bindRotation.y;
            packed.bindRotation[2] = skeletonBones[i].bindRotation.z;
            packed.bindRotation[3] = skeletonBones[i].bindRotation.w;

            packed.bindScale[0] = skeletonBones[i].bindScale.x;
            packed.bindScale[1] = skeletonBones[i].bindScale.y;
            packed.bindScale[2] = skeletonBones[i].bindScale.z;

            std::memcpy(
                outData.skeleton.data() + (i * sizeof(GenaSkeletonBone)),
                &packed,
                sizeof(GenaSkeletonBone));

            const std::string& boneName = skeletonNames[i];
            std::memcpy(
                outData.skeleton.data() + skeletonStringBase + skeletonStringCursor,
                boneName.c_str(),
                boneName.size() + 1u);
            skeletonStringCursor += boneName.size() + 1u;
        }
    }

    if (!animationClips.empty())
    {
        std::size_t totalChannelCount = 0;
        std::size_t totalVec3TranslationCount = 0;
        std::size_t totalQuatRotationCount = 0;
        std::size_t totalVec3ScaleCount = 0;
        std::size_t animationStringBytes = 0;
        for (const ImportedAnimationClip& clip : animationClips)
        {
            totalChannelCount += clip.channels.size();
            animationStringBytes += clip.name.size() + 1u;
            for (const ImportedBoneTrack& channel : clip.channels)
            {
                totalVec3TranslationCount += channel.translations.size();
                totalQuatRotationCount += channel.rotations.size();
                totalVec3ScaleCount += channel.scales.size();
            }
        }

        outData.animation.resize(
            (animationClips.size() * sizeof(GenaAnimationClip))
            + (totalChannelCount * sizeof(GenaAnimationChannel))
            + (totalVec3TranslationCount * sizeof(GenaVec3Keyframe))
            + (totalQuatRotationCount * sizeof(GenaQuatKeyframe))
            + (totalVec3ScaleCount * sizeof(GenaVec3Keyframe))
            + animationStringBytes);

        const std::size_t clipTableOffset = 0u;
        const std::size_t channelTableOffset = clipTableOffset + (animationClips.size() * sizeof(GenaAnimationClip));
        const std::size_t translationKeysOffset = channelTableOffset + (totalChannelCount * sizeof(GenaAnimationChannel));
        const std::size_t rotationKeysOffset = translationKeysOffset + (totalVec3TranslationCount * sizeof(GenaVec3Keyframe));
        const std::size_t scaleKeysOffset = rotationKeysOffset + (totalQuatRotationCount * sizeof(GenaQuatKeyframe));
        const std::size_t stringTableOffset = scaleKeysOffset + (totalVec3ScaleCount * sizeof(GenaVec3Keyframe));

        std::size_t channelCursor = 0;
        std::size_t translationCursor = 0;
        std::size_t rotationCursor = 0;
        std::size_t scaleCursor = 0;
        std::size_t stringCursor = 0;

        for (std::size_t clipIndex = 0; clipIndex < animationClips.size(); ++clipIndex)
        {
            const ImportedAnimationClip& srcClip = animationClips[clipIndex];

            GenaAnimationClip clipMeta{};
            clipMeta.nameOffset = static_cast<std::uint32_t>(stringCursor);
            clipMeta.durationSeconds = srcClip.durationSeconds;
            clipMeta.channelOffset = static_cast<std::uint32_t>(
                channelTableOffset + (channelCursor * sizeof(GenaAnimationChannel)));
            clipMeta.channelCount = static_cast<std::uint32_t>(srcClip.channels.size());

            std::memcpy(
                outData.animation.data() + (clipIndex * sizeof(GenaAnimationClip)),
                &clipMeta,
                sizeof(GenaAnimationClip));

            std::memcpy(
                outData.animation.data() + stringTableOffset + stringCursor,
                srcClip.name.c_str(),
                srcClip.name.size() + 1u);
            stringCursor += srcClip.name.size() + 1u;

            for (const ImportedBoneTrack& srcChannel : srcClip.channels)
            {
                GenaAnimationChannel channelMeta{};
                channelMeta.boneIndex = srcChannel.boneIndex;
                channelMeta.translationOffset = static_cast<std::uint32_t>(
                    translationKeysOffset + (translationCursor * sizeof(GenaVec3Keyframe)));
                channelMeta.translationCount = static_cast<std::uint32_t>(srcChannel.translations.size());
                channelMeta.rotationOffset = static_cast<std::uint32_t>(
                    rotationKeysOffset + (rotationCursor * sizeof(GenaQuatKeyframe)));
                channelMeta.rotationCount = static_cast<std::uint32_t>(srcChannel.rotations.size());
                channelMeta.scaleOffset = static_cast<std::uint32_t>(
                    scaleKeysOffset + (scaleCursor * sizeof(GenaVec3Keyframe)));
                channelMeta.scaleCount = static_cast<std::uint32_t>(srcChannel.scales.size());

                std::memcpy(
                    outData.animation.data() + channelTableOffset + (channelCursor * sizeof(GenaAnimationChannel)),
                    &channelMeta,
                    sizeof(GenaAnimationChannel));
                ++channelCursor;

                for (const ImportedVec3Key& key : srcChannel.translations)
                {
                    GenaVec3Keyframe packed{};
                    packed.timeSeconds = key.timeSeconds;
                    packed.x = key.value.x;
                    packed.y = key.value.y;
                    packed.z = key.value.z;
                    std::memcpy(
                        outData.animation.data() + translationKeysOffset + (translationCursor * sizeof(GenaVec3Keyframe)),
                        &packed,
                        sizeof(GenaVec3Keyframe));
                    ++translationCursor;
                }

                for (const ImportedQuatKey& key : srcChannel.rotations)
                {
                    GenaQuatKeyframe packed{};
                    packed.timeSeconds = key.timeSeconds;
                    packed.x = key.value.x;
                    packed.y = key.value.y;
                    packed.z = key.value.z;
                    packed.w = key.value.w;
                    std::memcpy(
                        outData.animation.data() + rotationKeysOffset + (rotationCursor * sizeof(GenaQuatKeyframe)),
                        &packed,
                        sizeof(GenaQuatKeyframe));
                    ++rotationCursor;
                }

                for (const ImportedVec3Key& key : srcChannel.scales)
                {
                    GenaVec3Keyframe packed{};
                    packed.timeSeconds = key.timeSeconds;
                    packed.x = key.value.x;
                    packed.y = key.value.y;
                    packed.z = key.value.z;
                    std::memcpy(
                        outData.animation.data() + scaleKeysOffset + (scaleCursor * sizeof(GenaVec3Keyframe)),
                        &packed,
                        sizeof(GenaVec3Keyframe));
                    ++scaleCursor;
                }
            }
        }
    }
}

[[nodiscard]] bool WriteGenaFile(
    const std::filesystem::path& outputPath,
    GenaAssetType type,
    const void* typeMetadata,
    std::size_t typeMetadataSize,
    const std::vector<std::uint8_t>& payload)
{
    std::filesystem::create_directories(outputPath.parent_path());

    std::ofstream file(outputPath, std::ios::binary);
    if (!file.is_open())
    {
        std::cerr << "Failed to open output path: " << outputPath.string() << "\n";
        return false;
    }

    GenaHeader header{};
    header.magic[0] = kGenaMagic[0];
    header.magic[1] = kGenaMagic[1];
    header.magic[2] = kGenaMagic[2];
    header.magic[3] = kGenaMagic[3];
    header.version = kGenaVersion;
    header.type = static_cast<std::uint32_t>(type);
    header.dataSize = static_cast<std::uint32_t>(payload.size());

    GenaMetadataHeader metadata{};
    metadata.dependencyCount = 0;
    metadata.typeMetadataSize = static_cast<std::uint32_t>(typeMetadataSize);

    file.write(reinterpret_cast<const char*>(&header), sizeof(header));
    file.write(reinterpret_cast<const char*>(&metadata), sizeof(metadata));

    if (typeMetadata && typeMetadataSize > 0)
    {
        file.write(reinterpret_cast<const char*>(typeMetadata), static_cast<std::streamsize>(typeMetadataSize));
    }

    if (!payload.empty())
    {
        file.write(reinterpret_cast<const char*>(payload.data()), static_cast<std::streamsize>(payload.size()));
    }

    if (!file.good())
    {
        std::cerr << "Failed writing .gena file: " << outputPath.string() << "\n";
        return false;
    }

    return true;
}

[[nodiscard]] bool WriteSkeletonAsset(
    const std::filesystem::path& outputPath,
    const PackedSkeletalAnimationData& packedData,
    const char* warningPrefix,
    const char* successPrefix)
{
    GenaSkeletonMetadata skeletonMetadata{};
    skeletonMetadata.skeletonBoneCount = packedData.skeletonBoneCount;
    skeletonMetadata.skeletonDataOffset = 0u;
    skeletonMetadata.skeletonDataSize = static_cast<std::uint32_t>(packedData.skeleton.size());
    skeletonMetadata.reserved0 = 0u;

    if (!WriteGenaFile(
            outputPath,
            GenaAssetType::Skeleton,
            &skeletonMetadata,
            sizeof(skeletonMetadata),
            packedData.skeleton))
    {
        std::cerr << warningPrefix << outputPath.string() << "\n";
        return false;
    }

    std::cout << successPrefix << outputPath.string() << "\n";
    return true;
}

[[nodiscard]] bool ImportTexture(
    const std::filesystem::path& inputPath,
    const std::filesystem::path& outputPath)
{
    int width = 0;
    int height = 0;
    int channels = 0;

    stbi_uc* pixels = stbi_load(inputPath.string().c_str(), &width, &height, &channels, 4);
    if (!pixels)
    {
        std::cerr << "Texture load failed: " << inputPath.string() << "\n";
        return false;
    }

    const bool ok = ImportTextureFromRgbaPixels(
        pixels,
        width,
        height,
        inputPath.string(),
        outputPath);
    stbi_image_free(pixels);
    return ok;
}

[[nodiscard]] bool ImportMesh(
    const std::filesystem::path& inputPath,
    const std::filesystem::path& outputPath,
    bool generateNormals,
    bool generateTangents,
    bool joinIdenticalVerts,
    bool optimizeMeshes,
    bool importAnimations,
    bool combineMeshes,
    float scaleFactor,
    bool extractTextures,
    bool extractMaterials,
    bool preserveNodeInstancing,
    WindFallbackMode windFallbackMode)
{
    // Material auto-setup relies on extracted texture files.
    if (extractMaterials)
    {
        extractTextures = true;
    }

    std::string meshExt = inputPath.extension().string();
    for (char& c : meshExt)
    {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }

    // Most imported formats here (FBX/OBJ/DAE/GLTF/GLB) need V remap for our runtime convention.
    // Flip V on import so runtime shader sampling remains consistent across formats.
    const bool flipUvV =
        (meshExt == ".fbx" || meshExt == ".obj" || meshExt == ".dae" || meshExt == ".gltf" || meshExt == ".glb");

    unsigned int postProcessFlags = aiProcess_Triangulate;
    if (joinIdenticalVerts)
    {
        postProcessFlags |= aiProcess_JoinIdenticalVertices;
    }
    if (generateNormals)
    {
        postProcessFlags |= aiProcess_GenSmoothNormals;
    }
    if (generateTangents)
    {
        postProcessFlags |= aiProcess_CalcTangentSpace;
    }
    if (optimizeMeshes)
    {
        postProcessFlags |= aiProcess_ImproveCacheLocality;
    }

    Assimp::Importer importer;

    const aiScene* scene = importer.ReadFile(
        inputPath.string().c_str(),
        postProcessFlags);

    if (!scene)
    {
        std::cerr << "Mesh import failed: " << inputPath.string() << "\n";
        std::cerr << "Assimp error: " << importer.GetErrorString() << "\n";
        return false;
    }

    if (!scene->mRootNode)
    {
        std::cerr << "Mesh import failed: invalid scene root node\n";
        return false;
    }

    std::vector<MeshVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<ImportedSubMesh> subMeshes;
    std::unordered_set<unsigned int> usedMaterialSlots;
    std::vector<ImportedNodeInstance> nodeInstances;
    std::vector<ImportedBone> skeletonBones;
    std::unordered_map<std::string, std::uint32_t> boneIndexByName;
    const bool hasSkeleton = ExtractSkeleton(scene, scaleFactor, skeletonBones, boneIndexByName);

    std::vector<ImportedAnimationClip> animationClips;
    if (hasSkeleton && importAnimations)
    {
        ExtractAnimationClips(scene, scaleFactor, boneIndexByName, animationClips);
    }

    bool hasAuthoredWindMask = false;

    const aiMatrix4x4 identity;
    if (scene->HasMeshes() && scene->mNumMeshes > 0)
    {
        AppendNodeMeshes(
            scene,
            scene->mRootNode,
            identity,
            scaleFactor,
            flipUvV,
            windFallbackMode,
            vertices,
            indices,
            hasSkeleton ? &boneIndexByName : nullptr,
            &subMeshes,
            &usedMaterialSlots,
            preserveNodeInstancing ? &nodeInstances : nullptr,
            &hasAuthoredWindMask);
    }

    auto writeAnimationAsset =
        [](const std::filesystem::path& animationPath,
           const PackedSkeletalAnimationData& packedData,
           const char* warningPrefix,
           const char* successPrefix) -> bool
        {
            std::vector<std::uint8_t> animationPayload;
            animationPayload.reserve(packedData.skeleton.size() + packedData.animation.size());
            animationPayload.insert(
                animationPayload.end(),
                packedData.skeleton.begin(),
                packedData.skeleton.end());
            animationPayload.insert(
                animationPayload.end(),
                packedData.animation.begin(),
                packedData.animation.end());

            GenaAnimationMetadata animationMetadata{};
            animationMetadata.skeletonBoneCount = packedData.skeletonBoneCount;
            animationMetadata.skeletonDataOffset = 0u;
            animationMetadata.skeletonDataSize = static_cast<std::uint32_t>(packedData.skeleton.size());
            animationMetadata.animationClipCount = packedData.animationClipCount;
            animationMetadata.animationDataOffset = static_cast<std::uint32_t>(packedData.skeleton.size());
            animationMetadata.animationDataSize = static_cast<std::uint32_t>(packedData.animation.size());

            if (!WriteGenaFile(
                    animationPath,
                    GenaAssetType::Animation,
                    &animationMetadata,
                    sizeof(animationMetadata),
                    animationPayload))
            {
                std::cerr << warningPrefix << animationPath.string() << "\n";
                return false;
            }

            std::cout << successPrefix << animationPath.string() << "\n";
            return true;
        };

    const std::string sourceToken = SanitizeToken(inputPath.stem().string());
    const std::filesystem::path extractionRoot =
        inputPath.parent_path() / (sourceToken + "_extracted");

    auto writeStandaloneSkeletonAsset =
        [&](const PackedSkeletalAnimationData& packedData) -> void
        {
            if (packedData.skeletonBoneCount == 0u || packedData.skeleton.empty())
            {
                return;
            }

            const std::filesystem::path skeletonOutputPath =
                extractionRoot / (sourceToken + "_skeleton.gena");
            (void)WriteSkeletonAsset(
                skeletonOutputPath,
                packedData,
                "Warning: failed to write standalone skeleton asset: ",
                "  Skeleton asset: ");
        };

    auto writePerActionAnimationAssets =
        [&](const std::vector<ImportedAnimationClip>& clips) -> void
        {
            std::unordered_map<std::string, std::uint32_t> actionNameUseCount;
            std::uint32_t actionAssetsWritten = 0u;
            for (std::size_t clipIndex = 0; clipIndex < clips.size(); ++clipIndex)
            {
                std::vector<ImportedAnimationClip> singleClip;
                singleClip.push_back(clips[clipIndex]);

                PackedSkeletalAnimationData actionPacked{};
                BuildPackedSkeletalAnimationData(skeletonBones, singleClip, actionPacked);
                if (actionPacked.skeletonBoneCount == 0u || actionPacked.animationClipCount == 0u)
                {
                    continue;
                }

                std::string actionToken;
                if (clips[clipIndex].name.empty())
                {
                    actionToken = "clip_" + std::to_string(static_cast<std::uint32_t>(clipIndex));
                }
                else
                {
                    actionToken = SanitizeToken(clips[clipIndex].name);
                }

                const std::uint32_t useCount = actionNameUseCount[actionToken]++;
                if (useCount > 0u)
                {
                    actionToken += "_" + std::to_string(useCount + 1u);
                }

                const std::filesystem::path actionOutputPath =
                    extractionRoot / (sourceToken + "_action_" + actionToken + ".gena");
                if (writeAnimationAsset(
                        actionOutputPath,
                        actionPacked,
                        "Warning: failed to write animation action asset: ",
                        "  Animation action asset: "))
                {
                    ++actionAssetsWritten;
                }
            }

            std::cout << "  Animation action assets written: " << actionAssetsWritten << "\n";
        };

    if (vertices.empty() || indices.empty())
    {
        if (!hasSkeleton || animationClips.empty())
        {
            std::cerr << "Mesh import failed: no triangle geometry in scene\n";
            return false;
        }

        PackedSkeletalAnimationData animationOnlyPacked{};
        BuildPackedSkeletalAnimationData(skeletonBones, animationClips, animationOnlyPacked);
        if (animationOnlyPacked.skeletonBoneCount == 0u || animationOnlyPacked.animationClipCount == 0u)
        {
            std::cerr << "Animation import failed: no valid skeletal animation payload\n";
            return false;
        }

        writeStandaloneSkeletonAsset(animationOnlyPacked);

        if (!writeAnimationAsset(
                outputPath,
                animationOnlyPacked,
                "Warning: failed to write animation asset: ",
                "  Animation asset: "))
        {
            return false;
        }

        writePerActionAnimationAssets(animationClips);
        return true;
    }

    std::vector<unsigned int> sourceMaterialSlots;
    sourceMaterialSlots.reserve(usedMaterialSlots.size());
    for (unsigned int sourceSlot : usedMaterialSlots)
    {
        sourceMaterialSlots.push_back(sourceSlot);
    }
    std::sort(sourceMaterialSlots.begin(), sourceMaterialSlots.end());

    std::unordered_map<unsigned int, unsigned int> sourceToCompactMaterialSlot;
    sourceToCompactMaterialSlot.reserve(sourceMaterialSlots.size());
    for (unsigned int compact = 0; compact < static_cast<unsigned int>(sourceMaterialSlots.size()); ++compact)
    {
        sourceToCompactMaterialSlot[sourceMaterialSlots[compact]] = compact;
    }

    for (ImportedSubMesh& subMesh : subMeshes)
    {
        const auto it = sourceToCompactMaterialSlot.find(subMesh.materialIndex);
        if (it != sourceToCompactMaterialSlot.end())
        {
            subMesh.materialIndex = it->second;
        }
        else
        {
            subMesh.materialIndex = 0;
        }
    }

    const std::size_t sourceSubMeshCount = subMeshes.size();
    if (combineMeshes)
    {
        CompactContiguousSubMeshesByMaterial(subMeshes);
    }

    const std::size_t vertexBytes = vertices.size() * sizeof(MeshVertex);
    const std::size_t indexBytes = indices.size() * sizeof(std::uint32_t);
    const std::size_t subMeshBytes = subMeshes.size() * sizeof(GenaMeshSubMeshNamedEx);

    PackedSkeletalAnimationData packedSkeletalAnimation{};
    BuildPackedSkeletalAnimationData(skeletonBones, animationClips, packedSkeletalAnimation);

    const std::size_t skeletonBytes = packedSkeletalAnimation.skeleton.size();
    const std::size_t animationBytes = packedSkeletalAnimation.animation.size();

    std::vector<std::uint8_t> payload(vertexBytes + indexBytes + subMeshBytes + skeletonBytes + animationBytes);
    if (vertexBytes > 0)
    {
        std::memcpy(payload.data(), vertices.data(), vertexBytes);
    }
    if (indexBytes > 0)
    {
        std::memcpy(payload.data() + vertexBytes, indices.data(), indexBytes);
    }

    const std::size_t subMeshDataOffset = vertexBytes + indexBytes;
    for (std::size_t i = 0; i < subMeshes.size(); ++i)
    {
        GenaMeshSubMeshNamedEx packedSubMesh{};
        packedSubMesh.indexOffset = subMeshes[i].indexOffset;
        packedSubMesh.indexCount = subMeshes[i].indexCount;
        packedSubMesh.materialIndex = subMeshes[i].materialIndex;
        packedSubMesh.reserved0 = 0;
        packedSubMesh.boundsMinX = subMeshes[i].boundsMinX;
        packedSubMesh.boundsMinY = subMeshes[i].boundsMinY;
        packedSubMesh.boundsMinZ = subMeshes[i].boundsMinZ;
        packedSubMesh.boundsMaxX = subMeshes[i].boundsMaxX;
        packedSubMesh.boundsMaxY = subMeshes[i].boundsMaxY;
        packedSubMesh.boundsMaxZ = subMeshes[i].boundsMaxZ;
        std::memcpy(packedSubMesh.name, subMeshes[i].name, sizeof(packedSubMesh.name));

        std::memcpy(
            payload.data() + subMeshDataOffset + (i * sizeof(GenaMeshSubMeshNamedEx)),
            &packedSubMesh,
            sizeof(GenaMeshSubMeshNamedEx));
    }

    const std::size_t skeletonDataOffset = subMeshDataOffset + subMeshBytes;
    if (skeletonBytes > 0)
    {
        std::memcpy(
            payload.data() + skeletonDataOffset,
            packedSkeletalAnimation.skeleton.data(),
            skeletonBytes);
    }

    const std::size_t animationDataOffset = skeletonDataOffset + skeletonBytes;
    if (animationBytes > 0)
    {
        std::memcpy(
            payload.data() + animationDataOffset,
            packedSkeletalAnimation.animation.data(),
            animationBytes);
    }

    GenaMeshMetadataEx3 meshMetadata{};
    meshMetadata.baseEx2.baseEx.base.vertexCount = static_cast<std::uint32_t>(vertices.size());
    meshMetadata.baseEx2.baseEx.base.indexCount = static_cast<std::uint32_t>(indices.size());
    meshMetadata.baseEx2.baseEx.base.vertexStride = static_cast<std::uint32_t>(sizeof(MeshVertex));
    meshMetadata.baseEx2.baseEx.base.indexElementSize = static_cast<std::uint32_t>(sizeof(std::uint32_t));
    meshMetadata.baseEx2.baseEx.base.vertexDataOffset = 0;
    meshMetadata.baseEx2.baseEx.base.vertexDataSize = static_cast<std::uint32_t>(vertexBytes);
    meshMetadata.baseEx2.baseEx.base.indexDataOffset = static_cast<std::uint32_t>(vertexBytes);
    meshMetadata.baseEx2.baseEx.base.indexDataSize = static_cast<std::uint32_t>(indexBytes);
    meshMetadata.baseEx2.baseEx.subMeshCount = static_cast<std::uint32_t>(subMeshes.size());
    meshMetadata.baseEx2.baseEx.subMeshDataOffset = static_cast<std::uint32_t>(subMeshDataOffset);
    meshMetadata.baseEx2.baseEx.subMeshDataSize = static_cast<std::uint32_t>(subMeshBytes);
    meshMetadata.baseEx2.baseEx.reserved0 = 0;
    meshMetadata.baseEx2.skeletonBoneCount = packedSkeletalAnimation.skeletonBoneCount;
    meshMetadata.baseEx2.skeletonDataOffset = static_cast<std::uint32_t>(skeletonDataOffset);
    meshMetadata.baseEx2.skeletonDataSize = static_cast<std::uint32_t>(skeletonBytes);
    meshMetadata.baseEx2.animationClipCount = packedSkeletalAnimation.animationClipCount;
    meshMetadata.baseEx2.animationDataOffset = static_cast<std::uint32_t>(animationDataOffset);
    meshMetadata.baseEx2.animationDataSize = static_cast<std::uint32_t>(animationBytes);
    meshMetadata.hasWindMask = hasAuthoredWindMask ? 1u : 0u;
    meshMetadata.windDistribution = static_cast<std::uint32_t>(
        hasAuthoredWindMask ? GenaWindDistribution::VertexColor : ToWindDistribution(windFallbackMode));
    meshMetadata.reserved0 = 0u;
    meshMetadata.reserved1 = 0u;

    if (!WriteGenaFile(outputPath, GenaAssetType::Mesh, &meshMetadata, sizeof(meshMetadata), payload))
    {
        return false;
    }

    writeStandaloneSkeletonAsset(packedSkeletalAnimation);

    if (packedSkeletalAnimation.skeletonBoneCount > 0u
        && packedSkeletalAnimation.animationClipCount > 0u)
    {
        const std::filesystem::path animationOutputPath = extractionRoot / (sourceToken + "_animations.gena");
        (void)writeAnimationAsset(
            animationOutputPath,
            packedSkeletalAnimation,
            "Warning: failed to write standalone animation asset: ",
            "  Standalone animation asset: ");
        writePerActionAnimationAssets(animationClips);
    }

    if (preserveNodeInstancing)
    {
        const std::filesystem::path instanceManifestPath =
            extractionRoot / (SanitizeToken(inputPath.stem().string()) + "_instances.ginst");
        if (!WriteNodeInstancingManifest(instanceManifestPath, nodeInstances))
        {
            std::cerr << "Warning: failed to write node instancing manifest: "
                      << instanceManifestPath.string() << "\n";
        }
        else
        {
            std::cout << "  Node instancing manifest: " << instanceManifestPath.string() << "\n";
            std::cout << "  Preserved node instances: " << nodeInstances.size() << "\n";
        }
    }

    ImportMaterialSlotsAndTextures(
        scene,
        inputPath,
        extractionRoot,
        extractTextures,
        extractMaterials,
        sourceMaterialSlots);

    std::cout << "Imported mesh: " << inputPath.string() << " -> " << outputPath.string() << "\n";
    std::cout << "  Vertices: " << meshMetadata.baseEx2.baseEx.base.vertexCount << ", Indices: " << meshMetadata.baseEx2.baseEx.base.indexCount << "\n";
    std::cout << "  Vertex stride: " << meshMetadata.baseEx2.baseEx.base.vertexStride << " bytes\n";
    std::cout << "  Submeshes: " << meshMetadata.baseEx2.baseEx.subMeshCount << "\n";
    if (sourceSubMeshCount != subMeshes.size())
    {
        std::cout << "  Submesh compaction: " << sourceSubMeshCount << " -> " << subMeshes.size() << "\n";
    }
    std::cout << "  Material slots: " << sourceMaterialSlots.size() << "\n";
    std::cout << "  Skeleton bones: " << meshMetadata.baseEx2.skeletonBoneCount << "\n";
    std::cout << "  Animation clips: " << meshMetadata.baseEx2.animationClipCount << "\n";
    std::cout << "  Wind mask source: ";
    if (hasAuthoredWindMask)
    {
        std::cout << "VertexColor(R)\n";
    }
    else
    {
        switch (windFallbackMode)
        {
            case WindFallbackMode::Uniform:
                std::cout << "Fallback-Uniform\n";
                break;
            case WindFallbackMode::Gradient:
                std::cout << "Fallback-Gradient\n";
                break;
            case WindFallbackMode::Random:
                std::cout << "Fallback-Random\n";
                break;
            default:
                std::cout << "Fallback-Gradient\n";
                break;
        }
    }
    std::cout << "  Combine meshes: " << (combineMeshes ? "enabled" : "disabled") << "\n";
    std::cout << "  Import animations: " << (importAnimations ? "enabled" : "disabled") << "\n";
    std::cout << "  Scale factor: " << scaleFactor << "\n";
    std::cout << "  UV V flip: " << (flipUvV ? "enabled" : "disabled") << " (extension: " << meshExt << ")\n";
    return true;
}

[[nodiscard]] bool HasMeshExtension(const std::string& ext)
{
    return ext == ".gltf" || ext == ".glb" || ext == ".fbx" || ext == ".obj" || ext == ".dae";
}

[[nodiscard]] bool HasTextureExtension(const std::string& ext)
{
    return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".tga" || ext == ".bmp";
}

[[nodiscard]] bool TryParseWindFallbackMode(const std::string& rawValue, WindFallbackMode& outMode)
{
    std::string value = rawValue;
    for (char& c : value)
    {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }

    if (value == "uniform")
    {
        outMode = WindFallbackMode::Uniform;
        return true;
    }
    if (value == "gradient")
    {
        outMode = WindFallbackMode::Gradient;
        return true;
    }
    if (value == "random")
    {
        outMode = WindFallbackMode::Random;
        return true;
    }

    return false;
}

[[nodiscard]] void PrintUsage()
{
    std::cout << "GenesisImporter usage:\n";
    std::cout << "  GenesisImporter --input <file> --output <file.gena> [--type mesh|texture] [mesh options...]\n";
    std::cout << "\n";
    std::cout << "Mesh options:\n";
    std::cout << "  --generate-normals / --no-generate-normals\n";
    std::cout << "  --generate-tangents / --no-generate-tangents\n";
    std::cout << "  --join-identical-verts / --no-join-identical-verts\n";
    std::cout << "  --optimize-meshes / --no-optimize-meshes\n";
    std::cout << "  --import-animations / --no-import-animations\n";
    std::cout << "  --combine-meshes / --no-combine-meshes\n";
    std::cout << "  --extract-textures / --no-extract-textures\n";
    std::cout << "  --extract-materials / --no-extract-materials\n";
    std::cout << "  --preserve-node-instancing\n";
    std::cout << "  --wind-fallback uniform|gradient|random\n";
    std::cout << "  --scale <value>\n";
    std::cout << "\n";
    std::cout << "Examples:\n";
    std::cout << "  GenesisImporter --input hero.gltf --output hero_mesh.gena --type mesh\n";
    std::cout << "  GenesisImporter --input albedo.png --output albedo_tex.gena --type texture\n";
}

} // namespace

int main(int argc, char** argv)
{
    std::filesystem::path inputPath;
    std::filesystem::path outputPath;
    std::string typeArg;
    bool generateNormals = true;
    bool generateTangents = true;
    bool joinIdenticalVerts = true;
    bool optimizeMeshes = true;
    bool importAnimations = true;
    bool combineMeshes = true;
    bool extractTextures = true;
    bool extractMaterials = true;
    bool preserveNodeInstancing = false;
    float scaleFactor = 1.0f;
    WindFallbackMode windFallbackMode = WindFallbackMode::Gradient;

    for (int i = 1; i < argc; ++i)
    {
        const std::string arg = argv[i];

        if ((arg == "--input" || arg == "-i") && (i + 1) < argc)
        {
            inputPath = argv[++i];
        }
        else if ((arg == "--output" || arg == "-o") && (i + 1) < argc)
        {
            outputPath = argv[++i];
        }
        else if ((arg == "--type" || arg == "-t") && (i + 1) < argc)
        {
            typeArg = argv[++i];
        }
        else if (arg == "--help" || arg == "-h")
        {
            PrintUsage();
            return 0;
        }
        else if (arg == "--extract-textures")
        {
            extractTextures = true;
        }
        else if (arg == "--no-extract-textures")
        {
            extractTextures = false;
        }
        else if (arg == "--extract-materials")
        {
            extractMaterials = true;
        }
        else if (arg == "--no-extract-materials")
        {
            extractMaterials = false;
        }
        else if (arg == "--generate-normals")
        {
            generateNormals = true;
        }
        else if (arg == "--no-generate-normals")
        {
            generateNormals = false;
        }
        else if (arg == "--generate-tangents")
        {
            generateTangents = true;
        }
        else if (arg == "--no-generate-tangents")
        {
            generateTangents = false;
        }
        else if (arg == "--join-identical-verts")
        {
            joinIdenticalVerts = true;
        }
        else if (arg == "--no-join-identical-verts")
        {
            joinIdenticalVerts = false;
        }
        else if (arg == "--optimize-meshes")
        {
            optimizeMeshes = true;
        }
        else if (arg == "--no-optimize-meshes")
        {
            optimizeMeshes = false;
        }
        else if (arg == "--import-animations")
        {
            importAnimations = true;
        }
        else if (arg == "--no-import-animations")
        {
            importAnimations = false;
        }
        else if (arg == "--combine-meshes")
        {
            combineMeshes = true;
        }
        else if (arg == "--no-combine-meshes")
        {
            combineMeshes = false;
        }
        else if (arg == "--preserve-node-instancing")
        {
            preserveNodeInstancing = true;
        }
        else if (arg == "--scale" && (i + 1) < argc)
        {
            const std::string scaleArg = argv[++i];
            try
            {
                scaleFactor = std::stof(scaleArg);
            }
            catch (...)
            {
                std::cerr << "Invalid --scale value: " << scaleArg << "\n";
                return 1;
            }

            if (!(scaleFactor > 0.0f))
            {
                std::cerr << "Invalid --scale value: " << scaleArg << " (must be > 0)\n";
                return 1;
            }
        }
        else if (arg == "--wind-fallback" && (i + 1) < argc)
        {
            const std::string fallbackArg = argv[++i];
            if (!TryParseWindFallbackMode(fallbackArg, windFallbackMode))
            {
                std::cerr << "Invalid --wind-fallback value: " << fallbackArg
                          << " (expected uniform|gradient|random)\n";
                return 1;
            }
        }
        else
        {
            std::cerr << "Unknown argument: " << arg << "\n";
            PrintUsage();
            return 1;
        }
    }

    if (inputPath.empty() || outputPath.empty())
    {
        PrintUsage();
        return 1;
    }

    if (!std::filesystem::exists(inputPath))
    {
        std::cerr << "Input file does not exist: " << inputPath.string() << "\n";
        return 1;
    }

    if (typeArg.empty())
    {
        std::string ext = inputPath.extension().string();
        for (char& c : ext)
        {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }

        if (HasMeshExtension(ext))
        {
            typeArg = "mesh";
        }
        else if (HasTextureExtension(ext))
        {
            typeArg = "texture";
        }
        else
        {
            std::cerr << "Cannot infer type from extension: " << ext << "\n";
            std::cerr << "Use --type mesh|texture\n";
            return 1;
        }
    }

    bool success = false;
    if (typeArg == "mesh")
    {
        success = ImportMesh(
            inputPath,
            outputPath,
            generateNormals,
            generateTangents,
            joinIdenticalVerts,
            optimizeMeshes,
            importAnimations,
            combineMeshes,
            scaleFactor,
            extractTextures,
            extractMaterials,
            preserveNodeInstancing,
            windFallbackMode);
    }
    else if (typeArg == "texture")
    {
        success = ImportTexture(inputPath, outputPath);
    }
    else
    {
        std::cerr << "Invalid --type value: " << typeArg << " (expected mesh or texture)\n";
        return 1;
    }

    return success ? 0 : 1;
}
