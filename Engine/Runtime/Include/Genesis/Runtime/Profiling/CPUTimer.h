#pragma once

/// @file CPUTimer.h
/// @brief RAII scoped CPU timer for per-frame profiling.

#include "ProfilerManager.h"

#include <chrono>

namespace Genesis::Runtime
{

class CPUTimer
{
public:
    explicit CPUTimer(const char* label)
        : m_label(label)
        , m_start(Clock::now())
    {
    }

    ~CPUTimer()
    {
        if (m_label == nullptr || m_label[0] == '\0')
        {
            return;
        }

        const auto end = Clock::now();
        const f64 durationMs = std::chrono::duration<f64, std::milli>(end - m_start).count();
        ProfilerManager::Get().AddCPUSample(m_label, durationMs);
    }

private:
    using Clock = std::chrono::steady_clock;

    const char*       m_label = nullptr;
    Clock::time_point m_start{};
};

} // namespace Genesis::Runtime

#define GENESIS_CPU_TIMER_CONCAT_INNER(a, b) a##b
#define GENESIS_CPU_TIMER_CONCAT(a, b) GENESIS_CPU_TIMER_CONCAT_INNER(a, b)
#define CPU_SCOPED_TIMER(name) \
    ::Genesis::Runtime::CPUTimer GENESIS_CPU_TIMER_CONCAT(_genCpuTimer_, __COUNTER__)(name)
