#pragma once

/// @file FrameAllocator.h
/// @brief Double-buffered per-frame linear allocator.
/// @details Provides two LinearAllocator instances that alternate each frame.
///          The "current" buffer is used for this frame's allocations, while the
///          "previous" buffer still holds last frame's data (allowing it to be
///          consumed by GPU or other async processes). At frame end, the previous
///          buffer is reset and the buffers swap.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Memory/Allocator.h>
#include <Genesis/Core/Memory/LinearAllocator.h>

namespace Genesis::Core::Memory
{

/// @brief Double-buffered frame allocator.
///
/// Each frame, allocations go into the "current" linear allocator. At the
/// end of the frame, Swap() is called: the previous buffer is reset (zero-cost)
/// and becomes the new current buffer. This allows the previous frame's data
/// to remain valid until the next Swap().
///
/// Typical usage:
/// @code
///     // At startup:
///     FrameAllocator frameAlloc(bufferA, bufferB, 16 * 1024 * 1024);
///
///     // During frame:
///     auto* list = frameAlloc.New<RenderList>();
///
///     // At end of frame:
///     frameAlloc.Swap();
/// @endcode
///
/// @note Not thread-safe. Use one per thread or scope access carefully.
class FrameAllocator final : public Allocator
{
public:
    /// @brief Constructs a frame allocator with two pre-allocated buffers.
    /// @param bufferA First memory region.
    /// @param bufferB Second memory region.
    /// @param bufferCapacity Size of each buffer in bytes (both must be same size).
    FrameAllocator(void* bufferA, void* bufferB, usize bufferCapacity);

    ~FrameAllocator() override = default;

    // Non-copyable, non-movable
    FrameAllocator(const FrameAllocator&) = delete;
    FrameAllocator& operator=(const FrameAllocator&) = delete;
    FrameAllocator(FrameAllocator&&) = delete;
    FrameAllocator& operator=(FrameAllocator&&) = delete;

    /// @brief Allocates from the current frame's buffer.
    /// @param size Number of bytes to allocate.
    /// @param alignment Required alignment (must be power of 2).
    /// @return Pointer to allocated memory, or nullptr if out of space.
    [[nodiscard]] void* Allocate(usize size, usize alignment = kDefaultAlignment) override;

    /// @brief No-op. Frame allocator memory is freed automatically via Swap().
    void Deallocate(void* ptr) override;

    /// @brief Resets both buffers. Use only at init/shutdown, not per-frame.
    void Reset() override;

    /// @brief Swaps buffers: resets the old "previous" buffer and makes it current.
    ///
    /// Must be called exactly once at the end of each frame. The old current
    /// buffer becomes "previous" (still readable), the old previous buffer
    /// is reset and becomes the new "current".
    void Swap();

    /// @brief Returns bytes allocated in the current frame's buffer.
    [[nodiscard]] usize GetAllocatedBytes() const override;

    /// @brief Returns the capacity of each individual buffer.
    [[nodiscard]] usize GetBufferCapacity() const;

    /// @brief Returns current active buffer index (0 or 1).
    [[nodiscard]] u32 GetCurrentBufferIndex() const;

    /// @brief Returns allocation count for current buffer.
    [[nodiscard]] usize GetAllocationCount() const override;

private:
    LinearAllocator m_buffers[2];
    u32             m_currentIndex = 0;
};

} // namespace Genesis::Core::Memory
