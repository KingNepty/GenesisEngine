#pragma once

/// @file Span.h
/// @brief Non-owning view over a contiguous sequence of elements.
/// @details Span<T> provides a lightweight, non-owning reference to a contiguous
///          range of elements. Used as the preferred parameter type for array-like
///          arguments throughout the engine (R-API-06). No allocation, no ownership.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Assert.h>

namespace Genesis
{

/// @brief Non-owning view over a contiguous sequence of T.
///
/// Does not own or manage memory. The caller is responsible for ensuring
/// the underlying data outlives the Span. Conceptually similar to std::span
/// but uses engine types and conventions.
///
/// @tparam T Element type. May be const-qualified for read-only views.
template<typename T>
class Span
{
public:
    // ── Construction ────────────────────────────────────────────────────────

    /// @brief Constructs an empty span.
    constexpr Span()
        : m_data(nullptr)
        , m_size(0)
    {
    }

    /// @brief Constructs a span from a pointer and element count.
    /// @param data Pointer to the first element.
    /// @param size Number of elements in the range.
    constexpr Span(T* data, usize size)
        : m_data(data)
        , m_size(size)
    {
    }

    /// @brief Constructs a span from a C-style array.
    /// @tparam N Array size (deduced automatically).
    template<usize N>
    constexpr Span(T (&arr)[N])
        : m_data(arr)
        , m_size(N)
    {
    }

    // Default copy/move — trivial since Span is just pointer + size
    Span(const Span&) = default;
    Span& operator=(const Span&) = default;
    Span(Span&&) = default;
    Span& operator=(Span&&) = default;
    ~Span() = default;

    // ── Accessors ───────────────────────────────────────────────────────────

    /// @brief Returns a pointer to the first element.
    [[nodiscard]] constexpr T* Data() const { return m_data; }

    /// @brief Returns the number of elements in the span.
    [[nodiscard]] constexpr usize Size() const { return m_size; }

    /// @brief Returns the total size in bytes (Size() * sizeof(T)).
    [[nodiscard]] constexpr usize SizeBytes() const { return m_size * sizeof(T); }

    /// @brief Returns true if the span contains no elements.
    [[nodiscard]] constexpr bool IsEmpty() const { return m_size == 0; }

    // ── Element Access ──────────────────────────────────────────────────────

    /// @brief Accesses the element at the given index. Bounds-checked in debug.
    /// @param index Zero-based element index.
    /// @return Reference to the element at index.
    [[nodiscard]] constexpr T& operator[](usize index) const
    {
        GEN_ASSERT(index < m_size, "Span::operator[] — index out of bounds");
        return m_data[index];
    }

    /// @brief Returns a reference to the first element. Asserts non-empty.
    [[nodiscard]] constexpr T& Front() const
    {
        GEN_ASSERT(m_size > 0, "Span::Front() — span is empty");
        return m_data[0];
    }

    /// @brief Returns a reference to the last element. Asserts non-empty.
    [[nodiscard]] constexpr T& Back() const
    {
        GEN_ASSERT(m_size > 0, "Span::Back() — span is empty");
        return m_data[m_size - 1];
    }

    // ── Sub-Span Operations ─────────────────────────────────────────────────

    /// @brief Returns a sub-span of the first count elements.
    /// @param count Number of elements from the start.
    [[nodiscard]] constexpr Span First(usize count) const
    {
        GEN_ASSERT(count <= m_size, "Span::First() — count exceeds size");
        return Span(m_data, count);
    }

    /// @brief Returns a sub-span of the last count elements.
    /// @param count Number of elements from the end.
    [[nodiscard]] constexpr Span Last(usize count) const
    {
        GEN_ASSERT(count <= m_size, "Span::Last() — count exceeds size");
        return Span(m_data + (m_size - count), count);
    }

    /// @brief Returns a sub-span starting at offset with given count.
    /// @param offset Start index of the sub-span.
    /// @param count Number of elements in the sub-span.
    [[nodiscard]] constexpr Span Subspan(usize offset, usize count) const
    {
        GEN_ASSERT(offset + count <= m_size, "Span::Subspan() — range out of bounds");
        return Span(m_data + offset, count);
    }

    // ── Iterator Support (range-based for) ──────────────────────────────────

    [[nodiscard]] constexpr T* begin() const { return m_data; }
    [[nodiscard]] constexpr T* end() const { return m_data + m_size; }

private:
    T*    m_data = nullptr;
    usize m_size = 0;
};

} // namespace Genesis
