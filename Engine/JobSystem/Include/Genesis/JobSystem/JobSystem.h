#pragma once

/// @file JobSystem.h
/// @brief Multi-threaded job system with work-stealing scheduling.
/// @details Fixed-size worker pool, lock-free work-stealing deques, atomic
///          counter synchronization. Main thread participates in work-stealing
///          while waiting. No heap allocation during job submission or execution.
///          No dependency on Platform module — uses std::thread directly.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Memory/Allocator.h>
#include <Genesis/JobSystem/Job.h>
#include <Genesis/JobSystem/Counter.h>

#include <atomic>

namespace Genesis::Jobs
{

// Forward declarations
class WorkStealingQueue;
class WorkerThread;

/// @brief Configuration for the job system.
struct JobSystemDesc
{
    Core::Memory::Allocator* allocator;         ///< Allocator for all internal memory.
    u32 workerCount;                            ///< Number of worker threads (0 = auto).
    u32 jobPoolCapacity;                        ///< Max jobs in the pool (0 = default 4096).
    u32 queueCapacity;                          ///< Per-worker queue capacity (0 = default 4096).
};

/// @brief Multi-threaded job system with work-stealing scheduling.
///
/// Creates a fixed pool of worker threads at initialization. Jobs are submitted
/// to the main queue by the main thread. Workers pop from their local queue in
/// LIFO order and steal from other queues (including the main queue) when idle.
/// The main thread participates in work-stealing during WaitForCounter.
///
/// Job memory is pre-allocated from a pool. No heap allocation occurs during
/// submission or execution. Call ResetPool() at frame boundaries to reclaim
/// job memory.
///
/// @note Initialize/Shutdown pairs. Constructor does nothing except default init.
/// @note The main thread must call WaitForCounter from the same thread that
///       called Initialize. Do not call Submit/Wait from worker threads directly.
class JobSystem
{
public:
    /// @brief Constructs an uninitialized job system.
    JobSystem();

    /// @brief Destructor. Calls Shutdown() if still initialized.
    ~JobSystem();

    // Non-copyable, non-movable
    JobSystem(const JobSystem&) = delete;
    JobSystem& operator=(const JobSystem&) = delete;
    JobSystem(JobSystem&&) = delete;
    JobSystem& operator=(JobSystem&&) = delete;

    /// @brief Initializes the job system: allocates pool, creates workers.
    /// @param desc Configuration parameters.
    void Initialize(const JobSystemDesc& desc);

    /// @brief Shuts down the job system: stops workers, frees all memory.
    void Shutdown();

    /// @brief Returns true if the job system is initialized and ready.
    [[nodiscard]] bool IsInitialized() const;

    // ── Job Submission ──────────────────────────────────────────────────────

    /// @brief Submits a job for execution.
    /// @param function The function to execute.
    /// @param data Pointer to job-specific data.
    /// @param counter Optional counter to decrement on completion. May be nullptr.
    void Submit(JobFunction function, void* data, JobCounter* counter);

    /// @brief Submits a job with inline payload data copied into the job.
    ///
    /// Copies inlineData into the job's 32-byte inline padding and sets the
    /// job's data pointer to the internal copy. This makes the job fully
    /// self-contained — no external data lifetime management needed.
    ///
    /// @param function The function to execute. Receives pointer to inline copy.
    /// @param inlineData Pointer to data to copy into the job's padding.
    /// @param inlineDataSize Size of the data to copy (must be <= 32 bytes).
    /// @param counter Optional counter to decrement on completion. May be nullptr.
    void SubmitInline(
        JobFunction function,
        const void* inlineData,
        usize inlineDataSize,
        JobCounter* counter
    );

    /// @brief Waits for a counter to reach zero, work-stealing while blocked.
    /// @param counter The counter to wait on. Must not be nullptr.
    void WaitForCounter(JobCounter* counter);

    // ── Pool Management ─────────────────────────────────────────────────────

    /// @brief Resets the job pool allocator. Call at frame boundaries.
    /// @note All previously allocated jobs become invalid after this call.
    ///       Ensure all counters have completed before resetting.
    void ResetPool();

    // ── Queries ─────────────────────────────────────────────────────────────

    /// @brief Returns the number of worker threads (excludes main thread).
    [[nodiscard]] u32 GetWorkerCount() const;

    /// @brief Returns the total job pool capacity.
    [[nodiscard]] u32 GetJobPoolCapacity() const;

    /// @brief Returns the number of jobs currently allocated from the pool.
    [[nodiscard]] u32 GetAllocatedJobCount() const;

    // ── Internal (used by WorkerThread) ─────────────────────────────────────

    /// @brief Attempts to steal a job from any worker queue.
    /// @param callerIndex Index of the calling worker (excluded from steal).
    /// @return Pointer to the stolen job, or nullptr if none available.
    [[nodiscard]] Job* StealJob(u32 callerIndex);

private:
    /// @brief Allocates a job from the pre-allocated pool.
    /// @return Pointer to an uninitialized Job, or nullptr if pool exhausted.
    [[nodiscard]] Job* AllocateJob();

    /// @brief Executes a single job (calls function, decrements counter).
    /// @param job The job to execute. Must not be nullptr.
    static void ExecuteJob(Job* job);

    /// @brief Tries to pop or steal one job and execute it (main thread).
    /// @return true if a job was executed, false otherwise.
    bool TryExecuteOneJob();

    Core::Memory::Allocator*    m_allocator;        ///< Memory allocator.
    Job*                        m_jobPool;          ///< Pre-allocated job array.
    std::atomic<u32>            m_nextJobIndex;     ///< Bump allocator index.
    u32                         m_jobPoolCapacity;  ///< Total jobs in pool.
    WorkerThread*               m_workers;          ///< Array of worker threads.
    u32                         m_workerCount;      ///< Number of workers.
    WorkStealingQueue*          m_mainQueue;        ///< Main thread's queue.
    std::atomic<u32>            m_submitIndex;      ///< Round-robin counter.
    bool                        m_initialized;      ///< Initialization state.
};

} // namespace Genesis::Jobs
