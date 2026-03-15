/// @file GenaReader.cpp
/// @brief Implementation of `.gena` binary parsing helpers.

#include <Genesis/Asset/GenaReader.h>

#include <Genesis/Asset/AssetRegistry.h>
#include <Genesis/Platform/FileSystem.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Memory/Allocator.h>

#include <cstring>

namespace Genesis::Asset
{

namespace
{

constexpr usize kGenaMinSize = sizeof(GenaHeader) + sizeof(GenaMetadataHeader);

[[nodiscard]] bool IsValidType(u32 rawType)
{
    GenaAssetType type = static_cast<GenaAssetType>(rawType);
    return type == GenaAssetType::Mesh
        || type == GenaAssetType::Texture
        || type == GenaAssetType::Shader
        || type == GenaAssetType::Material
        || type == GenaAssetType::Scene;
}

[[nodiscard]] bool IsRangeValid(usize offset, usize size, usize totalSize)
{
    if (offset > totalSize)
    {
        return false;
    }

    if (size > (totalSize - offset))
    {
        return false;
    }

    return true;
}

} // anonymous namespace

[[nodiscard]] Result<Array<u8>, GenaReadError>
ReadGenaFile(StringView path, Core::Memory::Allocator* allocator)
{
    if (path.IsEmpty())
    {
        return Result<Array<u8>, GenaReadError>::Err(GenaReadError::InvalidPath);
    }

    Result<Array<u8>, Platform::FileError> readResult = Platform::ReadFileBytes(path, allocator);
    if (readResult.IsError())
    {
        return Result<Array<u8>, GenaReadError>::Err(GenaReadError::FileReadFailed);
    }

    return Result<Array<u8>, GenaReadError>::Ok(static_cast<Array<u8>&&>(readResult.Value()));
}

[[nodiscard]] Result<GenaDocument, GenaReadError>
ParseGenaDocument(Span<const u8> fileBytes)
{
    if (fileBytes.Size() < kGenaMinSize)
    {
        return Result<GenaDocument, GenaReadError>::Err(GenaReadError::TruncatedData);
    }

    GenaHeader header{};
    std::memcpy(&header, fileBytes.Data(), sizeof(GenaHeader));

    if (std::memcmp(header.magic, kGenaMagic, sizeof(kGenaMagic)) != 0)
    {
        return Result<GenaDocument, GenaReadError>::Err(GenaReadError::InvalidMagic);
    }

    if (header.version != kGenaVersion)
    {
        return Result<GenaDocument, GenaReadError>::Err(GenaReadError::UnsupportedVersion);
    }

    if (!IsValidType(header.type))
    {
        return Result<GenaDocument, GenaReadError>::Err(GenaReadError::InvalidType);
    }

    usize offset = sizeof(GenaHeader);
    GenaMetadataHeader metadata{};
    std::memcpy(&metadata, fileBytes.Data() + offset, sizeof(GenaMetadataHeader));

    offset += sizeof(GenaMetadataHeader);

    usize depsByteSize = static_cast<usize>(metadata.dependencyCount) * sizeof(u64);
    if (!IsRangeValid(offset, depsByteSize, fileBytes.Size()))
    {
        return Result<GenaDocument, GenaReadError>::Err(GenaReadError::InvalidMetadata);
    }

    const u8* dependencyData = fileBytes.Data() + offset;
    offset += depsByteSize;

    usize typeMetadataSize = static_cast<usize>(metadata.typeMetadataSize);
    if (!IsRangeValid(offset, typeMetadataSize, fileBytes.Size()))
    {
        return Result<GenaDocument, GenaReadError>::Err(GenaReadError::InvalidMetadata);
    }

    const u8* typeMetadataData = fileBytes.Data() + offset;
    offset += typeMetadataSize;

    usize payloadSize = static_cast<usize>(header.dataSize);
    if (!IsRangeValid(offset, payloadSize, fileBytes.Size()))
    {
        return Result<GenaDocument, GenaReadError>::Err(GenaReadError::InvalidPayloadRange);
    }

    if ((offset + payloadSize) != fileBytes.Size())
    {
        return Result<GenaDocument, GenaReadError>::Err(GenaReadError::InvalidPayloadRange);
    }

    GenaDocument document{};
    document.header = header;
    document.metadata = metadata;
    document.dependencies = Span<const u8>(dependencyData, depsByteSize);
    document.typeMetadata = Span<const u8>(typeMetadataData, typeMetadataSize);
    document.payload = Span<const u8>(fileBytes.Data() + offset, payloadSize);

    return Result<GenaDocument, GenaReadError>::Ok(document);
}

[[nodiscard]] Result<GenaMeshView, GenaReadError>
ParseGenaMesh(const GenaDocument& document)
{
    if (static_cast<GenaAssetType>(document.header.type) != GenaAssetType::Mesh)
    {
        return Result<GenaMeshView, GenaReadError>::Err(GenaReadError::InvalidType);
    }

    if (document.typeMetadata.Size() != sizeof(GenaMeshMetadata)
        && document.typeMetadata.Size() != sizeof(GenaMeshMetadataEx))
    {
        return Result<GenaMeshView, GenaReadError>::Err(GenaReadError::InvalidMetadata);
    }

    GenaMeshMetadata metadata{};
    GenaMeshMetadataEx metadataEx{};
    const bool hasExtendedMetadata = document.typeMetadata.Size() == sizeof(GenaMeshMetadataEx);
    if (hasExtendedMetadata)
    {
        std::memcpy(&metadataEx, document.typeMetadata.Data(), sizeof(GenaMeshMetadataEx));
        metadata = metadataEx.base;
    }
    else
    {
        std::memcpy(&metadata, document.typeMetadata.Data(), sizeof(GenaMeshMetadata));
    }

    if (!IsRangeValid(metadata.vertexDataOffset, metadata.vertexDataSize, document.payload.Size())
        || !IsRangeValid(metadata.indexDataOffset, metadata.indexDataSize, document.payload.Size()))
    {
        return Result<GenaMeshView, GenaReadError>::Err(GenaReadError::InvalidPayloadRange);
    }

    if ((metadata.indexElementSize != 2) && (metadata.indexElementSize != 4))
    {
        return Result<GenaMeshView, GenaReadError>::Err(GenaReadError::InvalidMetadata);
    }

    if (hasExtendedMetadata)
    {
        const usize expectedLegacySubMeshBytes =
            static_cast<usize>(metadataEx.subMeshCount) * sizeof(GenaMeshSubMesh);
        const usize expectedExtendedSubMeshBytes =
            static_cast<usize>(metadataEx.subMeshCount) * sizeof(GenaMeshSubMeshEx);
        const usize expectedNamedSubMeshBytes =
            static_cast<usize>(metadataEx.subMeshCount) * sizeof(GenaMeshSubMeshNamedEx);

        if (metadataEx.subMeshCount > 0)
        {
            if (metadataEx.subMeshDataSize != expectedLegacySubMeshBytes
                && metadataEx.subMeshDataSize != expectedExtendedSubMeshBytes
                && metadataEx.subMeshDataSize != expectedNamedSubMeshBytes)
            {
                return Result<GenaMeshView, GenaReadError>::Err(GenaReadError::InvalidMetadata);
            }

            if (!IsRangeValid(metadataEx.subMeshDataOffset, metadataEx.subMeshDataSize, document.payload.Size()))
            {
                return Result<GenaMeshView, GenaReadError>::Err(GenaReadError::InvalidPayloadRange);
            }
        }
    }

    GenaMeshView view{};
    view.vertexCount = metadata.vertexCount;
    view.indexCount = metadata.indexCount;
    view.vertexStride = metadata.vertexStride;
    view.indexElementSize = metadata.indexElementSize;
    view.dependencies = document.dependencies;
    view.dependencyCount = document.metadata.dependencyCount;
    view.vertexData = Span<const u8>(
        document.payload.Data() + metadata.vertexDataOffset,
        metadata.vertexDataSize);
    view.indexData = Span<const u8>(
        document.payload.Data() + metadata.indexDataOffset,
        metadata.indexDataSize);
    if (hasExtendedMetadata && metadataEx.subMeshCount > 0)
    {
        view.subMeshCount = metadataEx.subMeshCount;
        view.subMeshStride = static_cast<u32>(metadataEx.subMeshDataSize / metadataEx.subMeshCount);
        view.subMeshData = Span<const u8>(
            document.payload.Data() + metadataEx.subMeshDataOffset,
            metadataEx.subMeshDataSize);
    }

    return Result<GenaMeshView, GenaReadError>::Ok(view);
}

[[nodiscard]] Result<GenaTextureView, GenaReadError>
ParseGenaTexture(const GenaDocument& document)
{
    if (static_cast<GenaAssetType>(document.header.type) != GenaAssetType::Texture)
    {
        return Result<GenaTextureView, GenaReadError>::Err(GenaReadError::InvalidType);
    }

    if (document.typeMetadata.Size() != sizeof(GenaTextureMetadata))
    {
        return Result<GenaTextureView, GenaReadError>::Err(GenaReadError::InvalidMetadata);
    }

    GenaTextureMetadata metadata{};
    std::memcpy(&metadata, document.typeMetadata.Data(), sizeof(GenaTextureMetadata));

    if (!IsRangeValid(metadata.pixelDataOffset, metadata.pixelDataSize, document.payload.Size()))
    {
        return Result<GenaTextureView, GenaReadError>::Err(GenaReadError::InvalidPayloadRange);
    }

    GenaTextureView view{};
    view.width = metadata.width;
    view.height = metadata.height;
    view.mipCount = metadata.mipCount;
    view.format = static_cast<GenaTextureFormat>(metadata.format);
    view.dependencies = document.dependencies;
    view.dependencyCount = document.metadata.dependencyCount;
    view.pixelData = Span<const u8>(
        document.payload.Data() + metadata.pixelDataOffset,
        metadata.pixelDataSize);

    return Result<GenaTextureView, GenaReadError>::Ok(view);
}

[[nodiscard]] Result<GenaDocument, GenaReadError>
ParseGenaFromRegistry(const AssetRegistry& registry, AssetHandleBase handle)
{
    Result<AssetLoadState, AssetRegistryError> stateResult = registry.GetState(handle);
    if (stateResult.IsError())
    {
        return Result<GenaDocument, GenaReadError>::Err(GenaReadError::AssetRegistryError);
    }

    if (stateResult.Value() != AssetLoadState::Loaded)
    {
        return Result<GenaDocument, GenaReadError>::Err(GenaReadError::AssetNotLoaded);
    }

    Result<Span<const u8>, AssetRegistryError> dataResult = registry.GetBinaryData(handle);
    if (dataResult.IsError())
    {
        return Result<GenaDocument, GenaReadError>::Err(GenaReadError::AssetRegistryError);
    }

    return ParseGenaDocument(dataResult.Value());
}

} // namespace Genesis::Asset
