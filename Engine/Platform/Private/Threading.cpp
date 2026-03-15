/// @file Threading.cpp
/// @brief Implementation of platform threading primitives.

#include <Genesis/Platform/Threading.h>
#include <Genesis/Core/Assert.h>

#if defined(GEN_PLATFORM_WINDOWS)
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <Windows.h>
#endif

namespace Genesis::Platform
{

// ── Thread Utilities ────────────────────────────────────────────────────────

[[nodiscard]] u32 GetHardwareThreadCount()
{
    u32 count = std::thread::hardware_concurrency();
    return (count > 0) ? count : 1;
}

void SetCurrentThreadName(const char* name)
{
    GEN_ASSERT(name != nullptr, "Thread name must not be null");

#if defined(GEN_PLATFORM_WINDOWS)
    // Windows 10 1607+ supports SetThreadDescription
    // Convert narrow string to wide string
    i32 wideLen = MultiByteToWideChar(CP_UTF8, 0, name, -1, nullptr, 0);
    if (wideLen > 0)
    {
        // Stack allocation for small names (< 256 chars)
        constexpr i32 kStackBufferSize = 256;
        wchar_t stackBuffer[kStackBufferSize];
        wchar_t* wName = stackBuffer;

        if (wideLen > kStackBufferSize) [[unlikely]]
        {
            // Fallback: just truncate for debug naming
            wideLen = kStackBufferSize;
        }

        MultiByteToWideChar(CP_UTF8, 0, name, -1, wName, wideLen);
        SetThreadDescription(GetCurrentThread(), wName);
    }
#else
    // POSIX
    pthread_setname_np(pthread_self(), name);
#endif
}

void ThreadYield()
{
    std::this_thread::yield();
}

void ThreadSleep(u32 milliseconds)
{
    std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
}

[[nodiscard]] u64 GetCurrentThreadId()
{
    return static_cast<u64>(std::hash<std::thread::id>{}(std::this_thread::get_id()));
}

// ── Mutex ───────────────────────────────────────────────────────────────────

void Mutex::Lock()
{
    m_mutex.lock();
}

[[nodiscard]] bool Mutex::TryLock()
{
    return m_mutex.try_lock();
}

void Mutex::Unlock()
{
    m_mutex.unlock();
}

[[nodiscard]] std::mutex& Mutex::Native()
{
    return m_mutex;
}

// ── Scoped Lock ─────────────────────────────────────────────────────────────

ScopedLock::ScopedLock(Mutex& mutex)
    : m_mutex(mutex)
{
    m_mutex.Lock();
}

ScopedLock::~ScopedLock()
{
    m_mutex.Unlock();
}

// ── Condition Variable ──────────────────────────────────────────────────────

void ConditionVariable::Wait(Mutex& mutex)
{
    std::unique_lock<std::mutex> lock(mutex.Native(), std::adopt_lock);
    m_cv.wait(lock);
    lock.release(); // Don't unlock — caller owns the mutex
}

void ConditionVariable::NotifyOne()
{
    m_cv.notify_one();
}

void ConditionVariable::NotifyAll()
{
    m_cv.notify_all();
}

// ── Thread ──────────────────────────────────────────────────────────────────

Thread::Thread(Thread&& other) noexcept
    : m_thread(static_cast<std::thread&&>(other.m_thread))
    , m_name(other.m_name)
{
    other.m_name = nullptr;
}

Thread& Thread::operator=(Thread&& other) noexcept
{
    if (this != &other)
    {
        if (m_thread.joinable())
        {
            m_thread.join();
        }
        m_thread = static_cast<std::thread&&>(other.m_thread);
        m_name = other.m_name;
        other.m_name = nullptr;
    }
    return *this;
}

Thread::~Thread()
{
    if (m_thread.joinable())
    {
        m_thread.join();
    }
}

void Thread::Start(const char* name, EntryPoint entry, void* userData)
{
    GEN_ASSERT(!m_thread.joinable(), "Thread already started");
    GEN_ASSERT(entry != nullptr, "Thread entry point must not be null");

    m_name = name;
    m_thread = std::thread([name, entry, userData]()
    {
        if (name)
        {
            SetCurrentThreadName(name);
        }
        entry(userData);
    });
}

void Thread::Join()
{
    if (m_thread.joinable())
    {
        m_thread.join();
    }
}

[[nodiscard]] bool Thread::IsJoinable() const
{
    return m_thread.joinable();
}

// ── AtomicCounter ───────────────────────────────────────────────────────────

AtomicCounter::AtomicCounter(i32 initial)
    : m_value(initial)
{
}

[[nodiscard]] i32 AtomicCounter::Increment()
{
    return m_value.fetch_add(1, std::memory_order_acq_rel);
}

[[nodiscard]] i32 AtomicCounter::Decrement()
{
    return m_value.fetch_sub(1, std::memory_order_acq_rel);
}

[[nodiscard]] i32 AtomicCounter::Load() const
{
    return m_value.load(std::memory_order_acquire);
}

void AtomicCounter::Store(i32 value)
{
    m_value.store(value, std::memory_order_release);
}

[[nodiscard]] bool AtomicCounter::CompareExchange(i32& expected, i32 desired)
{
    return m_value.compare_exchange_strong(expected, desired,
        std::memory_order_acq_rel, std::memory_order_acquire);
}

} // namespace Genesis::Platform
