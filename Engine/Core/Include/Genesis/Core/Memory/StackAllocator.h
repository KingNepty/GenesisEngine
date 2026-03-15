#pragma once

/// @file StackAllocator.h
/// @brief LIFO stack allocator with scoped marker-based deallocation.
/// @details Allocates linearly like LinearAllocator, but supports LIFO deallocation
///          using markers. Use GetMarker() to save a position, then FreeToMarker()
///          to roll back all allocations made after that marker.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Memory/Allocator.h>

namespace Genesis::Core::Memory
{

/// @brief Marker representing a save point in the stack allocator.
/// @details Returned by GetMarker() and passed to FreeToMarker().
struct StackMarker
{
    usize offset = 0;
};

/// @brief Stack-based allocator with LIFO deallocation via markers.
///
/// Allocations are contiguous. Deallocation is only supported in LIFO order
/// via FreeToMarker(). Individual Deallocate() calls are no-ops unless the
/// pointer is the most recent allocation.
///
/// @note Not thread-safe. Use one per thread or protect externally.
class StackAllocator final : public Allocator
{
public:
    /// @brief Constructs a stack allocator over an existing buffer.
    /// @param buffer Start of the memory region.
    /// @param capacity Size of the memory region in bytes.
    explicit StackAllocator(void* buffer, usize capacity);

    ~StackAllocator() override = default;

    // Non-copyable, non-movable
    StackAllocator(const StackAllocator&) = delete;
    StackAllocator& operator=(const StackAllocator&) = delete;
    StackAllocator(StackAllocator&&) = delete;
    StackAllocator& operator=(StackAllocator&&) = delete;

    /// @brief Allocates size bytes with given alignment.
    /// @param size Number of bytes to allocate.
    /// @param alignment Required alignment (must be power of 2).
    /// @return Pointer to allocated memory, or nullptr if out of space.
    [[nodiscard]] void* Allocate(usize size, usize alignment = kDefaultAlignment) override;

    /// @brief No-op. Use FreeToMarker() for LIFO deallocation.
    void Deallocate(void* ptr) override;

    /// @brief Resets allocator to start. All previous allocations invalidated.
    void Reset() override;

    /// @brief Saves the current allocation position.
    /// @return Marker that can be passed to FreeToMarker().
    [[nodiscard]] StackMarker GetMarker() const;

    /// @brief Frees all allocations made after the given marker.
    /// @param marker A marker previously obtained from GetMarker().
    void FreeToMarker(StackMarker marker);

    /// @brief Returns bytes currently allocated.
    [[nodiscard]] usize GetAllocatedBytes() const override;

    /// @brief Returns total capacity in bytes.
    [[nodiscard]] usize GetCapacity() const;

    /// @brief Returns number of allocations since last Reset().
    [[nodiscard]] usize GetAllocationCount() const override;

private:
    u8*   m_buffer          = nullptr;
    usize m_capacity        = 0;
    usize m_offset          = 0;
    usize m_allocationCount = 0;
};

/// @brief RAII scope guard for StackAllocator.
///
/// Saves a marker on construction, restores it on destruction.
/// Use this for scoped temporary allocations.
///
/// @code
///     {
///         StackScope scope(stackAlloc);
///         auto* temp = stackAlloc.New<TempData>();
///         // ... use temp ...
///     } // automatically freed here
/// @endcode
class StackScope
{
public:
    /// @brief Saves the current stack position.
    /// @param allocator The stack allocator to scope.
    explicit StackScope(StackAllocator& allocator)
        : m_allocator(allocator)
        , m_marker(allocator.GetMarker())
    {
    }

    /// @brief Restores the stack to the saved position, freeing all scoped allocations.
    ~StackScope()
    {
        m_allocator.FreeToMarker(m_marker);
    }

    // Non-copyable, non-movable
    StackScope(const StackScope&) = delete;
    StackScope& operator=(const StackScope&) = delete;
    StackScope(StackScope&&) = delete;
    StackScope& operator=(StackScope&&) = delete;

private:
    StackAllocator& m_allocator;
    StackMarker     m_marker;
};

} // namespace Genesis::Core::Memory
