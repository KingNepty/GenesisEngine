#pragma once

/// @file GenaReader.h
/// @brief Reader/parser for `.gena` runtime binary assets.

#include <Genesis/Asset/AssetHandle.h>
#include <Genesis/Asset/GenaFormat.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Result.h>
#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/AABB.h>
#include <Genesis/Core/Math/Vec3.h>
#include <Genesis/Core/Containers/Span.h>
#include <Genesis/Core/Containers/Array.h>
#include <Genesis/Core/String/StringView.h>

#include <cstring>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#endif

namespace Genesis::Core::Memory
{
class Allocator;
}

namespace Genesis::Asset
{

namespace Detail
{

[[nodiscard]] inline bool TryCopyBytes(void* dst, const void* src, usize size)
{
    if (dst == nullptr || src == nullptr || size == 0)
    {
        return false;
    }

#if defined(_WIN32)
    __try
    {
        std::memcpy(dst, src, size);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
#else
    std::memcpy(dst, src, size);
    return true;
#endif
}

} // namespace Detail

class AssetRegistry;

/// @brief `.gena` parser error codes.
enum class GenaReadError : u8
{
    InvalidPath,
    FileReadFailed,
    InvalidMagic,
    UnsupportedVersion,
    InvalidType,
    TruncatedData,
    InvalidMetadata,
    InvalidPayloadRange,
    AssetNotLoaded,
    AssetRegistryError,
};

/// @brief Parsed top-level `.gena` view over immutable file bytes.
struct GenaDocument
{
    GenaHeader                  header{};
    GenaMetadataHeader          metadata{};
    Span<const u8>              dependencies;
    Span<const u8>              typeMetadata;
    Span<const u8>              payload;

    [[nodiscard]] u64 GetDependency(usize index) const
    {
        GEN_ASSERT(index < metadata.dependencyCount, "GenaDocument::GetDependency index out of bounds");

        u64 value = 0;
        if (!Detail::TryCopyBytes(&value, dependencies.Data() + (index * sizeof(u64)), sizeof(u64)))
        {
            return 0;
        }
        return value;
    }
};

/// @brief Parsed mesh view resolved from a `.gena` mesh document.
struct GenaMeshView
{
    u32             vertexCount = 0;
    u32             indexCount = 0;
    u32             vertexStride = 0;
    u32             indexElementSize = 0;
    Span<const u8>  dependencies;
    u32             dependencyCount = 0;
    Span<const u8>  vertexData;
    Span<const u8>  indexData;
    Span<const u8>  subMeshData;
    u32             subMeshCount = 0;
    u32             subMeshStride = 0;
    Span<const u8>  skeletonData;
    u32             skeletonBoneCount = 0;
    u32             skeletonBoneStride = 0;
    Span<const u8>  animationData;
    u32             animationClipCount = 0;
    bool            hasWindMask = false;
    GenaWindDistribution windDistribution = GenaWindDistribution::None;

    [[nodiscard]] u64 GetDependency(usize index) const
    {
        GEN_ASSERT(index < dependencyCount, "GenaMeshView::GetDependency index out of bounds");

        u64 value = 0;
        if (!Detail::TryCopyBytes(&value, dependencies.Data() + (index * sizeof(u64)), sizeof(u64)))
        {
            return 0;
        }
        return value;
    }

    [[nodiscard]] GenaMeshSubMesh GetSubMesh(usize index) const
    {
        GEN_ASSERT(index < subMeshCount, "GenaMeshView::GetSubMesh index out of bounds");
        GEN_ASSERT(subMeshStride >= sizeof(GenaMeshSubMesh), "GenaMeshView::GetSubMesh invalid submesh stride");

        GenaMeshSubMesh value{};
        if (subMeshData.Data() == nullptr || subMeshStride < sizeof(GenaMeshSubMesh))
        {
            return value;
        }

        const usize byteOffset = index * static_cast<usize>(subMeshStride);
        if (byteOffset > subMeshData.Size() || (subMeshData.Size() - byteOffset) < sizeof(GenaMeshSubMesh))
        {
            return value;
        }

        if (!Detail::TryCopyBytes(
                &value,
                subMeshData.Data() + (index * subMeshStride),
                sizeof(GenaMeshSubMesh)))
        {
            return GenaMeshSubMesh{};
        }
        return value;
    }

    [[nodiscard]] bool HasSubMeshBounds() const
    {
        return subMeshStride >= sizeof(GenaMeshSubMeshEx);
    }

    [[nodiscard]] bool HasSubMeshNames() const
    {
        return subMeshStride >= sizeof(GenaMeshSubMeshNamedEx);
    }

    [[nodiscard]] bool HasSkeleton() const
    {
        return skeletonBoneCount > 0
            && skeletonBoneStride >= sizeof(GenaSkeletonBone)
            && skeletonData.Data() != nullptr;
    }

    [[nodiscard]] bool HasAnimations() const
    {
        return animationClipCount > 0 && animationData.Data() != nullptr;
    }

    [[nodiscard]] bool HasAuthoredWindMask() const
    {
        return hasWindMask;
    }

    [[nodiscard]] AABB GetSubMeshBounds(usize index) const
    {
        GEN_ASSERT(index < subMeshCount, "GenaMeshView::GetSubMeshBounds index out of bounds");

        if (!HasSubMeshBounds() || subMeshData.Data() == nullptr)
        {
            return AABB{};
        }

        const usize byteOffset = index * static_cast<usize>(subMeshStride);
        if (byteOffset > subMeshData.Size() || (subMeshData.Size() - byteOffset) < sizeof(GenaMeshSubMeshEx))
        {
            return AABB{};
        }

        GenaMeshSubMeshEx value{};
        if (!Detail::TryCopyBytes(
                &value,
                subMeshData.Data() + (index * subMeshStride),
                sizeof(GenaMeshSubMeshEx)))
        {
            return AABB{};
        }

        return AABB(
            Vec3(value.boundsMinX, value.boundsMinY, value.boundsMinZ),
            Vec3(value.boundsMaxX, value.boundsMaxY, value.boundsMaxZ));
    }

    [[nodiscard]] bool TryGetSubMeshName(usize index, char* outName, usize outNameCapacity) const
    {
        GEN_ASSERT(index < subMeshCount, "GenaMeshView::TryGetSubMeshName index out of bounds");

        if (outName == nullptr || outNameCapacity == 0)
        {
            return false;
        }

        outName[0] = '\0';
        if (!HasSubMeshNames() || subMeshData.Data() == nullptr)
        {
            return false;
        }

        const usize byteOffset = index * static_cast<usize>(subMeshStride);
        if (byteOffset > subMeshData.Size() || (subMeshData.Size() - byteOffset) < sizeof(GenaMeshSubMeshNamedEx))
        {
            return false;
        }

        GenaMeshSubMeshNamedEx value{};
        if (!Detail::TryCopyBytes(
                &value,
                subMeshData.Data() + (index * subMeshStride),
                sizeof(GenaMeshSubMeshNamedEx)))
        {
            return false;
        }

        const usize maxCopy = outNameCapacity - 1;
        usize copyCount = 0;
        while (copyCount < maxCopy && value.name[copyCount] != '\0')
        {
            outName[copyCount] = value.name[copyCount];
            ++copyCount;
        }
        outName[copyCount] = '\0';
        return copyCount > 0;
    }
};

/// @brief Parsed texture view resolved from a `.gena` texture document.
struct GenaTextureView
{
    u32               width = 0;
    u32               height = 0;
    u32               mipCount = 0;
    GenaTextureFormat format = GenaTextureFormat::Unknown;
    Span<const u8>    dependencies;
    u32               dependencyCount = 0;
    Span<const u8>    pixelData;

    [[nodiscard]] u64 GetDependency(usize index) const
    {
        GEN_ASSERT(index < dependencyCount, "GenaTextureView::GetDependency index out of bounds");

        u64 value = 0;
        if (!Detail::TryCopyBytes(&value, dependencies.Data() + (index * sizeof(u64)), sizeof(u64)))
        {
            return 0;
        }
        return value;
    }
};

/// @brief Parsed animation view resolved from a `.gena` animation document.
struct GenaAnimationView
{
    Span<const u8> dependencies;
    u32            dependencyCount = 0;
    Span<const u8> skeletonData;
    u32            skeletonBoneCount = 0;
    Span<const u8> animationData;
    u32            animationClipCount = 0;

    [[nodiscard]] u64 GetDependency(usize index) const
    {
        GEN_ASSERT(index < dependencyCount, "GenaAnimationView::GetDependency index out of bounds");

        u64 value = 0;
        if (!Detail::TryCopyBytes(&value, dependencies.Data() + (index * sizeof(u64)), sizeof(u64)))
        {
            return 0;
        }
        return value;
    }

    [[nodiscard]] bool HasSkeleton() const
    {
        return skeletonBoneCount > 0
            && skeletonData.Data() != nullptr
            && skeletonData.Size() >= (static_cast<usize>(skeletonBoneCount) * sizeof(GenaSkeletonBone));
    }

    [[nodiscard]] bool HasAnimations() const
    {
        return animationClipCount > 0 && animationData.Data() != nullptr;
    }
};

/// @brief Parsed skeleton view resolved from a `.gena` skeleton document.
struct GenaSkeletonView
{
    Span<const u8> skeletonData;
    u32            skeletonBoneCount = 0;

    [[nodiscard]] bool HasSkeleton() const
    {
        return skeletonBoneCount > 0
            && skeletonData.Data() != nullptr
            && skeletonData.Size() >= (static_cast<usize>(skeletonBoneCount) * sizeof(GenaSkeletonBone));
    }
};

/// @brief Reads a `.gena` file from disk into memory.
[[nodiscard]] Result<Array<u8>, GenaReadError>
ReadGenaFile(StringView path, Core::Memory::Allocator* allocator);

/// @brief Parses a raw `.gena` byte span into a structured document view.
[[nodiscard]] Result<GenaDocument, GenaReadError>
ParseGenaDocument(Span<const u8> fileBytes);

/// @brief Parses mesh-specific data from a `.gena` document.
[[nodiscard]] Result<GenaMeshView, GenaReadError>
ParseGenaMesh(const GenaDocument& document);

/// @brief Parses texture-specific data from a `.gena` document.
[[nodiscard]] Result<GenaTextureView, GenaReadError>
ParseGenaTexture(const GenaDocument& document);

/// @brief Parses animation-specific data from a `.gena` document.
[[nodiscard]] Result<GenaAnimationView, GenaReadError>
ParseGenaAnimation(const GenaDocument& document);

/// @brief Parses skeleton-specific data from a `.gena` document.
[[nodiscard]] Result<GenaSkeletonView, GenaReadError>
ParseGenaSkeleton(const GenaDocument& document);

/// @brief Parses a loaded `.gena` asset directly from AssetRegistry payload data.
[[nodiscard]] Result<GenaDocument, GenaReadError>
ParseGenaFromRegistry(const AssetRegistry& registry, AssetHandleBase handle);

} // namespace Genesis::Asset
