/// @file AssetLoader.cpp
/// @brief Implementation of frame-scoped asset loading.

#include <Genesis/Asset/AssetLoader.h>

#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Memory/Allocator.h>
#include <Genesis/JobSystem/JobSystem.h>
#include <Genesis/JobSystem/Counter.h>
#include <Genesis/Platform/FileSystem.h>

namespace Genesis::Asset
{

namespace
{

constexpr usize kMaxAssetPathLength = 1024;

} // anonymous namespace

struct AssetLoader::PendingRequest
{
    explicit PendingRequest(Core::Memory::Allocator* allocator)
        : counter(1)
        , bytes(allocator)
    {
        path[0] = '\0';
    }

    AssetHandleBase      handle = AssetHandleBase::Invalid();
    Jobs::JobCounter     counter;
    Array<u8>            bytes;
    Platform::FileError  fileError = Platform::FileError::ReadFailed;
    bool                 success = false;
    char                 path[kMaxAssetPathLength];
};

struct AssetLoader::JobPayload
{
    PendingRequest*            request = nullptr;
    Core::Memory::Allocator*   allocator = nullptr;
};

AssetLoader::AssetLoader(
    Core::Memory::Allocator* allocator,
    Jobs::JobSystem* jobSystem,
    AssetRegistry* registry)
    : m_allocator(allocator)
    , m_jobSystem(jobSystem)
    , m_registry(registry)
    , m_pending(allocator)
    , m_nextRequestId(1)
{
    GEN_ASSERT(allocator != nullptr, "AssetLoader: allocator must not be null");
    GEN_ASSERT(jobSystem != nullptr, "AssetLoader: jobSystem must not be null");
    GEN_ASSERT(registry != nullptr, "AssetLoader: registry must not be null");
}

AssetLoader::~AssetLoader()
{
    for (usize i = 0; i < m_pending.Size(); ++i)
    {
        PendingRequest* request = m_pending[i];
        m_jobSystem->WaitForCounter(&request->counter);
    }

    (void)PumpCompleted();

    for (usize i = 0; i < m_pending.Size(); ++i)
    {
        DestroyPendingRequest(m_pending[i]);
    }
    m_pending.Clear();
}

[[nodiscard]] Result<AssetLoadTicket, AssetLoaderError>
AssetLoader::RequestLoad(AssetHandleBase handle, StringView path)
{
    if (!handle.IsValid())
    {
        return Result<AssetLoadTicket, AssetLoaderError>::Err(AssetLoaderError::InvalidHandle);
    }

    if (path.IsEmpty())
    {
        return Result<AssetLoadTicket, AssetLoaderError>::Err(AssetLoaderError::InvalidPath);
    }

    if (!m_registry->IsValid(handle))
    {
        return Result<AssetLoadTicket, AssetLoaderError>::Err(AssetLoaderError::InvalidHandle);
    }

    {
        Result<void, AssetRegistryError> toQueued = m_registry->SetState(handle, AssetLoadState::Queued);
        if (toQueued.IsError())
        {
            return Result<AssetLoadTicket, AssetLoaderError>::Err(AssetLoaderError::RegistryError);
        }
    }

    void* memory = m_allocator->Allocate(sizeof(PendingRequest), alignof(PendingRequest));
    if (!memory)
    {
        return Result<AssetLoadTicket, AssetLoaderError>::Err(AssetLoaderError::InternalError);
    }

    PendingRequest* request = new (memory) PendingRequest(m_allocator);
    request->handle = handle;

    if (!CopyPathToRequest(*request, path))
    {
        request->~PendingRequest();
        m_allocator->Deallocate(request);
        return Result<AssetLoadTicket, AssetLoaderError>::Err(AssetLoaderError::InvalidPath);
    }

    JobPayload payload{};
    payload.request = request;
    payload.allocator = m_allocator;

    Result<void, AssetRegistryError> toLoading = m_registry->SetState(handle, AssetLoadState::Loading);
    if (toLoading.IsError())
    {
        request->~PendingRequest();
        m_allocator->Deallocate(request);
        return Result<AssetLoadTicket, AssetLoaderError>::Err(AssetLoaderError::RegistryError);
    }

    m_jobSystem->SubmitInline(
        &AssetLoader::ExecuteLoadJob,
        &payload,
        sizeof(JobPayload),
        &request->counter);
    m_jobSystem->WaitForCounter(&request->counter);

    m_pending.PushBack(request);
    (void)PumpCompleted();

    AssetLoadTicket ticket{};
    ticket.handle = handle;
    ticket.requestId = m_nextRequestId++;
    return Result<AssetLoadTicket, AssetLoaderError>::Ok(ticket);
}

[[nodiscard]] u32 AssetLoader::PumpCompleted()
{
    u32 completedCount = 0;

    usize index = 0;
    while (index < m_pending.Size())
    {
        PendingRequest* request = m_pending[index];
        if (!request->counter.IsComplete())
        {
            ++index;
            continue;
        }

        if (request->success)
        {
            Span<const u8> bytes(request->bytes.Data(), request->bytes.Size());
            Result<void, AssetRegistryError> storeResult = m_registry->SetBinaryData(request->handle, bytes);
            if (storeResult.IsOk())
            {
                (void)m_registry->SetState(request->handle, AssetLoadState::Loaded);
            }
            else
            {
                (void)m_registry->SetState(request->handle, AssetLoadState::Failed);
            }
        }
        else
        {
            (void)m_registry->SetState(request->handle, AssetLoadState::Failed);
        }

        DestroyPendingRequest(request);
        m_pending.RemoveSwapBack(index);
        ++completedCount;
    }

    return completedCount;
}

[[nodiscard]] u32 AssetLoader::GetPendingCount() const
{
    return static_cast<u32>(m_pending.Size());
}

void AssetLoader::ExecuteLoadJob(void* data)
{
    GEN_ASSERT(data != nullptr, "AssetLoader::ExecuteLoadJob: payload must not be null");

    JobPayload* payload = static_cast<JobPayload*>(data);
    PendingRequest* request = payload->request;

    Result<Array<u8>, Platform::FileError> readResult = Platform::ReadFileBytes(request->path, payload->allocator);
    if (readResult.IsOk())
    {
        request->bytes = static_cast<Array<u8>&&>(readResult.Value());
        request->success = true;
    }
    else
    {
        request->fileError = readResult.Error();
        request->success = false;
    }
}

bool AssetLoader::CopyPathToRequest(PendingRequest& request, StringView path)
{
    if (path.Length() >= kMaxAssetPathLength)
    {
        return false;
    }

    for (usize i = 0; i < path.Length(); ++i)
    {
        request.path[i] = path[i];
    }
    request.path[path.Length()] = '\0';
    return true;
}

void AssetLoader::DestroyPendingRequest(PendingRequest* request)
{
    if (!request)
    {
        return;
    }

    request->~PendingRequest();
    m_allocator->Deallocate(request);
}

} // namespace Genesis::Asset
