#pragma once

/// @file FixedArray.h
/// @brief Stack-allocated, fixed-capacity dynamic array.
/// @details FixedArray<T,N> stores up to N elements inline (no heap allocation).
///          Useful for small, bounded collections where the maximum size is known
///          at compile time and heap allocation is undesirable.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Assert.h>

#include <new>
#include <type_traits>

namespace Genesis
{

/// @brief Stack-allocated array with a fixed maximum capacity of N elements.
///
/// Elements are stored in inline aligned storage. The array has a variable
/// size (0 to N) but a fixed compile-time capacity. No allocator required.
///
/// @tparam T Element type.
/// @tparam N Maximum capacity (compile-time constant).
template<typename T, usize N>
class FixedArray
{
    static_assert(N > 0, "FixedArray capacity must be greater than zero");

public:
    // ── Construction / Destruction ──────────────────────────────────────────

    /// @brief Constructs an empty fixed array.
    FixedArray()
        : m_size(0)
    {
    }

    /// @brief Destroys all elements.
    ~FixedArray()
    {
        Clear();
    }

    /// @brief Copy constructor. Copies all elements from other.
    FixedArray(const FixedArray& other)
        : m_size(0)
    {
        for (usize i = 0; i < other.m_size; ++i)
        {
            new (DataPtr() + i) T(other[i]);
        }
        m_size = other.m_size;
    }

    /// @brief Move constructor. Moves all elements from other.
    FixedArray(FixedArray&& other) noexcept(std::is_nothrow_move_constructible_v<T>)
        : m_size(0)
    {
        for (usize i = 0; i < other.m_size; ++i)
        {
            new (DataPtr() + i) T(static_cast<T&&>(other[i]));
        }
        m_size = other.m_size;
        other.Clear();
    }

    /// @brief Copy assignment. Destroys current elements, copies from other.
    FixedArray& operator=(const FixedArray& other)
    {
        if (this != &other)
        {
            Clear();
            for (usize i = 0; i < other.m_size; ++i)
            {
                new (DataPtr() + i) T(other[i]);
            }
            m_size = other.m_size;
        }
        return *this;
    }

    /// @brief Move assignment. Destroys current elements, moves from other.
    FixedArray& operator=(FixedArray&& other) noexcept(std::is_nothrow_move_constructible_v<T>)
    {
        if (this != &other)
        {
            Clear();
            for (usize i = 0; i < other.m_size; ++i)
            {
                new (DataPtr() + i) T(static_cast<T&&>(other[i]));
            }
            m_size = other.m_size;
            other.Clear();
        }
        return *this;
    }

    // ── Capacity ────────────────────────────────────────────────────────────

    /// @brief Returns the current number of elements.
    [[nodiscard]] constexpr usize Size() const { return m_size; }

    /// @brief Returns the maximum capacity (compile-time constant N).
    [[nodiscard]] constexpr usize Capacity() const { return N; }

    /// @brief Returns true if the array contains no elements.
    [[nodiscard]] constexpr bool IsEmpty() const { return m_size == 0; }

    /// @brief Returns true if the array is at full capacity.
    [[nodiscard]] constexpr bool IsFull() const { return m_size == N; }

    // ── Element Access ──────────────────────────────────────────────────────

    /// @brief Accesses the element at the given index. Bounds-checked in debug.
    /// @param index Zero-based element index.
    [[nodiscard]] T& operator[](usize index)
    {
        GEN_ASSERT(index < m_size, "FixedArray::operator[] — index out of bounds");
        return DataPtr()[index];
    }

    /// @brief Accesses the element at the given index (const). Bounds-checked in debug.
    /// @param index Zero-based element index.
    [[nodiscard]] const T& operator[](usize index) const
    {
        GEN_ASSERT(index < m_size, "FixedArray::operator[] — index out of bounds");
        return DataPtr()[index];
    }

    /// @brief Returns a reference to the first element. Asserts non-empty.
    [[nodiscard]] T& Front()
    {
        GEN_ASSERT(m_size > 0, "FixedArray::Front() — array is empty");
        return DataPtr()[0];
    }

    /// @brief Returns a reference to the first element (const). Asserts non-empty.
    [[nodiscard]] const T& Front() const
    {
        GEN_ASSERT(m_size > 0, "FixedArray::Front() — array is empty");
        return DataPtr()[0];
    }

    /// @brief Returns a reference to the last element. Asserts non-empty.
    [[nodiscard]] T& Back()
    {
        GEN_ASSERT(m_size > 0, "FixedArray::Back() — array is empty");
        return DataPtr()[m_size - 1];
    }

    /// @brief Returns a reference to the last element (const). Asserts non-empty.
    [[nodiscard]] const T& Back() const
    {
        GEN_ASSERT(m_size > 0, "FixedArray::Back() — array is empty");
        return DataPtr()[m_size - 1];
    }

    /// @brief Returns a pointer to the underlying element storage.
    [[nodiscard]] T* Data() { return DataPtr(); }

    /// @brief Returns a const pointer to the underlying element storage.
    [[nodiscard]] const T* Data() const { return DataPtr(); }

    // ── Modifiers ───────────────────────────────────────────────────────────

    /// @brief Appends an element by copy. Asserts not full.
    /// @param value The value to copy into the array.
    void PushBack(const T& value)
    {
        GEN_ASSERT(m_size < N, "FixedArray::PushBack() — array is full");
        new (DataPtr() + m_size) T(value);
        ++m_size;
    }

    /// @brief Appends an element by move. Asserts not full.
    /// @param value The value to move into the array.
    void PushBack(T&& value)
    {
        GEN_ASSERT(m_size < N, "FixedArray::PushBack() — array is full");
        new (DataPtr() + m_size) T(static_cast<T&&>(value));
        ++m_size;
    }

    /// @brief Constructs an element in-place at the end. Asserts not full.
    /// @tparam Args Constructor argument types.
    /// @param args Arguments forwarded to T's constructor.
    /// @return Reference to the newly constructed element.
    template<typename... Args>
    T& EmplaceBack(Args&&... args)
    {
        GEN_ASSERT(m_size < N, "FixedArray::EmplaceBack() — array is full");
        T* ptr = new (DataPtr() + m_size) T(static_cast<Args&&>(args)...);
        ++m_size;
        return *ptr;
    }

    /// @brief Removes and destroys the last element. Asserts non-empty.
    void PopBack()
    {
        GEN_ASSERT(m_size > 0, "FixedArray::PopBack() — array is empty");
        --m_size;
        DataPtr()[m_size].~T();
    }

    /// @brief Removes the element at index by swapping with the last element (O(1)).
    /// @param index Index of the element to remove.
    /// @note Does NOT preserve order.
    void RemoveSwapBack(usize index)
    {
        GEN_ASSERT(index < m_size, "FixedArray::RemoveSwapBack() — index out of bounds");
        if (index != m_size - 1)
        {
            DataPtr()[index] = static_cast<T&&>(DataPtr()[m_size - 1]);
        }
        --m_size;
        DataPtr()[m_size].~T();
    }

    /// @brief Destroys all elements and sets size to zero.
    void Clear()
    {
        if constexpr (!std::is_trivially_destructible_v<T>)
        {
            for (usize i = 0; i < m_size; ++i)
            {
                DataPtr()[i].~T();
            }
        }
        m_size = 0;
    }

    // ── Iterator Support (range-based for) ──────────────────────────────────

    [[nodiscard]] T* begin() { return DataPtr(); }
    [[nodiscard]] T* end() { return DataPtr() + m_size; }
    [[nodiscard]] const T* begin() const { return DataPtr(); }
    [[nodiscard]] const T* end() const { return DataPtr() + m_size; }

private:
    /// @brief Returns a typed pointer to the inline storage.
    [[nodiscard]] T* DataPtr() { return reinterpret_cast<T*>(m_storage); }
    [[nodiscard]] const T* DataPtr() const { return reinterpret_cast<const T*>(m_storage); }

    alignas(T) u8 m_storage[sizeof(T) * N];
    usize m_size = 0;
};

} // namespace Genesis
