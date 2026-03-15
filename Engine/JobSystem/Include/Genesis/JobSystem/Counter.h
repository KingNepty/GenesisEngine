#pragma once

/// @file Counter.h
/// @brief Atomic counter for job completion tracking.
/// @details Used by the job system for dependency tracking and synchronization.
///          Each job group has a counter that jobs decrement on completion.
///          Callers wait for the counter to reach zero. Lock-free, no mutexes.
///          Independent of Platform module — uses std::atomic directly.

#include <Genesis/Core/Types.h>

#include <atomic>

namespace Genesis::Jobs
{

/// @brief Atomic counter for job completion tracking.
///
/// When a batch of N jobs is submitted, create a counter initialized to N.
/// Each job decrements the counter on completion. The submitter waits for
/// the counter to reach zero (with work-stealing while waiting).
///
/// @note Thread-safe. All operations use appropriate memory ordering.
/// @note Non-copyable. Counters should be stack-allocated or owned by
///       the submitting system.
class JobCounter
{
public:
    /// @brief Constructs a counter with the given initial value.
    /// @param initial Starting count (typically the number of jobs in a batch).
    explicit JobCounter(i32 initial = 0);

    /// @brief Increments the counter by one. Returns the previous value.
    [[nodiscard]] i32 Increment();

    /// @brief Decrements the counter by one. Returns the previous value.
    [[nodiscard]] i32 Decrement();

    /// @brief Loads the current counter value.
    [[nodiscard]] i32 Load() const;

    /// @brief Stores a new value into the counter.
    /// @param value The value to store.
    void Store(i32 value);

    /// @brief Returns true if the counter has reached zero.
    [[nodiscard]] bool IsComplete() const;

    // Non-copyable
    JobCounter(const JobCounter&) = delete;
    JobCounter& operator=(const JobCounter&) = delete;

private:
    std::atomic<i32> m_value;
};

} // namespace Genesis::Jobs
