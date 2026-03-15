/// @file PoolAllocator.cpp
/// @brief Implementation of PoolAllocator.

#include <Genesis/Core/Memory/PoolAllocator.h>

#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Math/MathCommon.h>

namespace Genesis::Core::Memory
{

PoolAllocator::PoolAllocator(void* buffer, usize capacity, usize blockSize, usize blockAlignment)
    : m_buffer(static_cast<u8*>(buffer))
    , m_capacity(capacity)
    , m_blockSize(blockSize)
    , m_blockAlignment(blockAlignment)
    , m_totalBlocks(0)
    , m_allocationCount(0)
    , m_freeList(nullptr)
{
    GEN_ASSERT(buffer != nullptr, "PoolAllocator: null buffer");
    GEN_ASSERT(capacity > 0, "PoolAllocator: zero capacity");
    GEN_ASSERT(blockSize >= sizeof(FreeNode), "PoolAllocator: blockSize too small for free list node");
    GEN_ASSERT(IsPowerOfTwo(blockAlignment), "PoolAllocator: alignment must be power of 2");
    GEN_ASSERT(blockSize >= blockAlignment, "PoolAllocator: blockSize must be >= alignment");

    // Ensure block size is aligned
    m_blockSize = AlignUp(blockSize, blockAlignment);

    // Calculate total blocks that fit
    m_totalBlocks = m_capacity / m_blockSize;
    GEN_ASSERT(m_totalBlocks > 0, "PoolAllocator: buffer too small for even one block");

    BuildFreeList();
}

[[nodiscard]] void* PoolAllocator::Allocate([[maybe_unused]] usize size, [[maybe_unused]] usize alignment)
{
    GEN_ASSERT(size <= m_blockSize, "PoolAllocator: requested size exceeds block size");

    if (!m_freeList) [[unlikely]]
    {
        GEN_ASSERT(false, "PoolAllocator: pool exhausted");
        return nullptr;
    }

    // Pop from free list
    FreeNode* node = m_freeList;
    m_freeList = node->next;
    m_allocationCount++;

    return static_cast<void*>(node);
}

void PoolAllocator::Deallocate(void* ptr)
{
    if (!ptr) [[unlikely]]
    {
        return;
    }

    // Validate pointer is within our buffer range
    GEN_ASSERT(
        reinterpret_cast<u8*>(ptr) >= m_buffer &&
        reinterpret_cast<u8*>(ptr) < m_buffer + (m_totalBlocks * m_blockSize),
        "PoolAllocator: pointer not from this pool");

    // Push onto free list
    FreeNode* node = static_cast<FreeNode*>(ptr);
    node->next = m_freeList;
    m_freeList = node;
    m_allocationCount--;
}

void PoolAllocator::Reset()
{
    m_allocationCount = 0;
    BuildFreeList();
}

[[nodiscard]] usize PoolAllocator::GetAllocatedBytes() const
{
    return m_allocationCount * m_blockSize;
}

[[nodiscard]] usize PoolAllocator::GetAllocationCount() const
{
    return m_allocationCount;
}

[[nodiscard]] usize PoolAllocator::GetBlockSize() const
{
    return m_blockSize;
}

[[nodiscard]] usize PoolAllocator::GetTotalBlockCount() const
{
    return m_totalBlocks;
}

[[nodiscard]] usize PoolAllocator::GetFreeBlockCount() const
{
    return m_totalBlocks - m_allocationCount;
}

void PoolAllocator::BuildFreeList()
{
    m_freeList = nullptr;

    // Build free list in reverse order so first allocation returns first block
    for (usize i = m_totalBlocks; i > 0; --i)
    {
        usize offset = (i - 1) * m_blockSize;
        FreeNode* node = reinterpret_cast<FreeNode*>(m_buffer + offset);
        node->next = m_freeList;
        m_freeList = node;
    }
}

} // namespace Genesis::Core::Memory
