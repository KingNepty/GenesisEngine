#pragma once

/// @file WorkerThread.h
/// @brief Worker thread for the Genesis job system.
/// @details Each worker owns a work-stealing queue and executes jobs in a loop.
///          When the local queue is empty, the worker steals from other workers.
///          Workers are created at startup and destroyed at shutdown. No thread
///          creation at runtime.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Memory/Allocator.h>
#include <Genesis/JobSystem/WorkStealingQueue.h>

#include <atomic>
#include <thread>

namespace Genesis::Jobs
{

// Forward declarations
class JobSystem;

/// @brief Configuration for a single worker thread.
struct WorkerThreadDesc
{
    u32                         workerIndex;    ///< Zero-based worker index.
    usize                       queueCapacity;  ///< Work-stealing queue capacity.
    Core::Memory::Allocator*    allocator;      ///< Allocator for queue memory.
    JobSystem*                  jobSystem;      ///< Owning job system (for steal targets).
};

/// @brief Represents a single worker thread in the job system.
///
/// Each worker has its own work-stealing queue. The worker loop:
/// 1. Try to pop a job from the local queue.
/// 2. If empty, try to steal from another worker.
/// 3. If nothing to steal, yield briefly.
/// 4. Execute the obtained job.
///
/// @note Created and managed by JobSystem. Not for direct use.
class WorkerThread
{
public:
    /// @brief Constructs a worker thread (does not start it).
    WorkerThread();

    /// @brief Destructor. Joins the thread if still running.
    ~WorkerThread();

    // Non-copyable, non-movable
    WorkerThread(const WorkerThread&) = delete;
    WorkerThread& operator=(const WorkerThread&) = delete;
    WorkerThread(WorkerThread&&) = delete;
    WorkerThread& operator=(WorkerThread&&) = delete;

    /// @brief Initializes the worker with the given configuration.
    /// @param desc Worker configuration.
    void Initialize(const WorkerThreadDesc& desc);

    /// @brief Starts the worker thread execution loop.
    void Start();

    /// @brief Signals the worker to stop and waits for the thread to finish.
    void Stop();

    /// @brief Returns the worker's work-stealing queue.
    [[nodiscard]] WorkStealingQueue* GetQueue();

    /// @brief Returns the worker index.
    [[nodiscard]] u32 GetIndex() const;

    /// @brief Returns true if the worker is currently running.
    [[nodiscard]] bool IsRunning() const;

private:
    /// @brief The worker loop executed on the dedicated thread.
    /// @param userData Pointer to the owning WorkerThread.
    static void WorkerLoop(WorkerThread* self);

    /// @brief Attempts to find and execute one job (pop local or steal).
    /// @return true if a job was executed, false otherwise.
    bool TryExecuteOneJob();

    WorkStealingQueue*          m_queue;        ///< Owned work-stealing queue.
    Core::Memory::Allocator*    m_allocator;    ///< Allocator (for queue cleanup).
    std::thread                 m_thread;       ///< OS thread handle.
    JobSystem*                  m_jobSystem;    ///< Owning job system.
    u32                         m_workerIndex;  ///< Zero-based index.
    std::atomic<bool>           m_running;      ///< Flag to signal shutdown.
    bool                        m_initialized;  ///< Whether Initialize() was called.
};

} // namespace Genesis::Jobs
