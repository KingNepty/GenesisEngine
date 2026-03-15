#pragma once

/// @file Allocator.h
/// @brief Base allocator interface for the Genesis Engine.
/// @details All engine allocators derive from this interface. Every container
///          and system that allocates memory takes an Allocator* parameter.
///          No default allocator — allocation source is always explicit.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Math/MathCommon.h>

#include <new>

namespace Genesis::Core::Memory
{

/// @brief Abstract base class for all engine memory allocators.
///
/// Provides Allocate/Deallocate/Reset interface plus typed New/Delete helpers.
/// All allocations are aligned. Subclasses implement the actual allocation strategy.
///
/// @note No virtual destructor cost in hot paths — allocators are system-level
///       objects created at startup and destroyed at shutdown.
class Allocator
{
public:
    virtual ~Allocator() = default;

    /// @brief Allocates a block of memory with the given size and alignment.
    /// @param size Number of bytes to allocate.
    /// @param alignment Required alignment (must be a power of 2).
    /// @return Pointer to allocated memory, or nullptr on failure.
    [[nodiscard]] virtual void* Allocate(usize size, usize alignment = kDefaultAlignment) = 0;

    /// @brief Deallocates a previously allocated block of memory.
    /// @param ptr Pointer to the memory to free. May be nullptr (no-op).
    virtual void Deallocate(void* ptr) = 0;

    /// @brief Resets the allocator, freeing all allocations at once.
    /// @details Not all allocators support this (e.g., SystemAllocator).
    ///          Default implementation does nothing.
    virtual void Reset() {}

    /// @brief Returns the total number of active allocations (debug tracking).
    [[nodiscard]] virtual usize GetAllocationCount() const { return 0; }

    /// @brief Returns the total bytes currently allocated (debug tracking).
    [[nodiscard]] virtual usize GetAllocatedBytes() const { return 0; }

    // ── Typed Helpers ───────────────────────────────────────────────────────

    /// @brief Constructs a new object of type T using this allocator.
    /// @tparam T The type to construct.
    /// @tparam Args Constructor argument types.
    /// @param args Arguments forwarded to T's constructor.
    /// @return Pointer to the newly constructed object, or nullptr on failure.
    template<typename T, typename... Args>
    [[nodiscard]] T* New(Args&&... args)
    {
        void* mem = Allocate(sizeof(T), alignof(T));
        if (!mem) [[unlikely]]
        {
            return nullptr;
        }
        return new (mem) T(static_cast<Args&&>(args)...);
    }

    /// @brief Destroys an object and returns its memory to this allocator.
    /// @tparam T The type of the object to destroy.
    /// @param ptr Pointer to the object. May be nullptr (no-op).
    template<typename T>
    void Delete(T* ptr)
    {
        if (ptr)
        {
            ptr->~T();
            Deallocate(ptr);
        }
    }

    /// @brief Allocates a contiguous array of count elements of type T.
    /// @tparam T The element type.
    /// @param count Number of elements.
    /// @return Pointer to the first element, or nullptr on failure.
    template<typename T>
    [[nodiscard]] T* AllocateArray(usize count)
    {
        if (count == 0) [[unlikely]]
        {
            return nullptr;
        }
        void* mem = Allocate(sizeof(T) * count, alignof(T));
        return static_cast<T*>(mem);
    }

    // Non-copyable, non-movable
    Allocator(const Allocator&) = delete;
    Allocator& operator=(const Allocator&) = delete;
    Allocator(Allocator&&) = delete;
    Allocator& operator=(Allocator&&) = delete;

protected:
    Allocator() = default;
};

} // namespace Genesis::Core::Memory
