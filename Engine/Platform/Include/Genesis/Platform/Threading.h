#pragma once

/// @file Threading.h
/// @brief Thin OS abstraction for threads, mutexes, and atomic utilities.
/// @details Wraps platform-native threading primitives. All engine thread
///          creation goes through this module. No direct Win32/pthreads
///          calls elsewhere (R-ARCH-07). Atomic helpers for lock-free code.

#include <Genesis/Core/Types.h>

#include <atomic>
#include <thread>
#include <mutex>
#include <condition_variable>

namespace Genesis::Platform
{

// ── Thread Utilities ────────────────────────────────────────────────────────

/// @brief Returns the number of hardware threads (logical cores).
[[nodiscard]] u32 GetHardwareThreadCount();

/// @brief Sets the name of the current thread (for debuggers and profilers).
/// @param name Null-terminated thread name.
void SetCurrentThreadName(const char* name);

/// @brief Yields the current thread's timeslice.
void ThreadYield();

/// @brief Sleeps the current thread for the given number of milliseconds.
/// @param milliseconds Duration to sleep.
void ThreadSleep(u32 milliseconds);

/// @brief Returns a unique ID for the current thread.
[[nodiscard]] u64 GetCurrentThreadId();

// ── Mutex ───────────────────────────────────────────────────────────────────

/// @brief Non-recursive mutex for thread synchronization.
///
/// Thin wrapper over platform mutex. Use only for init/shutdown paths —
/// no mutexes in per-frame hot paths (R-THREAD-08).
///
/// @note For per-frame synchronization, use atomics or redesign data flow.
class Mutex
{
public:
    Mutex() = default;

    // Non-copyable
    Mutex(const Mutex&) = delete;
    Mutex& operator=(const Mutex&) = delete;

    /// @brief Acquires the mutex. Blocks until the lock is obtained.
    void Lock();

    /// @brief Attempts to acquire the mutex without blocking.
    /// @return true if the lock was acquired, false otherwise.
    [[nodiscard]] bool TryLock();

    /// @brief Releases the mutex.
    void Unlock();

    /// @brief Returns the underlying std::mutex for use with ScopedLock.
    [[nodiscard]] std::mutex& Native();

private:
    std::mutex m_mutex;
};

// ── Scoped Lock ─────────────────────────────────────────────────────────────

/// @brief RAII lock guard for Mutex.
class ScopedLock
{
public:
    /// @brief Acquires the mutex on construction.
    /// @param mutex The mutex to lock.
    explicit ScopedLock(Mutex& mutex);

    /// @brief Releases the mutex on destruction.
    ~ScopedLock();

    // Non-copyable
    ScopedLock(const ScopedLock&) = delete;
    ScopedLock& operator=(const ScopedLock&) = delete;

private:
    Mutex& m_mutex;
};

// ── Condition Variable ──────────────────────────────────────────────────────

/// @brief Condition variable for thread signaling (init/shutdown paths only).
class ConditionVariable
{
public:
    ConditionVariable() = default;

    // Non-copyable
    ConditionVariable(const ConditionVariable&) = delete;
    ConditionVariable& operator=(const ConditionVariable&) = delete;

    /// @brief Blocks the calling thread until notified.
    /// @param mutex The mutex that must be locked by the caller.
    void Wait(Mutex& mutex);

    /// @brief Blocks until notified and predicate returns true.
    /// @param mutex The mutex that must be locked by the caller.
    /// @param predicate Callable returning bool. Returns when true.
    template<typename Predicate>
    void Wait(Mutex& mutex, Predicate predicate)
    {
        std::unique_lock<std::mutex> lock(mutex.Native(), std::adopt_lock);
        m_cv.wait(lock, predicate);
        lock.release(); // Don't unlock — caller owns the mutex
    }

    /// @brief Wakes one waiting thread.
    void NotifyOne();

    /// @brief Wakes all waiting threads.
    void NotifyAll();

private:
    std::condition_variable m_cv;
};

// ── Thread ──────────────────────────────────────────────────────────────────

/// @brief Represents a joinable OS thread.
///
/// @note All engine threads are created through this type or the JobSystem.
///       No direct std::thread usage elsewhere.
class Thread
{
public:
    /// @brief Thread function signature.
    using EntryPoint = void(*)(void* userData);

    /// @brief Constructs a thread (does not start it).
    Thread() = default;

    /// @brief Starts a new thread executing the given function.
    /// @param name Thread name for debuggers.
    /// @param entry Function to execute.
    /// @param userData Opaque pointer passed to the entry function.
    void Start(const char* name, EntryPoint entry, void* userData);

    /// @brief Blocks until the thread completes execution.
    void Join();

    /// @brief Returns true if the thread is joinable (started and not yet joined).
    [[nodiscard]] bool IsJoinable() const;

    // Non-copyable, movable
    Thread(const Thread&) = delete;
    Thread& operator=(const Thread&) = delete;
    Thread(Thread&& other) noexcept;
    Thread& operator=(Thread&& other) noexcept;

    ~Thread();

private:
    std::thread  m_thread;
    const char*  m_name = nullptr;
};

// ── Atomic Helpers ──────────────────────────────────────────────────────────

/// @brief Atomic counter for lock-free synchronization (used by JobSystem).
class AtomicCounter
{
public:
    /// @brief Constructs with initial value.
    explicit AtomicCounter(i32 initial = 0);

    /// @brief Increments the counter and returns the previous value.
    [[nodiscard]] i32 Increment();

    /// @brief Decrements the counter and returns the previous value.
    [[nodiscard]] i32 Decrement();

    /// @brief Returns the current value.
    [[nodiscard]] i32 Load() const;

    /// @brief Stores a new value.
    void Store(i32 value);

    /// @brief Atomically compares and exchanges the value.
    /// @param expected The expected current value (updated on failure).
    /// @param desired The value to store if current == expected.
    /// @return true if the exchange succeeded.
    [[nodiscard]] bool CompareExchange(i32& expected, i32 desired);

private:
    std::atomic<i32> m_value;
};

} // namespace Genesis::Platform
