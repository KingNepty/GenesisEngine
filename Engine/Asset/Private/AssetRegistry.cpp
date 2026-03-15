/// @file AssetRegistry.cpp
/// @brief Implementation of the Genesis runtime asset registry.

#include <Genesis/Asset/AssetRegistry.h>

#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Memory/Allocator.h>

namespace Genesis::Asset
{

AssetRegistry::AssetRegistry(Core::Memory::Allocator* allocator)
    : m_allocator(allocator)
    , m_records(allocator)
    , m_freeIndices(allocator)
    , m_idToIndex(allocator)
{
    GEN_ASSERT(allocator != nullptr, "AssetRegistry: allocator must not be null");
}

AssetRegistry::~AssetRegistry()
{
    for (usize i = 0; i < m_records.Size(); ++i)
    {
        ReleaseRecordBinary(m_records[i]);
    }
}

[[nodiscard]] Result<void, AssetRegistryError> AssetRegistry::UnregisterAsset(AssetHandleBase handle)
{
    if (!IsValid(handle))
    {
        return Result<void, AssetRegistryError>::Err(AssetRegistryError::InvalidHandle);
    }

    AssetRecord& record = m_records[handle.index];
    m_idToIndex.Remove(record.assetId);

    ReleaseRecordBinary(record);

    record.assetId = StringId{};
    record.typeId = AssetTypeId{};
    record.state = AssetLoadState::Unloaded;
    ++record.generation;

    m_freeIndices.PushBack(handle.index);
    return Result<void, AssetRegistryError>::Ok();
}

[[nodiscard]] bool AssetRegistry::IsValid(AssetHandleBase handle) const
{
    if (!handle.IsValid())
    {
        return false;
    }

    if (handle.index >= m_records.Size())
    {
        return false;
    }

    const AssetRecord& record = m_records[handle.index];
    return record.assetId.IsValid() && (record.generation == handle.generation);
}

[[nodiscard]] Result<AssetLoadState, AssetRegistryError>
AssetRegistry::GetState(AssetHandleBase handle) const
{
    if (!IsValid(handle))
    {
        return Result<AssetLoadState, AssetRegistryError>::Err(AssetRegistryError::InvalidHandle);
    }

    return Result<AssetLoadState, AssetRegistryError>::Ok(m_records[handle.index].state);
}

[[nodiscard]] Result<void, AssetRegistryError>
AssetRegistry::SetState(AssetHandleBase handle, AssetLoadState newState)
{
    if (!IsValid(handle))
    {
        return Result<void, AssetRegistryError>::Err(AssetRegistryError::InvalidHandle);
    }

    AssetRecord& record = m_records[handle.index];
    if (!IsValidTransition(record.state, newState))
    {
        return Result<void, AssetRegistryError>::Err(AssetRegistryError::InvalidStateTransition);
    }

    record.state = newState;
    return Result<void, AssetRegistryError>::Ok();
}

[[nodiscard]] Result<void, AssetRegistryError>
AssetRegistry::SetBinaryData(AssetHandleBase handle, Span<const u8> bytes)
{
    if (!IsValid(handle))
    {
        return Result<void, AssetRegistryError>::Err(AssetRegistryError::InvalidHandle);
    }

    AssetRecord& record = m_records[handle.index];

    ReleaseRecordBinary(record);

    if (!bytes.IsEmpty())
    {
        void* memory = m_allocator->Allocate(bytes.Size(), alignof(u8));
        if (!memory)
        {
            return Result<void, AssetRegistryError>::Err(AssetRegistryError::OutOfMemory);
        }

        u8* dst = static_cast<u8*>(memory);
        for (usize i = 0; i < bytes.Size(); ++i)
        {
            dst[i] = bytes[i];
        }

        record.binaryData = dst;
        record.binarySize = bytes.Size();
    }

    return Result<void, AssetRegistryError>::Ok();
}

[[nodiscard]] Result<Span<const u8>, AssetRegistryError>
AssetRegistry::GetBinaryData(AssetHandleBase handle) const
{
    if (!IsValid(handle))
    {
        return Result<Span<const u8>, AssetRegistryError>::Err(AssetRegistryError::InvalidHandle);
    }

    const AssetRecord& record = m_records[handle.index];
    return Result<Span<const u8>, AssetRegistryError>::Ok(Span<const u8>(record.binaryData, record.binarySize));
}

[[nodiscard]] Result<usize, AssetRegistryError>
AssetRegistry::GetBinarySize(AssetHandleBase handle) const
{
    if (!IsValid(handle))
    {
        return Result<usize, AssetRegistryError>::Err(AssetRegistryError::InvalidHandle);
    }

    return Result<usize, AssetRegistryError>::Ok(m_records[handle.index].binarySize);
}

[[nodiscard]] AssetTypeId AssetRegistry::GetTypeId(AssetHandleBase handle) const
{
    if (!IsValid(handle))
    {
        return AssetTypeId{};
    }

    return m_records[handle.index].typeId;
}

[[nodiscard]] AssetHandleBase AssetRegistry::FindHandleByPath(StringView path) const
{
    if (path.IsEmpty())
    {
        return AssetHandleBase::Invalid();
    }

    StringId assetId(path);
    const u32* index = m_idToIndex.Find(assetId);
    if (index == nullptr || *index >= m_records.Size())
    {
        return AssetHandleBase::Invalid();
    }

    const AssetRecord& record = m_records[*index];
    if (!record.assetId.IsValid())
    {
        return AssetHandleBase::Invalid();
    }

    AssetHandleBase handle{};
    handle.index = *index;
    handle.generation = record.generation;
    return handle;
}

[[nodiscard]] bool AssetRegistry::IsValidTransition(AssetLoadState from, AssetLoadState to) const
{
    if (from == to)
    {
        return true;
    }

    switch (from)
    {
        case AssetLoadState::Unloaded:
            return to == AssetLoadState::Queued || to == AssetLoadState::Loading;

        case AssetLoadState::Queued:
            return to == AssetLoadState::Loading || to == AssetLoadState::Unloaded;

        case AssetLoadState::Loading:
            return to == AssetLoadState::Loaded || to == AssetLoadState::Failed;

        case AssetLoadState::Loaded:
            return to == AssetLoadState::Queued || to == AssetLoadState::Unloaded;

        case AssetLoadState::Failed:
            return to == AssetLoadState::Queued || to == AssetLoadState::Unloaded;

        default:
            break;
    }

    return false;
}

[[nodiscard]] u32 AssetRegistry::AllocateRecordIndex()
{
    if (!m_freeIndices.IsEmpty())
    {
        u32 index = m_freeIndices.Back();
        m_freeIndices.PopBack();
        return index;
    }

    u32 index = static_cast<u32>(m_records.Size());
    m_records.EmplaceBack();
    return index;
}

void AssetRegistry::ReleaseRecordBinary(AssetRecord& record)
{
    if (record.binaryData)
    {
        m_allocator->Deallocate(record.binaryData);
        record.binaryData = nullptr;
        record.binarySize = 0;
    }
}

} // namespace Genesis::Asset
