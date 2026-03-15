/// @file WorkerThread.cpp
/// @brief Implementation of the job system worker thread.

#include <Genesis/JobSystem/WorkerThread.h>
#include <Genesis/JobSystem/JobSystem.h>
#include <Genesis/JobSystem/Job.h>
#include <Genesis/JobSystem/Counter.h>
#include <Genesis/Core/Assert.h>

#if defined(GEN_PLATFORM_WINDOWS)
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <Windows.h>
#endif

#include <cstdio>
#include <chrono>

namespace Genesis::Jobs
{

// ── Helper: Set thread name for debuggers ───────────────────────────────────

static void SetWorkerThreadName([[maybe_unused]] u32 workerIndex)
{
#if defined(GEN_PLATFORM_WINDOWS)
    wchar_t name[64];
    _snwprintf_s(name, _countof(name), _TRUNCATE, L"Genesis Worker %u", workerIndex);
    SetThreadDescription(GetCurrentThread(), name);
#endif
}

// ── WorkerThread ────────────────────────────────────────────────────────────

WorkerThread::WorkerThread()
    : m_queue(nullptr)
    , m_allocator(nullptr)
    , m_jobSystem(nullptr)
    , m_workerIndex(0)
    , m_running(false)
    , m_initialized(false)
{
}

WorkerThread::~WorkerThread()
{
    Stop();

    // Clean up the queue
    if (m_queue && m_allocator)
    {
        m_queue->~WorkStealingQueue();
        m_allocator->Deallocate(m_queue);
        m_queue = nullptr;
    }
}

void WorkerThread::Initialize(const WorkerThreadDesc& desc)
{
    GEN_ASSERT(!m_initialized, "WorkerThread: already initialized");
    GEN_ASSERT(desc.allocator != nullptr, "WorkerThread: allocator must not be null");
    GEN_ASSERT(desc.jobSystem != nullptr, "WorkerThread: jobSystem must not be null");
    GEN_ASSERT(desc.queueCapacity > 0, "WorkerThread: queueCapacity must be > 0");

    m_workerIndex = desc.workerIndex;
    m_jobSystem = desc.jobSystem;
    m_allocator = desc.allocator;

    // Allocate and construct the work-stealing queue
    void* mem = m_allocator->Allocate(sizeof(WorkStealingQueue), alignof(WorkStealingQueue));
    GEN_ASSERT(mem != nullptr, "WorkerThread: queue allocation failed");
    m_queue = new (mem) WorkStealingQueue(m_allocator, desc.queueCapacity);

    m_initialized = true;
}

void WorkerThread::Start()
{
    GEN_ASSERT(m_initialized, "WorkerThread: not initialized");
    GEN_ASSERT(!m_running.load(std::memory_order_relaxed), "WorkerThread: already running");

    m_running.store(true, std::memory_order_release);
    m_thread = std::thread(&WorkerThread::WorkerLoop, this);
}

void WorkerThread::Stop()
{
    if (!m_running.load(std::memory_order_relaxed))
    {
        return;
    }

    m_running.store(false, std::memory_order_release);
    if (m_thread.joinable())
    {
        m_thread.join();
    }
}

[[nodiscard]] WorkStealingQueue* WorkerThread::GetQueue()
{
    return m_queue;
}

[[nodiscard]] u32 WorkerThread::GetIndex() const
{
    return m_workerIndex;
}

[[nodiscard]] bool WorkerThread::IsRunning() const
{
    return m_running.load(std::memory_order_acquire);
}

void WorkerThread::WorkerLoop(WorkerThread* self)
{
    SetWorkerThreadName(self->m_workerIndex);

    constexpr auto kIdleSleep = std::chrono::microseconds(250);

    while (self->m_running.load(std::memory_order_acquire))
    {
        if (!self->TryExecuteOneJob())
        {
            // Nothing to do — briefly sleep to avoid busy-spinning.
            std::this_thread::sleep_for(kIdleSleep);
        }
    }

    // Drain remaining jobs before exiting
    while (self->TryExecuteOneJob())
    {
    }
}

bool WorkerThread::TryExecuteOneJob()
{
    // 1. Try local queue first (LIFO — cache warm)
    Job* job = m_queue->Pop();

    // 2. Local queue empty — try stealing from other workers
    if (!job)
    {
        job = m_jobSystem->StealJob(m_workerIndex);
    }

    if (job)
    {
        // Execute the job
        GEN_ASSERT(job->function != nullptr, "WorkerThread: job has null function");
        job->function(job->data);

        // Signal completion
        if (job->counter)
        {
            (void)job->counter->Decrement();
        }
        return true;
    }

    return false;
}

} // namespace Genesis::Jobs
