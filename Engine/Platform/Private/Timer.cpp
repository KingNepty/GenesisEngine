/// @file Timer.cpp
/// @brief Implementation of high-precision Timer.

#include <Genesis/Platform/Timer.h>
#include <Genesis/Core/Assert.h>

#if defined(GEN_PLATFORM_WINDOWS)
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <Windows.h>
#else
    #include <time.h>
#endif

namespace Genesis::Platform
{

Timer::Timer()
    : m_frequency(0)
    , m_startTime(0)
    , m_currentTime(0)
    , m_previousTime(0)
    , m_deltaTime(0.0)
    , m_totalTime(0.0)
    , m_frameCount(0)
{
}

void Timer::Initialize()
{
#if defined(GEN_PLATFORM_WINDOWS)
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    m_frequency = freq.QuadPart;

    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    m_startTime    = now.QuadPart;
    m_currentTime  = now.QuadPart;
    m_previousTime = now.QuadPart;
#else
    // POSIX: use CLOCK_MONOTONIC, frequency is nanoseconds (1e9)
    m_frequency = 1'000'000'000LL;

    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    i64 now = ts.tv_sec * m_frequency + ts.tv_nsec;
    m_startTime    = now;
    m_currentTime  = now;
    m_previousTime = now;
#endif

    m_deltaTime  = 0.0;
    m_totalTime  = 0.0;
    m_frameCount = 0;
}

void Timer::Tick()
{
#if defined(GEN_PLATFORM_WINDOWS)
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    m_currentTime = now.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    m_currentTime = ts.tv_sec * m_frequency + ts.tv_nsec;
#endif

    i64 elapsed = m_currentTime - m_previousTime;
    m_deltaTime = static_cast<f64>(elapsed) / static_cast<f64>(m_frequency);

    // Clamp delta time to avoid spiral-of-death after breakpoint or sleep
    constexpr f64 kMaxDeltaTime = 0.25;
    if (m_deltaTime > kMaxDeltaTime) [[unlikely]]
    {
        m_deltaTime = kMaxDeltaTime;
    }

    // Avoid negative delta (can happen on thread migration)
    if (m_deltaTime < 0.0) [[unlikely]]
    {
        m_deltaTime = 0.0;
    }

    m_totalTime = static_cast<f64>(m_currentTime - m_startTime) / static_cast<f64>(m_frequency);
    m_previousTime = m_currentTime;
    ++m_frameCount;
}

void Timer::Reset()
{
    Initialize();
}

[[nodiscard]] f64 Timer::DeltaTime() const
{
    return m_deltaTime;
}

[[nodiscard]] f32 Timer::DeltaTimeF() const
{
    return static_cast<f32>(m_deltaTime);
}

[[nodiscard]] f64 Timer::TotalTime() const
{
    return m_totalTime;
}

[[nodiscard]] u64 Timer::FrameCount() const
{
    return m_frameCount;
}

[[nodiscard]] f32 Timer::FramesPerSecond() const
{
    if (m_deltaTime > 0.0)
    {
        return static_cast<f32>(1.0 / m_deltaTime);
    }
    return 0.0f;
}

[[nodiscard]] f32 Timer::AverageFramesPerSecond() const
{
    if (m_totalTime > 0.0)
    {
        return static_cast<f32>(static_cast<f64>(m_frameCount) / m_totalTime);
    }
    return 0.0f;
}

[[nodiscard]] i64 Timer::Frequency() const
{
    return m_frequency;
}

} // namespace Genesis::Platform
