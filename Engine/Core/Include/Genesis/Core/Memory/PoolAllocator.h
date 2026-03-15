#pragma once

/// @file PoolAllocator.h
/// @brief Fixed-size block pool allocator with O(1) alloc/dealloc.
/// @details Manages a pool of equally-sized blocks. Uses an intrusive free list
///          for O(1) allocation and deallocation. Ideal for entities, components,
///          jobs, and other fixed-size objects.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Memory/Allocator.h>

namespace Genesis::Core::Memory
{

/// @brief Pool allocator for fixed-size blocks.
///
/// All blocks are the same size and alignment. Allocation and deallocation
/// are O(1) via an intrusive singly-linked free list stored within free blocks.
///
/// @note Not thread-safe. Use one per thread or protect externally.
class PoolAllocator final : public Allocator
{
public:
    /// @brief Constructs a pool allocator over an existing buffer.
    /// @param buffer Start of the memory region.
    /// @param capacity Total size of the memory region in bytes.
    /// @param blockSize Size of each block in bytes (minimum sizeof(void*)).
    /// @param blockAlignment Alignment of each block (must be power of 2).
    PoolAllocator(void* buffer, usize capacity, usize blockSize, usize blockAlignment);

    ~PoolAllocator() override = default;

    // Non-copyable, non-movable
    PoolAllocator(const PoolAllocator&) = delete;
    PoolAllocator& operator=(const PoolAllocator&) = delete;
    PoolAllocator(PoolAllocator&&) = delete;
    PoolAllocator& operator=(PoolAllocator&&) = delete;

    /// @brief Allocates one block from the pool.
    /// @param size Ignored (always allocates one block). Must be <= blockSize.
    /// @param alignment Ignored (always uses block alignment).
    /// @return Pointer to the allocated block, or nullptr if pool is exhausted.
    [[nodiscard]] void* Allocate(usize size = 0, usize alignment = kDefaultAlignment) override;

    /// @brief Returns a block to the pool.
    /// @param ptr Pointer to the block to free. Must have been allocated from this pool.
    void Deallocate(void* ptr) override;

    /// @brief Resets the pool — all blocks returned to free list.
    void Reset() override;

    /// @brief Returns bytes currently allocated (activeBlocks * blockSize).
    [[nodiscard]] usize GetAllocatedBytes() const override;

    /// @brief Returns number of active (in-use) allocations.
    [[nodiscard]] usize GetAllocationCount() const override;

    /// @brief Returns the size of each block.
    [[nodiscard]] usize GetBlockSize() const;

    /// @brief Returns the total number of blocks in the pool.
    [[nodiscard]] usize GetTotalBlockCount() const;

    /// @brief Returns the number of free (available) blocks.
    [[nodiscard]] usize GetFreeBlockCount() const;

private:
    /// @brief Intrusive free list node stored within each free block.
    struct FreeNode
    {
        FreeNode* next = nullptr;
    };

    /// @brief Initializes the free list by linking all blocks together.
    void BuildFreeList();

    u8*       m_buffer          = nullptr;
    usize     m_capacity        = 0;
    usize     m_blockSize       = 0;
    usize     m_blockAlignment  = 0;
    usize     m_totalBlocks     = 0;
    usize     m_allocationCount = 0;
    FreeNode* m_freeList        = nullptr;
};

} // namespace Genesis::Core::Memory
