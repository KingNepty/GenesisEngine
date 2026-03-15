#pragma once

/// @file WorkStealingQueue.h
/// @brief Lock-free Chase-Lev work-stealing deque.
/// @details Each worker thread owns one deque. The owner pushes and pops
///          from the bottom (LIFO — cache warm). Idle workers steal from
///          the top (FIFO — coarse work). Fixed capacity, power-of-two size.
///          All operations are lock-free using atomic compare-and-swap.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Memory/Allocator.h>

#include <atomic>

namespace Genesis::Jobs
{

struct Job;

/// @brief Lock-free work-stealing deque (Chase-Lev algorithm).
///
/// Fixed-capacity circular buffer. The owning thread pushes and pops from
/// the bottom in LIFO order. Other threads steal from the top in FIFO order.
/// All operations are lock-free using atomic compare-and-swap.
///
/// @note Capacity must be a power of two. Not resizable.
/// @note Only the owning thread may call Push() and Pop().
///       Any thread may call Steal().
class WorkStealingQueue
{
public:
    /// @brief Constructs a work-stealing queue with the given capacity.
    /// @param allocator Memory allocator for the internal buffer. Must outlive the queue.
    /// @param capacity Maximum number of jobs. Must be a power of two.
    WorkStealingQueue(Core::Memory::Allocator* allocator, usize capacity);

    /// @brief Destroys the queue and frees the internal buffer.
    ~WorkStealingQueue();

    // Non-copyable, non-movable
    WorkStealingQueue(const WorkStealingQueue&) = delete;
    WorkStealingQueue& operator=(const WorkStealingQueue&) = delete;
    WorkStealingQueue(WorkStealingQueue&&) = delete;
    WorkStealingQueue& operator=(WorkStealingQueue&&) = delete;

    /// @brief Pushes a job onto the bottom of the deque (owner thread only).
    /// @param job Pointer to the job to enqueue.
    /// @return true if the job was enqueued, false if the queue is full.
    [[nodiscard]] bool Push(Job* job);

    /// @brief Pops a job from the bottom of the deque (owner thread only, LIFO).
    /// @return Pointer to the job, or nullptr if the deque is empty.
    [[nodiscard]] Job* Pop();

    /// @brief Steals a job from the top of the deque (any thread, FIFO).
    /// @return Pointer to the stolen job, or nullptr if empty or contended.
    [[nodiscard]] Job* Steal();

    /// @brief Returns the approximate number of jobs in the queue.
    /// @note Not exact under concurrent access — for diagnostics only.
    [[nodiscard]] usize Size() const;

    /// @brief Returns true if the queue appears empty.
    [[nodiscard]] bool IsEmpty() const;

private:
    Job**                    m_buffer;       ///< Circular buffer of job pointers.
    usize                    m_capacity;     ///< Buffer capacity (power of two).
    usize                    m_mask;         ///< capacity - 1 for fast modulo.
    alignas(64) std::atomic<i64> m_top;      ///< Index for stealing (FIFO end).
    alignas(64) std::atomic<i64> m_bottom;   ///< Index for push/pop (LIFO end).
    Core::Memory::Allocator* m_allocator;    ///< Allocator for buffer memory.
};

} // namespace Genesis::Jobs
