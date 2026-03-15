/// @file LinearAllocator.cpp
/// @brief Implementation of LinearAllocator.

#include <Genesis/Core/Memory/LinearAllocator.h>

#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Math/MathCommon.h>

namespace Genesis::Core::Memory
{

LinearAllocator::LinearAllocator(void* buffer, usize capacity)
    : m_buffer(static_cast<u8*>(buffer))
    , m_capacity(capacity)
    , m_offset(0)
    , m_allocationCount(0)
{
    GEN_ASSERT(buffer != nullptr, "LinearAllocator: null buffer");
    GEN_ASSERT(capacity > 0, "LinearAllocator: zero capacity");
}

[[nodiscard]] void* LinearAllocator::Allocate(usize size, usize alignment)
{
    GEN_ASSERT(size > 0, "LinearAllocator: zero-size allocation");
    GEN_ASSERT(IsPowerOfTwo(alignment), "LinearAllocator: alignment must be power of 2");

    usize aligned = AlignUp(m_offset, alignment);
    if (aligned + size > m_capacity) [[unlikely]]
    {
        GEN_ASSERT(false, "LinearAllocator: out of memory");
        return nullptr;
    }

    void* ptr = m_buffer + aligned;
    m_offset = aligned + size;
    m_allocationCount++;
    return ptr;
}

void LinearAllocator::Deallocate([[maybe_unused]] void* ptr)
{
    // No-op. Use Reset() to free all allocations.
}

void LinearAllocator::Reset()
{
    m_offset = 0;
    m_allocationCount = 0;
}

[[nodiscard]] usize LinearAllocator::GetAllocatedBytes() const
{
    return m_offset;
}

[[nodiscard]] usize LinearAllocator::GetCapacity() const
{
    return m_capacity;
}

[[nodiscard]] usize LinearAllocator::GetAllocationCount() const
{
    return m_allocationCount;
}

} // namespace Genesis::Core::Memory
