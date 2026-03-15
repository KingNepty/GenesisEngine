#pragma once

/// @file AssetRegistry.h
/// @brief Asset catalog and load-state tracking.
/// @details Stores asset metadata, generational slot ownership, and binary
///          payload data loaded by AssetLoader.

#include <Genesis/Asset/AssetHandle.h>
#include <Genesis/Core/Result.h>
#include <Genesis/Core/Types.h>
#include <Genesis/Core/Containers/Array.h>
#include <Genesis/Core/Containers/HashMap.h>
#include <Genesis/Core/Containers/Hash.h>
#include <Genesis/Core/Containers/Span.h>
#include <Genesis/Core/String/StringId.h>
#include <Genesis/Core/String/StringView.h>

namespace Genesis::Core::Memory
{
class Allocator;
}

namespace Genesis::Asset
{

/// @brief Runtime load state for a tracked asset.
enum class AssetLoadState : u8
{
    Unloaded,
    Queued,
    Loading,
    Loaded,
    Failed,
};

/// @brief Asset registry error codes.
enum class AssetRegistryError : u8
{
    InvalidPath,
    InvalidHandle,
    TypeMismatch,
    InvalidStateTransition,
    OutOfMemory,
};

/// @brief Opaque runtime asset type identifier.
struct AssetTypeId
{
    u64 hash = 0;

    [[nodiscard]] bool operator==(AssetTypeId other) const
    {
        return hash == other.hash;
    }

    [[nodiscard]] bool operator!=(AssetTypeId other) const
    {
        return hash != other.hash;
    }
};

/// @brief Returns the unique type identifier for an asset payload type.
template<typename T>
[[nodiscard]] constexpr AssetTypeId GetAssetTypeId()
{
#if defined(_MSC_VER)
    return AssetTypeId{Fnv1aHash(__FUNCSIG__, sizeof(__FUNCSIG__) - 1)};
#else
    return AssetTypeId{Fnv1aHash(__PRETTY_FUNCTION__, sizeof(__PRETTY_FUNCTION__) - 1)};
#endif
}

/// @brief Runtime metadata and data storage for one asset slot.
struct AssetRecord
{
    StringId       assetId    = StringId{};
    AssetTypeId    typeId{};
    u32            generation = 0;
    AssetLoadState state      = AssetLoadState::Unloaded;
    u8*            binaryData = nullptr;
    usize          binarySize = 0;
};

/// @brief Asset catalog keyed by path hash with generational handles.
class AssetRegistry
{
public:
    explicit AssetRegistry(Core::Memory::Allocator* allocator);
    ~AssetRegistry();

    AssetRegistry(const AssetRegistry&) = delete;
    AssetRegistry& operator=(const AssetRegistry&) = delete;
    AssetRegistry(AssetRegistry&&) = delete;
    AssetRegistry& operator=(AssetRegistry&&) = delete;

    template<typename T>
    [[nodiscard]] Result<AssetHandle<T>, AssetRegistryError> RegisterAsset(StringView path)
    {
        if (path.IsEmpty())
        {
            return Result<AssetHandle<T>, AssetRegistryError>::Err(AssetRegistryError::InvalidPath);
        }

        StringId assetId(path);
        u32* existingIndex = m_idToIndex.Find(assetId);
        if (existingIndex)
        {
            AssetRecord& existing = m_records[*existingIndex];
            if (existing.typeId != GetAssetTypeId<T>())
            {
                return Result<AssetHandle<T>, AssetRegistryError>::Err(AssetRegistryError::TypeMismatch);
            }

            AssetHandle<T> handle{};
            handle.index = *existingIndex;
            handle.generation = existing.generation;
            return Result<AssetHandle<T>, AssetRegistryError>::Ok(handle);
        }

        u32 index = AllocateRecordIndex();
        AssetRecord& record = m_records[index];
        record.assetId = assetId;
        record.typeId = GetAssetTypeId<T>();
        record.state = AssetLoadState::Unloaded;

        m_idToIndex.Insert(assetId, index);

        AssetHandle<T> handle{};
        handle.index = index;
        handle.generation = record.generation;
        return Result<AssetHandle<T>, AssetRegistryError>::Ok(handle);
    }

    [[nodiscard]] Result<void, AssetRegistryError> UnregisterAsset(AssetHandleBase handle);
    [[nodiscard]] bool IsValid(AssetHandleBase handle) const;

    template<typename T>
    [[nodiscard]] bool IsValid(AssetHandle<T> handle) const
    {
        return IsValid(handle.ToBase()) && (GetTypeId(handle.ToBase()) == GetAssetTypeId<T>());
    }

    [[nodiscard]] Result<AssetLoadState, AssetRegistryError> GetState(AssetHandleBase handle) const;
    [[nodiscard]] Result<void, AssetRegistryError> SetState(AssetHandleBase handle, AssetLoadState newState);

    [[nodiscard]] Result<void, AssetRegistryError>
    SetBinaryData(AssetHandleBase handle, Span<const u8> bytes);

    [[nodiscard]] Result<Span<const u8>, AssetRegistryError>
    GetBinaryData(AssetHandleBase handle) const;

    [[nodiscard]] Result<usize, AssetRegistryError> GetBinarySize(AssetHandleBase handle) const;
    [[nodiscard]] AssetTypeId GetTypeId(AssetHandleBase handle) const;

    /// @brief Returns the registered handle for an asset path if present.
    /// @details Path identity matches RegisterAsset() StringId hashing.
    [[nodiscard]] AssetHandleBase FindHandleByPath(StringView path) const;

private:
    [[nodiscard]] bool IsValidTransition(AssetLoadState from, AssetLoadState to) const;
    [[nodiscard]] u32 AllocateRecordIndex();
    void ReleaseRecordBinary(AssetRecord& record);

    Core::Memory::Allocator* m_allocator = nullptr;
    Array<AssetRecord>       m_records;
    Array<u32>               m_freeIndices;
    HashMap<StringId, u32>   m_idToIndex;
};

} // namespace Genesis::Asset
