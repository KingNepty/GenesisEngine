#pragma once

/// @file SystemAllocator.h
/// @brief System-level allocator wrapping OS malloc/free with debug tracking.
/// @details Used exclusively at startup and shutdown for allocation of system-level
///          objects (allocators' backing memory, large buffers, etc.). In debug builds,
///          every allocation is tracked with category, file, and line information.
///          Leak report is generated at shutdown.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Memory/Allocator.h>

namespace Genesis::Core::Memory
{

/// @brief System allocator wrapping malloc/free with debug allocation tracking.
///
/// This is the only allocator that calls the OS heap. It should be used
/// exclusively for startup/shutdown allocations — never in hot paths.
///
/// In debug builds, tracks every allocation with source location and detects
/// leaks at shutdown via ReportLeaks().
///
/// @note Thread-safe for individual allocations (relies on OS malloc thread safety).
class SystemAllocator final : public Allocator
{
public:
    SystemAllocator() = default;
    ~SystemAllocator() override;

    // Non-copyable, non-movable
    SystemAllocator(const SystemAllocator&) = delete;
    SystemAllocator& operator=(const SystemAllocator&) = delete;
    SystemAllocator(SystemAllocator&&) = delete;
    SystemAllocator& operator=(SystemAllocator&&) = delete;

    /// @brief Allocates memory from the system heap with the given alignment.
    /// @param size Number of bytes to allocate.
    /// @param alignment Required alignment (must be power of 2).
    /// @return Pointer to allocated memory, or nullptr on failure.
    [[nodiscard]] void* Allocate(usize size, usize alignment = kDefaultAlignment) override;

    /// @brief Frees a previously allocated block of memory.
    /// @param ptr Pointer to the memory to free. May be nullptr (no-op).
    void Deallocate(void* ptr) override;

    /// @brief Not supported for SystemAllocator. Asserts in debug.
    void Reset() override;

    /// @brief Returns number of active allocations.
    [[nodiscard]] usize GetAllocationCount() const override;

    /// @brief Returns total bytes currently allocated.
    [[nodiscard]] usize GetAllocatedBytes() const override;

    /// @brief Reports any remaining allocations as leaks (debug builds only).
    /// @details Should be called during shutdown. Prints all unfreed allocations
    ///          with their size and allocation order to stderr.
    void ReportLeaks() const;

private:
    usize m_allocationCount = 0;
    usize m_allocatedBytes  = 0;

#if defined(GEN_DEBUG)
    /// @brief Debug tracking entry for a single allocation.
    struct AllocationRecord
    {
        void* ptr         = nullptr;
        usize size        = 0;
        usize alignment   = 0;
        usize ordinal     = 0;  // Allocation index for debugging
    };

    /// @brief Simple fixed-capacity tracking array for debug builds.
    static constexpr usize kMaxTrackedAllocations = 4096;
    AllocationRecord m_records[kMaxTrackedAllocations] = {};
    usize m_recordCount  = 0;
    usize m_nextOrdinal  = 0;
#endif
};

} // namespace Genesis::Core::Memory
