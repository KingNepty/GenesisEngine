/// @file FrameAllocator.cpp
/// @brief Implementation of FrameAllocator.

#include <Genesis/Core/Memory/FrameAllocator.h>

#include <Genesis/Core/Assert.h>

namespace Genesis::Core::Memory
{

FrameAllocator::FrameAllocator(void* bufferA, void* bufferB, usize bufferCapacity)
    : m_buffers{ LinearAllocator(bufferA, bufferCapacity),
                 LinearAllocator(bufferB, bufferCapacity) }
    , m_currentIndex(0)
{
    GEN_ASSERT(bufferA != nullptr, "FrameAllocator: null bufferA");
    GEN_ASSERT(bufferB != nullptr, "FrameAllocator: null bufferB");
    GEN_ASSERT(bufferA != bufferB, "FrameAllocator: buffers must be distinct");
    GEN_ASSERT(bufferCapacity > 0, "FrameAllocator: zero capacity");
}

[[nodiscard]] void* FrameAllocator::Allocate(usize size, usize alignment)
{
    return m_buffers[m_currentIndex].Allocate(size, alignment);
}

void FrameAllocator::Deallocate([[maybe_unused]] void* ptr)
{
    // No-op. Memory is reclaimed via Swap().
}

void FrameAllocator::Reset()
{
    m_buffers[0].Reset();
    m_buffers[1].Reset();
    m_currentIndex = 0;
}

void FrameAllocator::Swap()
{
    // Advance to the next buffer
    u32 nextIndex = 1 - m_currentIndex;

    // Reset the buffer we're about to use (it was "previous", now becomes "current")
    m_buffers[nextIndex].Reset();

    m_currentIndex = nextIndex;
}

[[nodiscard]] usize FrameAllocator::GetAllocatedBytes() const
{
    return m_buffers[m_currentIndex].GetAllocatedBytes();
}

[[nodiscard]] usize FrameAllocator::GetBufferCapacity() const
{
    return m_buffers[m_currentIndex].GetCapacity();
}

[[nodiscard]] u32 FrameAllocator::GetCurrentBufferIndex() const
{
    return m_currentIndex;
}

[[nodiscard]] usize FrameAllocator::GetAllocationCount() const
{
    return m_buffers[m_currentIndex].GetAllocationCount();
}

} // namespace Genesis::Core::Memory
