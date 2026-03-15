/// @file StackAllocator.cpp
/// @brief Implementation of StackAllocator.

#include <Genesis/Core/Memory/StackAllocator.h>

#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Math/MathCommon.h>

namespace Genesis::Core::Memory
{

StackAllocator::StackAllocator(void* buffer, usize capacity)
    : m_buffer(static_cast<u8*>(buffer))
    , m_capacity(capacity)
    , m_offset(0)
    , m_allocationCount(0)
{
    GEN_ASSERT(buffer != nullptr, "StackAllocator: null buffer");
    GEN_ASSERT(capacity > 0, "StackAllocator: zero capacity");
}

[[nodiscard]] void* StackAllocator::Allocate(usize size, usize alignment)
{
    GEN_ASSERT(size > 0, "StackAllocator: zero-size allocation");
    GEN_ASSERT(IsPowerOfTwo(alignment), "StackAllocator: alignment must be power of 2");

    usize aligned = AlignUp(m_offset, alignment);
    if (aligned + size > m_capacity) [[unlikely]]
    {
        GEN_ASSERT(false, "StackAllocator: out of memory");
        return nullptr;
    }

    void* ptr = m_buffer + aligned;
    m_offset = aligned + size;
    m_allocationCount++;
    return ptr;
}

void StackAllocator::Deallocate([[maybe_unused]] void* ptr)
{
    // No-op. Use FreeToMarker() for LIFO deallocation.
}

void StackAllocator::Reset()
{
    m_offset = 0;
    m_allocationCount = 0;
}

[[nodiscard]] StackMarker StackAllocator::GetMarker() const
{
    return StackMarker{ m_offset };
}

void StackAllocator::FreeToMarker(StackMarker marker)
{
    GEN_ASSERT(marker.offset <= m_offset,
        "StackAllocator: marker is ahead of current offset");
    m_offset = marker.offset;
    // NOTE(genesis): Allocation count is not precisely tracked across markers.
    // This is acceptable — the count is purely for debug diagnostics.
}

[[nodiscard]] usize StackAllocator::GetAllocatedBytes() const
{
    return m_offset;
}

[[nodiscard]] usize StackAllocator::GetCapacity() const
{
    return m_capacity;
}

[[nodiscard]] usize StackAllocator::GetAllocationCount() const
{
    return m_allocationCount;
}

} // namespace Genesis::Core::Memory
