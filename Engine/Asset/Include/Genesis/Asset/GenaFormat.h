#pragma once

/// @file GenaFormat.h
/// @brief Binary on-disk format definitions for `.gena` assets.
/// @details `.gena` layout is:
///          [GenaHeader]
///          [GenaMetadataHeader]
///          [dependency ids: dependencyCount * u64]
///          [type metadata: typeMetadataSize bytes]
///          [payload: dataSize bytes]

#include <Genesis/Core/Types.h>

namespace Genesis::Asset
{

/// @brief Current supported `.gena` format version.
constexpr u32 kGenaVersion = 1;

/// @brief FourCC literal for `.gena` files: "GENA".
constexpr char kGenaMagic[4] = {'G', 'E', 'N', 'A'};

/// @brief Asset kind encoded in a `.gena` file.
enum class GenaAssetType : u32
{
    Unknown  = 0,
    Mesh     = 1,
    Texture  = 2,
    Shader   = 3,
    Material = 4,
    Scene    = 5,
    Animation = 6,
    Skeleton = 7,
    Animator = 8,
};

/// @brief Optional texture pixel format metadata for imported textures.
enum class GenaTextureFormat : u32
{
    Unknown      = 0,
    R8Unorm      = 1,
    RG8Unorm     = 2,
    RGBA8Unorm   = 3,
    RGBA8Srgb    = 4,
    BGRA8Unorm   = 5,
    BGRA8Srgb    = 6,
};

/// @brief Wind mask distribution source encoded in mesh metadata.
enum class GenaWindDistribution : u32
{
    None = 0,
    Uniform = 1,
    Gradient = 2,
    Random = 3,
    VertexColor = 4,
};

/// @brief Fixed file header (16 bytes).
struct GenaHeader
{
    char magic[4];   ///< Must equal kGenaMagic.
    u32  version;    ///< File format version.
    u32  type;       ///< GenaAssetType as u32.
    u32  dataSize;   ///< Payload size in bytes.
};

/// @brief Common metadata header before dependency list and type metadata.
struct GenaMetadataHeader
{
    u32 dependencyCount;   ///< Number of u64 dependency asset ids.
    u32 typeMetadataSize;  ///< Size of the type metadata block in bytes.
};

/// @brief Mesh-specific type metadata block.
struct GenaMeshMetadata
{
    u32 vertexCount;
    u32 indexCount;
    u32 vertexStride;
    u32 indexElementSize;  ///< 2 or 4 bytes.
    u32 vertexDataOffset;  ///< Offset from payload start.
    u32 vertexDataSize;
    u32 indexDataOffset;   ///< Offset from payload start.
    u32 indexDataSize;
};

/// @brief Optional per-submesh metadata entry for mesh assets.
struct GenaMeshSubMesh
{
    u32 indexOffset;    ///< First index within the mesh index buffer.
    u32 indexCount;     ///< Number of indices for this submesh.
    u32 materialIndex;  ///< Source material slot index.
    u32 reserved0;
};

/// @brief Extended per-submesh metadata entry with local-space bounds.
/// @details Keeps the first 16 bytes identical to GenaMeshSubMesh for
///          backward-compatible range/material decoding.
struct GenaMeshSubMeshEx
{
    u32 indexOffset;    ///< First index within the mesh index buffer.
    u32 indexCount;     ///< Number of indices for this submesh.
    u32 materialIndex;  ///< Source material slot index.
    u32 reserved0;

    f32 boundsMinX;
    f32 boundsMinY;
    f32 boundsMinZ;
    f32 boundsMaxX;
    f32 boundsMaxY;
    f32 boundsMaxZ;
};

/// @brief Extended submesh metadata with authored submesh name.
/// @details First 40 bytes match GenaMeshSubMeshEx for compatibility.
struct GenaMeshSubMeshNamedEx
{
    u32 indexOffset;
    u32 indexCount;
    u32 materialIndex;
    u32 reserved0;

    f32 boundsMinX;
    f32 boundsMinY;
    f32 boundsMinZ;
    f32 boundsMaxX;
    f32 boundsMaxY;
    f32 boundsMaxZ;

    char name[64];
};

/// @brief Serialized skeleton bone entry for skinned mesh assets.
struct GenaSkeletonBone
{
    i32 parentIndex = -1;
    u32 nameOffset = 0;   ///< Byte offset into skeleton string table.

    f32 inverseBindPose[16] = {};

    f32 bindTranslation[3] = {0.0f, 0.0f, 0.0f};
    f32 reserved0 = 0.0f;

    f32 bindRotation[4] = {0.0f, 0.0f, 0.0f, 1.0f};

    f32 bindScale[3] = {1.0f, 1.0f, 1.0f};
    f32 reserved1 = 0.0f;
};

/// @brief Serialized animation clip descriptor.
struct GenaAnimationClip
{
    u32 nameOffset = 0;   ///< Byte offset into animation string table.
    f32 durationSeconds = 0.0f;
    u32 channelOffset = 0;   ///< Byte offset into animation payload.
    u32 channelCount = 0;
};

/// @brief Per-bone channel metadata inside an animation clip.
struct GenaAnimationChannel
{
    u32 boneIndex = 0;

    u32 translationOffset = 0;
    u32 translationCount = 0;

    u32 rotationOffset = 0;
    u32 rotationCount = 0;

    u32 scaleOffset = 0;
    u32 scaleCount = 0;
};

/// @brief Packed Vec3 keyframe used in animation payload.
struct GenaVec3Keyframe
{
    f32 timeSeconds = 0.0f;
    f32 x = 0.0f;
    f32 y = 0.0f;
    f32 z = 0.0f;
};

/// @brief Packed quaternion keyframe used in animation payload.
struct GenaQuatKeyframe
{
    f32 timeSeconds = 0.0f;
    f32 x = 0.0f;
    f32 y = 0.0f;
    f32 z = 0.0f;
    f32 w = 1.0f;
};

/// @brief Extended mesh metadata with optional submesh table.
/// @details Backward-compatible extension of GenaMeshMetadata.
struct GenaMeshMetadataEx
{
    GenaMeshMetadata base{};
    u32              subMeshCount = 0;
    u32              subMeshDataOffset = 0;   ///< Offset from payload start.
    u32              subMeshDataSize = 0;
    u32              reserved0 = 0;
};

/// @brief Extended mesh metadata with optional skeleton and animation tables.
/// @details Backward-compatible extension of GenaMeshMetadataEx.
struct GenaMeshMetadataEx2
{
    GenaMeshMetadataEx baseEx{};

    u32 skeletonBoneCount = 0;
    u32 skeletonDataOffset = 0;   ///< Offset from payload start.
    u32 skeletonDataSize = 0;

    u32 animationClipCount = 0;
    u32 animationDataOffset = 0;   ///< Offset from payload start.
    u32 animationDataSize = 0;
};

/// @brief Extended mesh metadata with wind-mask source information.
/// @details Backward-compatible extension of GenaMeshMetadataEx2.
struct GenaMeshMetadataEx3
{
    GenaMeshMetadataEx2 baseEx2{};

    u32 hasWindMask = 0;       ///< 1 when authored vertex-color wind mask exists.
    u32 windDistribution = 0;  ///< GenaWindDistribution as u32.
    u32 reserved0 = 0;
    u32 reserved1 = 0;
};

/// @brief Animation-specific type metadata block.
struct GenaAnimationMetadata
{
    u32 skeletonBoneCount = 0;
    u32 skeletonDataOffset = 0;   ///< Offset from payload start.
    u32 skeletonDataSize = 0;

    u32 animationClipCount = 0;
    u32 animationDataOffset = 0;  ///< Offset from payload start.
    u32 animationDataSize = 0;

    u32 reserved0 = 0;
    u32 reserved1 = 0;
};

/// @brief Skeleton-specific type metadata block.
struct GenaSkeletonMetadata
{
    u32 skeletonBoneCount = 0;
    u32 skeletonDataOffset = 0;   ///< Offset from payload start.
    u32 skeletonDataSize = 0;
    u32 reserved0 = 0;
};

/// @brief Texture-specific type metadata block.
struct GenaTextureMetadata
{
    u32 width;
    u32 height;
    u32 mipCount;
    u32 format;            ///< GenaTextureFormat as u32.
    u32 pixelDataOffset;   ///< Offset from payload start.
    u32 pixelDataSize;
    u32 reserved0;
    u32 reserved1;
};

static_assert(sizeof(GenaHeader) == 16, "GenaHeader must be 16 bytes");
static_assert(sizeof(GenaMetadataHeader) == 8, "GenaMetadataHeader must be 8 bytes");
static_assert(sizeof(GenaMeshMetadata) == 32, "GenaMeshMetadata must be 32 bytes");
static_assert(sizeof(GenaMeshSubMesh) == 16, "GenaMeshSubMesh must be 16 bytes");
static_assert(sizeof(GenaMeshSubMeshEx) == 40, "GenaMeshSubMeshEx must be 40 bytes");
static_assert(sizeof(GenaMeshSubMeshNamedEx) == 104, "GenaMeshSubMeshNamedEx must be 104 bytes");
static_assert(sizeof(GenaSkeletonBone) == 120, "GenaSkeletonBone must be 120 bytes");
static_assert(sizeof(GenaAnimationClip) == 16, "GenaAnimationClip must be 16 bytes");
static_assert(sizeof(GenaAnimationChannel) == 28, "GenaAnimationChannel must be 28 bytes");
static_assert(sizeof(GenaVec3Keyframe) == 16, "GenaVec3Keyframe must be 16 bytes");
static_assert(sizeof(GenaQuatKeyframe) == 20, "GenaQuatKeyframe must be 20 bytes");
static_assert(sizeof(GenaMeshMetadataEx) == 48, "GenaMeshMetadataEx must be 48 bytes");
static_assert(sizeof(GenaMeshMetadataEx2) == 72, "GenaMeshMetadataEx2 must be 72 bytes");
static_assert(sizeof(GenaMeshMetadataEx3) == 88, "GenaMeshMetadataEx3 must be 88 bytes");
static_assert(sizeof(GenaAnimationMetadata) == 32, "GenaAnimationMetadata must be 32 bytes");
static_assert(sizeof(GenaSkeletonMetadata) == 16, "GenaSkeletonMetadata must be 16 bytes");
static_assert(sizeof(GenaTextureMetadata) == 32, "GenaTextureMetadata must be 32 bytes");

} // namespace Genesis::Asset
