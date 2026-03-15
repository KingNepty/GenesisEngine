#pragma once

/// @file Timer.h
/// @brief High-precision clock for frame timing and measurements.
/// @details Provides monotonic time queries, delta time tracking, and
///          fixed timestep support. Uses platform-native high-resolution
///          timers (QueryPerformanceCounter on Windows, clock_gettime on Linux).

#include <Genesis/Core/Types.h>

namespace Genesis::Platform
{

/// @brief High-precision clock for frame timing.
///
/// Tracks elapsed time between frames and total time since initialization.
/// All times are in seconds (f64 for precision, f32 for convenience).
///
/// @note Not thread-safe. Intended to be called from the main thread only.
class Timer
{
public:
    /// @brief Constructs a timer. Call Initialize() before use.
    Timer();

    // Non-copyable
    Timer(const Timer&) = delete;
    Timer& operator=(const Timer&) = delete;
    Timer(Timer&&) = delete;
    Timer& operator=(Timer&&) = delete;

    ~Timer() = default;

    /// @brief Initializes the timer and records the start time.
    void Initialize();

    /// @brief Call once per frame to update delta time and frame count.
    void Tick();

    /// @brief Resets the timer to its initial state.
    void Reset();

    /// @brief Returns time elapsed since last Tick() call, in seconds.
    [[nodiscard]] f64 DeltaTime() const;

    /// @brief Returns time elapsed since last Tick() call, as f32.
    [[nodiscard]] f32 DeltaTimeF() const;

    /// @brief Returns total time since Initialize(), in seconds.
    [[nodiscard]] f64 TotalTime() const;

    /// @brief Returns total number of Tick() calls since Initialize().
    [[nodiscard]] u64 FrameCount() const;

    /// @brief Returns frames per second based on the last delta time.
    [[nodiscard]] f32 FramesPerSecond() const;

    /// @brief Returns average FPS since Initialize()/Reset().
    [[nodiscard]] f32 AverageFramesPerSecond() const;

    /// @brief Returns the raw frequency of the performance counter (ticks per second).
    [[nodiscard]] i64 Frequency() const;

private:
    i64 m_frequency    = 0;
    i64 m_startTime    = 0;
    i64 m_currentTime  = 0;
    i64 m_previousTime = 0;
    f64 m_deltaTime    = 0.0;
    f64 m_totalTime    = 0.0;
    u64 m_frameCount   = 0;
};

} // namespace Genesis::Platform
