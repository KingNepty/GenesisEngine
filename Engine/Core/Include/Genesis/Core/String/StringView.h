#pragma once

/// @file StringView.h
/// @brief Non-owning, immutable view over a character string.
/// @details StringView is the preferred parameter type for string arguments
///          throughout the engine (R-API-10). Does not own memory, does not
///          require null-termination. Lightweight (pointer + length).

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Assert.h>

#include <cstring>

namespace Genesis
{

/// @brief Non-owning view over a character string.
///
/// Does not own or manage memory. The caller is responsible for ensuring
/// the underlying string data outlives the StringView. The viewed string
/// is NOT guaranteed to be null-terminated.
///
/// @note Prefer StringView over `const char*` for all string parameters.
class StringView
{
public:
    /// @brief Sentinel value for "not found" in search operations.
    static constexpr usize kNpos = ~usize(0);

    // ── Construction ────────────────────────────────────────────────────────

    /// @brief Constructs an empty string view.
    constexpr StringView()
        : m_data(nullptr)
        , m_length(0)
    {
    }

    /// @brief Constructs a string view from a pointer and length.
    /// @param data Pointer to the first character.
    /// @param length Number of characters in the view.
    constexpr StringView(const char* data, usize length)
        : m_data(data)
        , m_length(length)
    {
    }

    /// @brief Constructs a string view from a null-terminated C string.
    /// @param cstr Null-terminated string (must not be nullptr).
    StringView(const char* cstr) // NOLINT — intentional implicit conversion
        : m_data(cstr)
        , m_length(cstr ? std::strlen(cstr) : 0)
    {
    }

    // Default copy/move — trivial
    StringView(const StringView&) = default;
    StringView& operator=(const StringView&) = default;
    StringView(StringView&&) = default;
    StringView& operator=(StringView&&) = default;
    ~StringView() = default;

    // ── Accessors ───────────────────────────────────────────────────────────

    /// @brief Returns a pointer to the first character.
    [[nodiscard]] constexpr const char* Data() const { return m_data; }

    /// @brief Returns the number of characters in the view.
    [[nodiscard]] constexpr usize Length() const { return m_length; }

    /// @brief Returns true if the view is empty (length == 0).
    [[nodiscard]] constexpr bool IsEmpty() const { return m_length == 0; }

    // ── Element Access ──────────────────────────────────────────────────────

    /// @brief Accesses the character at the given index. Bounds-checked in debug.
    /// @param index Zero-based character index.
    [[nodiscard]] constexpr char operator[](usize index) const
    {
        GEN_ASSERT(index < m_length, "StringView::operator[] — index out of bounds");
        return m_data[index];
    }

    /// @brief Returns the first character. Asserts non-empty.
    [[nodiscard]] constexpr char Front() const
    {
        GEN_ASSERT(m_length > 0, "StringView::Front() — view is empty");
        return m_data[0];
    }

    /// @brief Returns the last character. Asserts non-empty.
    [[nodiscard]] constexpr char Back() const
    {
        GEN_ASSERT(m_length > 0, "StringView::Back() — view is empty");
        return m_data[m_length - 1];
    }

    // ── Sub-View Operations ─────────────────────────────────────────────────

    /// @brief Returns a sub-view starting at offset with given count.
    /// @param offset Start index.
    /// @param count Number of characters. If kNpos, takes all remaining.
    [[nodiscard]] constexpr StringView Substr(usize offset, usize count = kNpos) const
    {
        GEN_ASSERT(offset <= m_length, "StringView::Substr() — offset out of bounds");
        usize actualCount = count;
        if (count == kNpos || offset + count > m_length)
        {
            actualCount = m_length - offset;
        }
        return StringView(m_data + offset, actualCount);
    }

    /// @brief Returns a view of the first count characters.
    [[nodiscard]] constexpr StringView Prefix(usize count) const
    {
        GEN_ASSERT(count <= m_length, "StringView::Prefix() — count exceeds length");
        return StringView(m_data, count);
    }

    /// @brief Returns a view of the last count characters.
    [[nodiscard]] constexpr StringView Suffix(usize count) const
    {
        GEN_ASSERT(count <= m_length, "StringView::Suffix() — count exceeds length");
        return StringView(m_data + (m_length - count), count);
    }

    // ── Search Operations ───────────────────────────────────────────────────

    /// @brief Finds the first occurrence of a character.
    /// @param ch Character to find.
    /// @return Index of the character, or kNpos if not found.
    [[nodiscard]] usize Find(char ch) const
    {
        for (usize i = 0; i < m_length; ++i)
        {
            if (m_data[i] == ch)
            {
                return i;
            }
        }
        return kNpos;
    }

    /// @brief Finds the first occurrence of a substring.
    /// @param other The substring to search for.
    /// @return Index of the first character of the match, or kNpos if not found.
    [[nodiscard]] usize Find(StringView other) const
    {
        if (other.m_length > m_length)
        {
            return kNpos;
        }
        if (other.m_length == 0)
        {
            return 0;
        }
        for (usize i = 0; i <= m_length - other.m_length; ++i)
        {
            if (std::memcmp(m_data + i, other.m_data, other.m_length) == 0)
            {
                return i;
            }
        }
        return kNpos;
    }

    /// @brief Checks if the view contains the given character.
    [[nodiscard]] bool Contains(char ch) const { return Find(ch) != kNpos; }

    /// @brief Checks if the view contains the given substring.
    [[nodiscard]] bool Contains(StringView other) const { return Find(other) != kNpos; }

    /// @brief Checks if the view starts with the given prefix.
    [[nodiscard]] bool StartsWith(StringView prefix) const
    {
        if (prefix.m_length > m_length)
        {
            return false;
        }
        return std::memcmp(m_data, prefix.m_data, prefix.m_length) == 0;
    }

    /// @brief Checks if the view ends with the given suffix.
    [[nodiscard]] bool EndsWith(StringView suffix) const
    {
        if (suffix.m_length > m_length)
        {
            return false;
        }
        return std::memcmp(m_data + m_length - suffix.m_length,
                           suffix.m_data, suffix.m_length) == 0;
    }

    // ── Comparison ──────────────────────────────────────────────────────────

    /// @brief Equality comparison. Compares length and content.
    [[nodiscard]] bool operator==(StringView other) const
    {
        if (m_length != other.m_length)
        {
            return false;
        }
        if (m_data == other.m_data)
        {
            return true;
        }
        return std::memcmp(m_data, other.m_data, m_length) == 0;
    }

    /// @brief Inequality comparison.
    [[nodiscard]] bool operator!=(StringView other) const
    {
        return !(*this == other);
    }

    // ── Iterator Support (range-based for) ──────────────────────────────────

    [[nodiscard]] constexpr const char* begin() const { return m_data; }
    [[nodiscard]] constexpr const char* end() const { return m_data + m_length; }

private:
    const char* m_data   = nullptr;
    usize       m_length = 0;
};

} // namespace Genesis
