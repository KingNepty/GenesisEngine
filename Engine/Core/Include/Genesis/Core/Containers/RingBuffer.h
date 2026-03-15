#pragma once

/// @file RingBuffer.h
/// @brief Allocator-aware fixed-capacity circular buffer.
/// @details RingBuffer<T> provides a FIFO queue backed by a contiguous ring of
///          memory. Ideal for event queues, producer-consumer buffers, and
///          bounded history. Push to back, pop from front. Capacity is fixed
///          at construction time.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Memory/Allocator.h>

#include <new>
#include <type_traits>

namespace Genesis
{

/// @brief Fixed-capacity circular buffer (FIFO queue).
///
/// Elements are pushed to the back and popped from the front. The capacity
/// is fixed at construction. When full, PushBack asserts; use TryPushBack
/// for safe insertion that returns false on overflow.
///
/// All memory managed through an explicit Allocator*. Move-only.
///
/// @tparam T Element type.
template<typename T>
class RingBuffer
{
public:
    // ── Construction / Destruction ──────────────────────────────────────────

    /// @brief Constructs a ring buffer with the given fixed capacity.
    /// @param allocator Memory allocator. Must outlive the ring buffer.
    /// @param capacity Maximum number of elements the buffer can hold.
    RingBuffer(Core::Memory::Allocator* allocator, usize capacity)
        : m_allocator(allocator)
        , m_capacity(capacity)
        , m_head(0)
        , m_tail(0)
        , m_size(0)
    {
        GEN_ASSERT(allocator != nullptr, "RingBuffer — allocator must not be null");
        GEN_ASSERT(capacity > 0, "RingBuffer — capacity must be greater than zero");

        void* mem = m_allocator->Allocate(sizeof(T) * capacity, alignof(T));
        GEN_ASSERT(mem != nullptr, "RingBuffer — allocation failed");
        m_data = static_cast<T*>(mem);
    }

    /// @brief Destroys all elements and frees storage.
    ~RingBuffer()
    {
        DestroyAll();
        if (m_data)
        {
            m_allocator->Deallocate(m_data);
        }
    }

    // ── Move-Only ───────────────────────────────────────────────────────────

    RingBuffer(RingBuffer&& other) noexcept
        : m_allocator(other.m_allocator)
        , m_data(other.m_data)
        , m_capacity(other.m_capacity)
        , m_head(other.m_head)
        , m_tail(other.m_tail)
        , m_size(other.m_size)
    {
        other.m_data     = nullptr;
        other.m_capacity = 0;
        other.m_head     = 0;
        other.m_tail     = 0;
        other.m_size     = 0;
    }

    RingBuffer& operator=(RingBuffer&& other) noexcept
    {
        if (this != &other)
        {
            DestroyAll();
            if (m_data)
            {
                m_allocator->Deallocate(m_data);
            }

            m_allocator = other.m_allocator;
            m_data      = other.m_data;
            m_capacity  = other.m_capacity;
            m_head      = other.m_head;
            m_tail      = other.m_tail;
            m_size      = other.m_size;

            other.m_data     = nullptr;
            other.m_capacity = 0;
            other.m_head     = 0;
            other.m_tail     = 0;
            other.m_size     = 0;
        }
        return *this;
    }

    RingBuffer(const RingBuffer&) = delete;
    RingBuffer& operator=(const RingBuffer&) = delete;

    // ── Capacity ────────────────────────────────────────────────────────────

    /// @brief Returns the number of elements currently in the buffer.
    [[nodiscard]] usize Size() const { return m_size; }

    /// @brief Returns the maximum number of elements the buffer can hold.
    [[nodiscard]] usize Capacity() const { return m_capacity; }

    /// @brief Returns true if the buffer is empty.
    [[nodiscard]] bool IsEmpty() const { return m_size == 0; }

    /// @brief Returns true if the buffer is full.
    [[nodiscard]] bool IsFull() const { return m_size == m_capacity; }

    // ── Element Access ──────────────────────────────────────────────────────

    /// @brief Returns a reference to the front (oldest) element. Asserts non-empty.
    [[nodiscard]] T& Front()
    {
        GEN_ASSERT(m_size > 0, "RingBuffer::Front() — buffer is empty");
        return m_data[m_head];
    }

    /// @brief Returns a const reference to the front (oldest) element. Asserts non-empty.
    [[nodiscard]] const T& Front() const
    {
        GEN_ASSERT(m_size > 0, "RingBuffer::Front() — buffer is empty");
        return m_data[m_head];
    }

    /// @brief Returns a reference to the back (newest) element. Asserts non-empty.
    [[nodiscard]] T& Back()
    {
        GEN_ASSERT(m_size > 0, "RingBuffer::Back() — buffer is empty");
        usize idx = (m_tail == 0) ? (m_capacity - 1) : (m_tail - 1);
        return m_data[idx];
    }

    /// @brief Returns a const reference to the back (newest) element. Asserts non-empty.
    [[nodiscard]] const T& Back() const
    {
        GEN_ASSERT(m_size > 0, "RingBuffer::Back() — buffer is empty");
        usize idx = (m_tail == 0) ? (m_capacity - 1) : (m_tail - 1);
        return m_data[idx];
    }

    /// @brief Accesses element at logical index (0 = front). Bounds-checked in debug.
    /// @param index Logical index from the front of the buffer.
    [[nodiscard]] T& operator[](usize index)
    {
        GEN_ASSERT(index < m_size, "RingBuffer::operator[] — index out of bounds");
        return m_data[(m_head + index) % m_capacity];
    }

    /// @brief Accesses element at logical index (const). Bounds-checked in debug.
    [[nodiscard]] const T& operator[](usize index) const
    {
        GEN_ASSERT(index < m_size, "RingBuffer::operator[] — index out of bounds");
        return m_data[(m_head + index) % m_capacity];
    }

    // ── Modifiers ───────────────────────────────────────────────────────────

    /// @brief Pushes an element to the back by copy. Asserts not full.
    /// @param value The value to push.
    void PushBack(const T& value)
    {
        GEN_ASSERT(!IsFull(), "RingBuffer::PushBack() — buffer is full");
        new (m_data + m_tail) T(value);
        m_tail = (m_tail + 1) % m_capacity;
        ++m_size;
    }

    /// @brief Pushes an element to the back by move. Asserts not full.
    /// @param value The value to move-push.
    void PushBack(T&& value)
    {
        GEN_ASSERT(!IsFull(), "RingBuffer::PushBack() — buffer is full");
        new (m_data + m_tail) T(static_cast<T&&>(value));
        m_tail = (m_tail + 1) % m_capacity;
        ++m_size;
    }

    /// @brief Constructs an element in-place at the back. Asserts not full.
    /// @tparam Args Constructor argument types.
    /// @param args Arguments forwarded to T's constructor.
    /// @return Reference to the newly constructed element.
    template<typename... Args>
    T& EmplaceBack(Args&&... args)
    {
        GEN_ASSERT(!IsFull(), "RingBuffer::EmplaceBack() — buffer is full");
        T* ptr = new (m_data + m_tail) T(static_cast<Args&&>(args)...);
        m_tail = (m_tail + 1) % m_capacity;
        ++m_size;
        return *ptr;
    }

    /// @brief Attempts to push a copy. Returns false if full (no assert).
    /// @param value The value to push.
    /// @return true if the element was pushed, false if buffer is full.
    [[nodiscard]] bool TryPushBack(const T& value)
    {
        if (IsFull())
        {
            return false;
        }
        PushBack(value);
        return true;
    }

    /// @brief Removes the front (oldest) element. Asserts non-empty.
    void PopFront()
    {
        GEN_ASSERT(m_size > 0, "RingBuffer::PopFront() — buffer is empty");
        m_data[m_head].~T();
        m_head = (m_head + 1) % m_capacity;
        --m_size;
    }

    /// @brief Removes all elements without releasing storage.
    void Clear()
    {
        DestroyAll();
        m_head = 0;
        m_tail = 0;
        m_size = 0;
    }

private:
    /// @brief Destroys all live elements in ring order.
    void DestroyAll()
    {
        if constexpr (!std::is_trivially_destructible_v<T>)
        {
            for (usize i = 0; i < m_size; ++i)
            {
                usize idx = (m_head + i) % m_capacity;
                m_data[idx].~T();
            }
        }
    }

    Core::Memory::Allocator* m_allocator = nullptr;
    T*                       m_data      = nullptr;
    usize                    m_capacity  = 0;
    usize                    m_head      = 0; // Read position (front)
    usize                    m_tail      = 0; // Write position (one past back)
    usize                    m_size      = 0;
};

} // namespace Genesis
