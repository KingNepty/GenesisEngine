/// @file JobSystem.cpp
/// @brief Implementation of the Genesis multi-threaded job system.

#include <Genesis/JobSystem/JobSystem.h>
#include <Genesis/JobSystem/WorkStealingQueue.h>
#include <Genesis/JobSystem/WorkerThread.h>
#include <Genesis/Core/Assert.h>

#include <thread>
#include <cstring>
#include <chrono>

namespace Genesis::Jobs
{

// ── Construction / Destruction ──────────────────────────────────────────────

JobSystem::JobSystem()
    : m_allocator(nullptr)
    , m_jobPool(nullptr)
    , m_nextJobIndex(0)
    , m_jobPoolCapacity(0)
    , m_workers(nullptr)
    , m_workerCount(0)
    , m_mainQueue(nullptr)
    , m_submitIndex(0)
    , m_initialized(false)
{
}

JobSystem::~JobSystem()
{
    if (m_initialized)
    {
        Shutdown();
    }
}

// ── Initialize / Shutdown ───────────────────────────────────────────────────

void JobSystem::Initialize(const JobSystemDesc& desc)
{
    GEN_ASSERT(!m_initialized, "JobSystem: already initialized");
    GEN_ASSERT(desc.allocator != nullptr, "JobSystem: allocator must not be null");

    m_allocator = desc.allocator;

    // Determine worker count
    if (desc.workerCount > 0)
    {
        m_workerCount = desc.workerCount;
    }
    else
    {
        // Auto: hardware threads - 2 (1 for main, 1 for I/O), minimum 1
        u32 hwThreads = std::thread::hardware_concurrency();
        m_workerCount = (hwThreads > 2) ? (hwThreads - 2) : 1;
    }

    u32 queueCapacity = (desc.queueCapacity > 0) ? desc.queueCapacity : kDefaultQueueCapacity;
    m_jobPoolCapacity = (desc.jobPoolCapacity > 0) ? desc.jobPoolCapacity : kDefaultJobPoolCapacity;

    // Allocate job pool (cache-line aligned)
    void* poolMem = m_allocator->Allocate(sizeof(Job) * m_jobPoolCapacity, alignof(Job));
    GEN_ASSERT(poolMem != nullptr, "JobSystem: job pool allocation failed");
    m_jobPool = static_cast<Job*>(poolMem);
    std::memset(m_jobPool, 0, sizeof(Job) * m_jobPoolCapacity);
    m_nextJobIndex.store(0, std::memory_order_relaxed);

    // Allocate and construct main thread queue
    void* mainQueueMem = m_allocator->Allocate(
        sizeof(WorkStealingQueue), alignof(WorkStealingQueue));
    GEN_ASSERT(mainQueueMem != nullptr, "JobSystem: main queue allocation failed");
    m_mainQueue = new (mainQueueMem) WorkStealingQueue(m_allocator, queueCapacity);

    // Allocate worker thread array (placement new for each)
    void* workerMem = m_allocator->Allocate(
        sizeof(WorkerThread) * m_workerCount, alignof(WorkerThread));
    GEN_ASSERT(workerMem != nullptr, "JobSystem: worker array allocation failed");
    m_workers = static_cast<WorkerThread*>(workerMem);

    for (u32 i = 0; i < m_workerCount; ++i)
    {
        new (&m_workers[i]) WorkerThread();

        WorkerThreadDesc workerDesc{};
        workerDesc.workerIndex = i;
        workerDesc.queueCapacity = queueCapacity;
        workerDesc.allocator = m_allocator;
        workerDesc.jobSystem = this;

        m_workers[i].Initialize(workerDesc);
    }

    // Start all workers
    for (u32 i = 0; i < m_workerCount; ++i)
    {
        m_workers[i].Start();
    }

    m_submitIndex.store(0, std::memory_order_relaxed);
    m_initialized = true;
}

void JobSystem::Shutdown()
{
    GEN_ASSERT(m_initialized, "JobSystem: not initialized");

    // Stop all worker threads (will drain their queues)
    for (u32 i = 0; i < m_workerCount; ++i)
    {
        m_workers[i].Stop();
    }

    // Drain main queue
    while (!m_mainQueue->IsEmpty())
    {
        Job* job = m_mainQueue->Pop();
        if (job)
        {
            ExecuteJob(job);
        }
    }

    // Destroy worker threads (reverse order)
    for (u32 i = m_workerCount; i > 0; --i)
    {
        m_workers[i - 1].~WorkerThread();
    }
    m_allocator->Deallocate(m_workers);
    m_workers = nullptr;
    m_workerCount = 0;

    // Destroy main queue
    m_mainQueue->~WorkStealingQueue();
    m_allocator->Deallocate(m_mainQueue);
    m_mainQueue = nullptr;

    // Free job pool
    m_allocator->Deallocate(m_jobPool);
    m_jobPool = nullptr;
    m_jobPoolCapacity = 0;
    m_nextJobIndex.store(0, std::memory_order_relaxed);

    m_allocator = nullptr;
    m_initialized = false;
}

[[nodiscard]] bool JobSystem::IsInitialized() const
{
    return m_initialized;
}

// ── Job Submission ──────────────────────────────────────────────────────────

void JobSystem::Submit(JobFunction function, void* data, JobCounter* counter)
{
    GEN_ASSERT(m_initialized, "JobSystem: not initialized");
    GEN_ASSERT(function != nullptr, "JobSystem: job function must not be null");

    Job* job = AllocateJob();
    GEN_ASSERT(job != nullptr, "JobSystem: job pool exhausted");

    job->function = function;
    job->data = data;
    job->counter = counter;
    job->parent = nullptr;

    // IMPORTANT: Chase-Lev queue ownership rule
    // - Only the owner thread may Push/Pop a queue's bottom.
    // - Worker queues are owned by worker threads, not the main thread.
    // Therefore, main-thread submissions must go to the main queue only.
    bool pushed = m_mainQueue->Push(job);
    GEN_ASSERT(pushed, "JobSystem: main queue is full");
}

void JobSystem::SubmitInline(
    JobFunction function,
    const void* inlineData,
    usize inlineDataSize,
    JobCounter* counter)
{
    GEN_ASSERT(m_initialized, "JobSystem: not initialized");
    GEN_ASSERT(function != nullptr, "JobSystem: job function must not be null");
    GEN_ASSERT(inlineDataSize <= kJobInlineDataSize,
        "JobSystem: inline data exceeds Job padding capacity");

    Job* job = AllocateJob();
    GEN_ASSERT(job != nullptr, "JobSystem: job pool exhausted");

    job->function = function;
    job->counter = counter;
    job->parent = nullptr;

    // Copy inline data into the job's padding and point data to it
    if (inlineData && inlineDataSize > 0)
    {
        std::memcpy(job->padding, inlineData, inlineDataSize);
        job->data = static_cast<void*>(job->padding);
    }
    else
    {
        job->data = nullptr;
    }

    // IMPORTANT: Chase-Lev queue ownership rule
    // - Only the owner thread may Push/Pop a queue's bottom.
    // - Worker queues are owned by worker threads, not the main thread.
    // Therefore, main-thread submissions must go to the main queue only.
    bool pushed = m_mainQueue->Push(job);
    GEN_ASSERT(pushed, "JobSystem: main queue is full");
}

void JobSystem::WaitForCounter(JobCounter* counter)
{
    GEN_ASSERT(m_initialized, "JobSystem: not initialized");
    GEN_ASSERT(counter != nullptr, "JobSystem: counter must not be null");

    constexpr auto kIdleSleep = std::chrono::microseconds(100);

    while (!counter->IsComplete())
    {
        // Help drain work while waiting
        if (!TryExecuteOneJob())
        {
            std::this_thread::sleep_for(kIdleSleep);
        }
    }
}

// ── Pool Management ─────────────────────────────────────────────────────────

void JobSystem::ResetPool()
{
    GEN_ASSERT(m_initialized, "JobSystem: not initialized");
    m_nextJobIndex.store(0, std::memory_order_relaxed);
}

// ── Queries ─────────────────────────────────────────────────────────────────

[[nodiscard]] u32 JobSystem::GetWorkerCount() const
{
    return m_workerCount;
}

[[nodiscard]] u32 JobSystem::GetJobPoolCapacity() const
{
    return m_jobPoolCapacity;
}

[[nodiscard]] u32 JobSystem::GetAllocatedJobCount() const
{
    return m_nextJobIndex.load(std::memory_order_relaxed);
}

// ── Internal ────────────────────────────────────────────────────────────────

[[nodiscard]] Job* JobSystem::StealJob(u32 callerIndex)
{
    // Try stealing from each worker queue (skip caller's own queue)
    u32 totalQueues = m_workerCount + 1; // Workers + main queue
    for (u32 i = 0; i < totalQueues; ++i)
    {
        if (i == callerIndex)
        {
            continue; // Don't steal from ourselves
        }

        Job* job = nullptr;
        if (i < m_workerCount)
        {
            job = m_workers[i].GetQueue()->Steal();
        }
        else
        {
            job = m_mainQueue->Steal();
        }

        if (job)
        {
            return job;
        }
    }

    return nullptr;
}

[[nodiscard]] Job* JobSystem::AllocateJob()
{
    u32 index = m_nextJobIndex.fetch_add(1, std::memory_order_relaxed);
    if (index >= m_jobPoolCapacity) [[unlikely]]
    {
        return nullptr;
    }
    return &m_jobPool[index];
}

void JobSystem::ExecuteJob(Job* job)
{
    GEN_ASSERT(job != nullptr, "JobSystem: null job");
    GEN_ASSERT(job->function != nullptr, "JobSystem: job has null function");

    job->function(job->data);

    if (job->counter)
    {
        (void)job->counter->Decrement();
    }
}

bool JobSystem::TryExecuteOneJob()
{
    // 1. Try main thread's own queue
    Job* job = m_mainQueue->Pop();

    // 2. Try stealing from workers
    if (!job)
    {
        for (u32 i = 0; i < m_workerCount; ++i)
        {
            job = m_workers[i].GetQueue()->Steal();
            if (job) break;
        }
    }

    if (job)
    {
        ExecuteJob(job);
        return true;
    }

    return false;
}

} // namespace Genesis::Jobs
