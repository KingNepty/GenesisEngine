/// @file Counter.cpp
/// @brief Implementation of JobCounter atomic operations.

#include <Genesis/JobSystem/Counter.h>

namespace Genesis::Jobs
{

JobCounter::JobCounter(i32 initial)
    : m_value(initial)
{
}

[[nodiscard]] i32 JobCounter::Increment()
{
    return m_value.fetch_add(1, std::memory_order_acq_rel);
}

[[nodiscard]] i32 JobCounter::Decrement()
{
    return m_value.fetch_sub(1, std::memory_order_acq_rel);
}

[[nodiscard]] i32 JobCounter::Load() const
{
    return m_value.load(std::memory_order_acquire);
}

void JobCounter::Store(i32 value)
{
    m_value.store(value, std::memory_order_release);
}

[[nodiscard]] bool JobCounter::IsComplete() const
{
    return m_value.load(std::memory_order_acquire) == 0;
}

} // namespace Genesis::Jobs
