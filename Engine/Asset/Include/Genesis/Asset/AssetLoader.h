#pragma once

/// @file AssetLoader.h
/// @brief Asynchronous binary asset loading through JobSystem.
/// @details Dispatches file reads to worker jobs and applies results into
///          AssetRegistry from the main thread via PumpCompleted().

#include <Genesis/Asset/AssetHandle.h>
#include <Genesis/Asset/AssetRegistry.h>
#include <Genesis/Core/Result.h>
#include <Genesis/Core/Types.h>
#include <Genesis/Core/Containers/Array.h>
#include <Genesis/Core/String/StringView.h>

namespace Genesis::Core::Memory
{
class Allocator;
}

namespace Genesis::Jobs
{
class JobSystem;
}

namespace Genesis::Asset
{

/// @brief Asset loader API errors.
enum class AssetLoaderError : u8
{
    InvalidPath,
    InvalidHandle,
    RegistryError,
    InternalError,
};

/// @brief Ticket returned by RequestLoad to track a load submission.
struct AssetLoadTicket
{
    AssetHandleBase handle = AssetHandleBase::Invalid();
    u32             requestId = 0;

    [[nodiscard]] bool IsValid() const
    {
        return handle.IsValid() && requestId != 0;
    }
};

/// @brief JobSystem-backed asynchronous asset loader.
class AssetLoader
{
public:
    AssetLoader(
        Core::Memory::Allocator* allocator,
        Jobs::JobSystem* jobSystem,
        AssetRegistry* registry);
    ~AssetLoader();

    AssetLoader(const AssetLoader&) = delete;
    AssetLoader& operator=(const AssetLoader&) = delete;
    AssetLoader(AssetLoader&&) = delete;
    AssetLoader& operator=(AssetLoader&&) = delete;

    /// @brief Queues an asynchronous load of raw bytes into the given asset slot.
    [[nodiscard]] Result<AssetLoadTicket, AssetLoaderError>
    RequestLoad(AssetHandleBase handle, StringView path);

    /// @brief Integrates completed worker jobs into the registry (main thread).
    /// @return Number of completed requests processed this call.
    [[nodiscard]] u32 PumpCompleted();

    /// @brief Returns number of currently pending async requests.
    [[nodiscard]] u32 GetPendingCount() const;

private:
    struct PendingRequest;
    struct JobPayload;

    static void ExecuteLoadJob(void* data);
    bool CopyPathToRequest(PendingRequest& request, StringView path);
    void DestroyPendingRequest(PendingRequest* request);

    Core::Memory::Allocator* m_allocator = nullptr;
    Jobs::JobSystem*         m_jobSystem = nullptr;
    AssetRegistry*           m_registry  = nullptr;
    Array<PendingRequest*>   m_pending;
    u32                      m_nextRequestId = 1;
};

} // namespace Genesis::Asset
