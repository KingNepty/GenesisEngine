/// @file WorkStealingQueue.cpp
/// @brief Implementation of the Chase-Lev lock-free work-stealing deque.

#include <Genesis/JobSystem/WorkStealingQueue.h>
#include <Genesis/JobSystem/Job.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Math/MathCommon.h>

namespace Genesis::Jobs
{

WorkStealingQueue::WorkStealingQueue(Core::Memory::Allocator* allocator, usize capacity)
    : m_buffer(nullptr)
    , m_capacity(capacity)
    , m_mask(capacity - 1)
    , m_top(0)
    , m_bottom(0)
    , m_allocator(allocator)
{
    GEN_ASSERT(allocator != nullptr, "WorkStealingQueue: allocator must not be null");
    GEN_ASSERT(capacity > 0, "WorkStealingQueue: capacity must be > 0");
    GEN_ASSERT(IsPowerOfTwo(static_cast<u32>(capacity)),
        "WorkStealingQueue: capacity must be power of two");

    void* mem = m_allocator->Allocate(sizeof(Job*) * capacity, alignof(Job*));
    GEN_ASSERT(mem != nullptr, "WorkStealingQueue: allocation failed");
    m_buffer = static_cast<Job**>(mem);
}

WorkStealingQueue::~WorkStealingQueue()
{
    if (m_buffer)
    {
        m_allocator->Deallocate(m_buffer);
        m_buffer = nullptr;
    }
}

[[nodiscard]] bool WorkStealingQueue::Push(Job* job)
{
    i64 b = m_bottom.load(std::memory_order_relaxed);
    i64 t = m_top.load(std::memory_order_acquire);

    if (static_cast<usize>(b - t) >= m_capacity) [[unlikely]]
    {
        return false; // Queue full
    }

    m_buffer[static_cast<usize>(b) & m_mask] = job;
    std::atomic_thread_fence(std::memory_order_release);
    m_bottom.store(b + 1, std::memory_order_relaxed);
    return true;
}

[[nodiscard]] Job* WorkStealingQueue::Pop()
{
    i64 b = m_bottom.load(std::memory_order_relaxed) - 1;
    m_bottom.store(b, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_seq_cst);
    i64 t = m_top.load(std::memory_order_relaxed);

    if (t <= b)
    {
        // Non-empty
        Job* job = m_buffer[static_cast<usize>(b) & m_mask];
        if (t == b)
        {
            // Last element — race with stealers
            if (!m_top.compare_exchange_strong(t, t + 1,
                    std::memory_order_seq_cst, std::memory_order_relaxed))
            {
                // Lost the race to a stealer
                job = nullptr;
            }
            m_bottom.store(b + 1, std::memory_order_relaxed);
        }
        return job;
    }
    else
    {
        // Empty queue
        m_bottom.store(b + 1, std::memory_order_relaxed);
        return nullptr;
    }
}

[[nodiscard]] Job* WorkStealingQueue::Steal()
{
    i64 t = m_top.load(std::memory_order_acquire);
    std::atomic_thread_fence(std::memory_order_seq_cst);
    i64 b = m_bottom.load(std::memory_order_acquire);

    if (t < b)
    {
        // Non-empty
        Job* job = m_buffer[static_cast<usize>(t) & m_mask];
        if (!m_top.compare_exchange_strong(t, t + 1,
                std::memory_order_seq_cst, std::memory_order_relaxed))
        {
            // Lost the race to another stealer or owner pop
            return nullptr;
        }
        return job;
    }

    return nullptr;
}

[[nodiscard]] usize WorkStealingQueue::Size() const
{
    i64 b = m_bottom.load(std::memory_order_relaxed);
    i64 t = m_top.load(std::memory_order_relaxed);
    return static_cast<usize>((b >= t) ? (b - t) : 0);
}

[[nodiscard]] bool WorkStealingQueue::IsEmpty() const
{
    return Size() == 0;
}

} // namespace Genesis::Jobs
