#pragma once

/// @file LinearAllocator.h
/// @brief Fast bump allocator for frame-temporary allocations.
/// @details Allocates by advancing a pointer. All allocations freed at once
///          via Reset(). Thread-safe only if each thread has its own instance.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Memory/Allocator.h>

namespace Genesis::Core::Memory
{

/// @brief Linear (bump) allocator for temporary allocations.
///
/// Allocates contiguously from a pre-allocated buffer. Individual
/// deallocations are not supported — call Reset() to free everything.
///
/// @note Not thread-safe. Use one per thread or protect externally.
class LinearAllocator final : public Allocator
{
public:
    /// @brief Constructs a linear allocator over an existing buffer.
    /// @param buffer Start of the memory region.
    /// @param capacity Size of the memory region in bytes.
    explicit LinearAllocator(void* buffer, usize capacity);

    ~LinearAllocator() override = default;

    // Non-copyable, non-movable
    LinearAllocator(const LinearAllocator&) = delete;
    LinearAllocator& operator=(const LinearAllocator&) = delete;
    LinearAllocator(LinearAllocator&&) = delete;
    LinearAllocator& operator=(LinearAllocator&&) = delete;

    /// @brief Allocates size bytes with given alignment.
    /// @param size Number of bytes to allocate.
    /// @param alignment Required alignment (must be power of 2).
    /// @return Pointer to allocated memory, or nullptr if out of space.
    [[nodiscard]] void* Allocate(usize size, usize alignment = kDefaultAlignment) override;

    /// @brief No-op for linear allocator. Use Reset() instead.
    void Deallocate(void* ptr) override;

    /// @brief Resets allocator to start. All previous allocations invalidated.
    void Reset() override;

    /// @brief Returns bytes currently allocated (including alignment padding).
    [[nodiscard]] usize GetAllocatedBytes() const override;

    /// @brief Returns total capacity in bytes.
    [[nodiscard]] usize GetCapacity() const;

    /// @brief Returns number of allocations made since last Reset().
    [[nodiscard]] usize GetAllocationCount() const override;

private:
    u8*   m_buffer          = nullptr;
    usize m_capacity        = 0;
    usize m_offset          = 0;
    usize m_allocationCount = 0;
};

} // namespace Genesis::Core::Memory
