#pragma once

/// @file Array.h
/// @brief Allocator-aware dynamic array (replacement for std::vector).
/// @details Array<T> is the engine's primary dynamic container. All memory is
///          managed through an explicit Allocator* — no implicit heap allocations.
///          Move-only to prevent accidental copies of large arrays.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Memory/Allocator.h>
#include <Genesis/Core/Containers/Span.h>

#include <new>
#include <type_traits>
#include <cstring>

namespace Genesis
{

/// @brief Allocator-aware dynamic array.
///
/// Owns its element storage, acquired from the provided allocator. Grows
/// geometrically (2x) when capacity is exceeded. Elements are stored
/// contiguously in memory for cache-friendly iteration.
///
/// Move-only. Use Clone() for explicit deep copies.
///
/// @tparam T Element type.
template<typename T>
class Array
{
public:
    /// @brief Minimum allocation capacity.
    static constexpr usize kMinCapacity = 8;

    // ── Construction / Destruction ──────────────────────────────────────────

    /// @brief Constructs an empty array backed by the given allocator.
    /// @param allocator Memory allocator for all array storage. Must outlive the array.
    explicit Array(Core::Memory::Allocator* allocator)
        : m_allocator(allocator)
        , m_data(nullptr)
        , m_size(0)
        , m_capacity(0)
    {
        GEN_ASSERT(allocator != nullptr, "Array — allocator must not be null");
    }

    /// @brief Constructs an array with count default-constructed elements.
    /// @param allocator Memory allocator.
    /// @param count Number of elements to default-construct.
    Array(Core::Memory::Allocator* allocator, usize count)
        : m_allocator(allocator)
        , m_data(nullptr)
        , m_size(0)
        , m_capacity(0)
    {
        GEN_ASSERT(allocator != nullptr, "Array — allocator must not be null");
        Resize(count);
    }

    /// @brief Constructs an array with count copies of the given value.
    /// @param allocator Memory allocator.
    /// @param count Number of elements.
    /// @param value The value to copy into each element.
    Array(Core::Memory::Allocator* allocator, usize count, const T& value)
        : m_allocator(allocator)
        , m_data(nullptr)
        , m_size(0)
        , m_capacity(0)
    {
        GEN_ASSERT(allocator != nullptr, "Array — allocator must not be null");
        Reserve(count);
        for (usize i = 0; i < count; ++i)
        {
            new (m_data + i) T(value);
        }
        m_size = count;
    }

    /// @brief Constructs an array from a span of elements (copies).
    /// @param allocator Memory allocator.
    /// @param span Source span to copy elements from.
    Array(Core::Memory::Allocator* allocator, Span<const T> span)
        : m_allocator(allocator)
        , m_data(nullptr)
        , m_size(0)
        , m_capacity(0)
    {
        GEN_ASSERT(allocator != nullptr, "Array — allocator must not be null");
        Reserve(span.Size());
        for (usize i = 0; i < span.Size(); ++i)
        {
            new (m_data + i) T(span[i]);
        }
        m_size = span.Size();
    }

    /// @brief Destroys all elements and frees storage.
    ~Array()
    {
        DestroyAll();
        DeallocateStorage();
    }

    // ── Move-Only ───────────────────────────────────────────────────────────

    /// @brief Move constructor. Transfers ownership of storage.
    Array(Array&& other) noexcept
        : m_allocator(other.m_allocator)
        , m_data(other.m_data)
        , m_size(other.m_size)
        , m_capacity(other.m_capacity)
    {
        other.m_data     = nullptr;
        other.m_size     = 0;
        other.m_capacity = 0;
    }

    /// @brief Move assignment. Destroys current elements, takes other's storage.
    Array& operator=(Array&& other) noexcept
    {
        if (this != &other)
        {
            DestroyAll();
            DeallocateStorage();

            m_allocator = other.m_allocator;
            m_data      = other.m_data;
            m_size      = other.m_size;
            m_capacity  = other.m_capacity;

            other.m_data     = nullptr;
            other.m_size     = 0;
            other.m_capacity = 0;
        }
        return *this;
    }

    // No copies — use Clone() for explicit deep copy
    Array(const Array&) = delete;
    Array& operator=(const Array&) = delete;

    /// @brief Creates a deep copy of this array using the specified allocator.
    /// @param allocator Allocator for the cloned array's storage.
    /// @return A new Array containing copies of all elements.
    [[nodiscard]] Array Clone(Core::Memory::Allocator* allocator) const
    {
        Array result(allocator);
        result.Reserve(m_size);
        for (usize i = 0; i < m_size; ++i)
        {
            new (result.m_data + i) T(m_data[i]);
        }
        result.m_size = m_size;
        return result;
    }

    // ── Capacity ────────────────────────────────────────────────────────────

    /// @brief Returns the current number of elements.
    [[nodiscard]] usize Size() const { return m_size; }

    /// @brief Returns the current storage capacity (elements, not bytes).
    [[nodiscard]] usize Capacity() const { return m_capacity; }

    /// @brief Returns true if the array contains no elements.
    [[nodiscard]] bool IsEmpty() const { return m_size == 0; }

    /// @brief Returns the allocator used by this array.
    [[nodiscard]] Core::Memory::Allocator* GetAllocator() const { return m_allocator; }

    /// @brief Ensures capacity for at least minCapacity elements.
    /// @param minCapacity Minimum number of elements the array should be able to hold.
    void Reserve(usize minCapacity)
    {
        if (minCapacity <= m_capacity)
        {
            return;
        }
        Grow(minCapacity);
    }

    /// @brief Reduces capacity to exactly fit the current size.
    void ShrinkToFit()
    {
        if (m_size == m_capacity)
        {
            return;
        }
        if (m_size == 0)
        {
            DeallocateStorage();
            m_data     = nullptr;
            m_capacity = 0;
            return;
        }

        T* newData = AllocateStorage(m_size);
        GEN_ASSERT(newData != nullptr, "Array::ShrinkToFit — allocation failed");
        MoveElements(newData, m_data, m_size);
        DeallocateStorage();
        m_data     = newData;
        m_capacity = m_size;
    }

    // ── Element Access ──────────────────────────────────────────────────────

    /// @brief Accesses the element at the given index. Bounds-checked in debug.
    [[nodiscard]] T& operator[](usize index)
    {
        GEN_ASSERT(index < m_size, "Array::operator[] — index out of bounds");
        return m_data[index];
    }

    /// @brief Accesses the element at the given index (const). Bounds-checked in debug.
    [[nodiscard]] const T& operator[](usize index) const
    {
        GEN_ASSERT(index < m_size, "Array::operator[] — index out of bounds");
        return m_data[index];
    }

    /// @brief Returns a reference to the first element. Asserts non-empty.
    [[nodiscard]] T& Front()
    {
        GEN_ASSERT(m_size > 0, "Array::Front() — array is empty");
        return m_data[0];
    }

    /// @brief Returns a reference to the first element (const). Asserts non-empty.
    [[nodiscard]] const T& Front() const
    {
        GEN_ASSERT(m_size > 0, "Array::Front() — array is empty");
        return m_data[0];
    }

    /// @brief Returns a reference to the last element. Asserts non-empty.
    [[nodiscard]] T& Back()
    {
        GEN_ASSERT(m_size > 0, "Array::Back() — array is empty");
        return m_data[m_size - 1];
    }

    /// @brief Returns a reference to the last element (const). Asserts non-empty.
    [[nodiscard]] const T& Back() const
    {
        GEN_ASSERT(m_size > 0, "Array::Back() — array is empty");
        return m_data[m_size - 1];
    }

    /// @brief Returns a pointer to the underlying element storage.
    [[nodiscard]] T* Data() { return m_data; }

    /// @brief Returns a const pointer to the underlying element storage.
    [[nodiscard]] const T* Data() const { return m_data; }

    // ── Modifiers ───────────────────────────────────────────────────────────

    /// @brief Appends an element by copy. Grows if needed.
    /// @param value The value to copy into the array.
    void PushBack(const T& value)
    {
        EnsureCapacity(m_size + 1);
        new (m_data + m_size) T(value);
        ++m_size;
    }

    /// @brief Appends an element by move. Grows if needed.
    /// @param value The value to move into the array.
    void PushBack(T&& value)
    {
        EnsureCapacity(m_size + 1);
        new (m_data + m_size) T(static_cast<T&&>(value));
        ++m_size;
    }

    /// @brief Constructs an element in-place at the end. Grows if needed.
    /// @tparam Args Constructor argument types.
    /// @param args Arguments forwarded to T's constructor.
    /// @return Reference to the newly constructed element.
    template<typename... Args>
    T& EmplaceBack(Args&&... args)
    {
        EnsureCapacity(m_size + 1);
        T* ptr = new (m_data + m_size) T(static_cast<Args&&>(args)...);
        ++m_size;
        return *ptr;
    }

    /// @brief Removes and destroys the last element. Asserts non-empty.
    void PopBack()
    {
        GEN_ASSERT(m_size > 0, "Array::PopBack() — array is empty");
        --m_size;
        m_data[m_size].~T();
    }

    /// @brief Inserts an element at the given index, shifting subsequent elements.
    /// @param index Insertion position (0 to Size()).
    /// @param value The value to insert.
    void Insert(usize index, const T& value)
    {
        GEN_ASSERT(index <= m_size, "Array::Insert() — index out of bounds");
        EnsureCapacity(m_size + 1);

        // Shift elements right
        if (index < m_size)
        {
            // Move-construct the last element into the new slot
            new (m_data + m_size) T(static_cast<T&&>(m_data[m_size - 1]));
            // Shift intermediate elements backward
            for (usize i = m_size - 1; i > index; --i)
            {
                m_data[i] = static_cast<T&&>(m_data[i - 1]);
            }
            m_data[index].~T();
        }

        new (m_data + index) T(value);
        ++m_size;
    }

    /// @brief Removes the element at index, shifting subsequent elements left.
    /// @param index Index of the element to remove.
    /// @note Preserves order. Use RemoveSwapBack for O(1) unordered removal.
    void RemoveAt(usize index)
    {
        GEN_ASSERT(index < m_size, "Array::RemoveAt() — index out of bounds");
        m_data[index].~T();
        // Shift elements left
        for (usize i = index; i < m_size - 1; ++i)
        {
            new (m_data + i) T(static_cast<T&&>(m_data[i + 1]));
            m_data[i + 1].~T();
        }
        --m_size;
    }

    /// @brief Removes the element at index by swapping with the last element (O(1)).
    /// @param index Index of the element to remove.
    /// @note Does NOT preserve order.
    void RemoveSwapBack(usize index)
    {
        GEN_ASSERT(index < m_size, "Array::RemoveSwapBack() — index out of bounds");
        if (index != m_size - 1)
        {
            m_data[index] = static_cast<T&&>(m_data[m_size - 1]);
        }
        --m_size;
        m_data[m_size].~T();
    }

    /// @brief Destroys all elements. Does not release storage.
    void Clear()
    {
        DestroyAll();
        m_size = 0;
    }

    /// @brief Resizes the array to count elements.
    /// @param count Target element count. New elements are default-constructed.
    void Resize(usize count)
    {
        if (count > m_size)
        {
            EnsureCapacity(count);
            for (usize i = m_size; i < count; ++i)
            {
                new (m_data + i) T();
            }
        }
        else if (count < m_size)
        {
            if constexpr (!std::is_trivially_destructible_v<T>)
            {
                for (usize i = count; i < m_size; ++i)
                {
                    m_data[i].~T();
                }
            }
        }
        m_size = count;
    }

    /// @brief Resizes the array, filling new elements with copies of value.
    /// @param count Target element count.
    /// @param value Value to copy into new elements.
    void Resize(usize count, const T& value)
    {
        if (count > m_size)
        {
            EnsureCapacity(count);
            for (usize i = m_size; i < count; ++i)
            {
                new (m_data + i) T(value);
            }
        }
        else if (count < m_size)
        {
            if constexpr (!std::is_trivially_destructible_v<T>)
            {
                for (usize i = count; i < m_size; ++i)
                {
                    m_data[i].~T();
                }
            }
        }
        m_size = count;
    }

    // ── Conversions ─────────────────────────────────────────────────────────

    /// @brief Returns a Span view over all elements.
    [[nodiscard]] Span<T> ToSpan() { return Span<T>(m_data, m_size); }

    /// @brief Returns a const Span view over all elements.
    [[nodiscard]] Span<const T> ToSpan() const { return Span<const T>(m_data, m_size); }

    /// @brief Implicit conversion to Span<T>.
    operator Span<T>() { return ToSpan(); }

    /// @brief Implicit conversion to Span<const T>.
    operator Span<const T>() const { return ToSpan(); }

    // ── Iterator Support (range-based for) ──────────────────────────────────

    [[nodiscard]] T* begin() { return m_data; }
    [[nodiscard]] T* end() { return m_data + m_size; }
    [[nodiscard]] const T* begin() const { return m_data; }
    [[nodiscard]] const T* end() const { return m_data + m_size; }

private:
    // ── Internal Helpers ────────────────────────────────────────────────────

    /// @brief Allocates raw storage for count elements (uninitialized).
    [[nodiscard]] T* AllocateStorage(usize count)
    {
        void* mem = m_allocator->Allocate(sizeof(T) * count, alignof(T));
        return static_cast<T*>(mem);
    }

    /// @brief Deallocates the current storage (does NOT destroy elements).
    void DeallocateStorage()
    {
        if (m_data)
        {
            m_allocator->Deallocate(m_data);
        }
    }

    /// @brief Destroys all live elements without changing size/capacity.
    void DestroyAll()
    {
        if constexpr (!std::is_trivially_destructible_v<T>)
        {
            for (usize i = 0; i < m_size; ++i)
            {
                m_data[i].~T();
            }
        }
    }

    /// @brief Moves count elements from src to dst. Destroys originals in src.
    /// @note dst must be uninitialized memory. src elements are destroyed after move.
    void MoveElements(T* dst, T* src, usize count)
    {
        if constexpr (std::is_trivially_copyable_v<T>)
        {
            if (count > 0)
            {
                std::memcpy(dst, src, sizeof(T) * count);
            }
        }
        else
        {
            for (usize i = 0; i < count; ++i)
            {
                new (dst + i) T(static_cast<T&&>(src[i]));
                src[i].~T();
            }
        }
    }

    /// @brief Ensures capacity for at least minCapacity elements, growing if needed.
    void EnsureCapacity(usize minCapacity)
    {
        if (minCapacity <= m_capacity)
        {
            return;
        }
        Grow(minCapacity);
    }

    /// @brief Grows storage to at least minCapacity. Uses geometric growth (2x).
    void Grow(usize minCapacity)
    {
        usize newCapacity = (m_capacity == 0) ? kMinCapacity : m_capacity * 2;
        while (newCapacity < minCapacity)
        {
            newCapacity *= 2;
        }

        T* newData = AllocateStorage(newCapacity);
        GEN_ASSERT(newData != nullptr, "Array::Grow — allocation failed");

        if (m_size > 0)
        {
            MoveElements(newData, m_data, m_size);
        }

        DeallocateStorage();
        m_data     = newData;
        m_capacity = newCapacity;
    }

    Core::Memory::Allocator* m_allocator = nullptr;
    T*                       m_data      = nullptr;
    usize                    m_size      = 0;
    usize                    m_capacity  = 0;
};

} // namespace Genesis
