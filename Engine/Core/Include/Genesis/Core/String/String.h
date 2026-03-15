#pragma once

/// @file String.h
/// @brief Allocator-aware owning string type.
/// @details String is the engine's owning string class. Always null-terminated.
///          All memory managed through an explicit Allocator*. Move-only to prevent
///          accidental copies. Provides conversion to/from StringView.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/String/StringView.h>

namespace Genesis::Core::Memory { class Allocator; }

namespace Genesis
{

/// @brief Allocator-aware, null-terminated owning string.
///
/// Stores its characters in a dynamically allocated buffer obtained from the
/// provided allocator. The buffer always contains a null terminator. Length
/// does not include the null terminator; capacity is the maximum number of
/// characters storable (allocated bytes = capacity + 1).
///
/// Move-only. Use Clone() for explicit deep copies.
///
/// @code
///     String name(&alloc, "Genesis Engine");
///     name.Append(" v1.0");
///     StringView view = name.ToView();
/// @endcode
class String
{
public:
    // ── Construction / Destruction ──────────────────────────────────────────

    /// @brief Constructs an empty string backed by the given allocator.
    /// @param allocator Memory allocator. Must outlive the string.
    explicit String(Core::Memory::Allocator* allocator);

    /// @brief Constructs a string from a null-terminated C string.
    /// @param allocator Memory allocator.
    /// @param cstr Null-terminated source string.
    String(Core::Memory::Allocator* allocator, const char* cstr);

    /// @brief Constructs a string from a character buffer and length.
    /// @param allocator Memory allocator.
    /// @param data Pointer to character data.
    /// @param length Number of characters (not including null terminator).
    String(Core::Memory::Allocator* allocator, const char* data, usize length);

    /// @brief Constructs a string from a StringView.
    /// @param allocator Memory allocator.
    /// @param view Source string view to copy.
    String(Core::Memory::Allocator* allocator, StringView view);

    /// @brief Destroys the string and frees its buffer.
    ~String();

    // ── Move-Only ───────────────────────────────────────────────────────────

    String(String&& other) noexcept;
    String& operator=(String&& other) noexcept;

    // No copies — use Clone() for explicit deep copy
    String(const String&) = delete;
    String& operator=(const String&) = delete;

    /// @brief Creates a deep copy of this string using the specified allocator.
    /// @param allocator Allocator for the cloned string's storage.
    /// @return A new String containing a copy of this string's data.
    [[nodiscard]] String Clone(Core::Memory::Allocator* allocator) const;

    // ── Capacity ────────────────────────────────────────────────────────────

    /// @brief Returns the number of characters (excluding null terminator).
    [[nodiscard]] usize Length() const { return m_length; }

    /// @brief Returns the maximum storable characters (excluding null terminator).
    [[nodiscard]] usize Capacity() const { return m_capacity; }

    /// @brief Returns true if the string is empty (length == 0).
    [[nodiscard]] bool IsEmpty() const { return m_length == 0; }

    /// @brief Ensures capacity for at least minCapacity characters.
    /// @param minCapacity Minimum number of characters (excluding null terminator).
    void Reserve(usize minCapacity);

    // ── Element Access ──────────────────────────────────────────────────────

    /// @brief Returns a pointer to the null-terminated character data.
    [[nodiscard]] const char* CStr() const { return m_data ? m_data : ""; }

    /// @brief Returns a pointer to the null-terminated character data.
    [[nodiscard]] const char* Data() const { return m_data ? m_data : ""; }

    /// @brief Returns a mutable pointer to the character data.
    [[nodiscard]] char* Data() { return m_data; }

    /// @brief Accesses the character at the given index. Bounds-checked in debug.
    [[nodiscard]] char operator[](usize index) const
    {
        GEN_ASSERT(index < m_length, "String::operator[] — index out of bounds");
        return m_data[index];
    }

    /// @brief Accesses the character at the given index (mutable). Bounds-checked in debug.
    [[nodiscard]] char& operator[](usize index)
    {
        GEN_ASSERT(index < m_length, "String::operator[] — index out of bounds");
        return m_data[index];
    }

    /// @brief Returns the first character. Asserts non-empty.
    [[nodiscard]] char Front() const
    {
        GEN_ASSERT(m_length > 0, "String::Front() — string is empty");
        return m_data[0];
    }

    /// @brief Returns the last character. Asserts non-empty.
    [[nodiscard]] char Back() const
    {
        GEN_ASSERT(m_length > 0, "String::Back() — string is empty");
        return m_data[m_length - 1];
    }

    // ── Modifiers ───────────────────────────────────────────────────────────

    /// @brief Appends a single character.
    /// @param ch The character to append.
    void PushBack(char ch);

    /// @brief Appends a StringView.
    /// @param view The string view to append.
    void Append(StringView view);

    /// @brief Appends a null-terminated C string.
    /// @param cstr The C string to append.
    void Append(const char* cstr);

    /// @brief Appends a character buffer of a given length.
    /// @param data Pointer to characters.
    /// @param length Number of characters to append.
    void Append(const char* data, usize length);

    /// @brief Shorthand for Append(StringView).
    String& operator+=(StringView view)
    {
        Append(view);
        return *this;
    }

    /// @brief Shorthand for Append(char).
    String& operator+=(char ch)
    {
        PushBack(ch);
        return *this;
    }

    /// @brief Clears the string content. Does not release storage.
    void Clear();

    /// @brief Resizes the string to count characters.
    /// @param count Target character count.
    /// @param fill Character used to fill new positions if growing.
    void Resize(usize count, char fill = '\0');

    // ── Conversions ─────────────────────────────────────────────────────────

    /// @brief Returns a non-owning StringView over the string content.
    [[nodiscard]] StringView ToView() const { return StringView(m_data, m_length); }

    /// @brief Implicit conversion to StringView.
    operator StringView() const { return ToView(); } // NOLINT — intentional

    // ── Comparison ──────────────────────────────────────────────────────────

    [[nodiscard]] bool operator==(StringView other) const { return ToView() == other; }
    [[nodiscard]] bool operator!=(StringView other) const { return ToView() != other; }

    // ── Iterator Support (range-based for) ──────────────────────────────────

    [[nodiscard]] const char* begin() const { return m_data; }
    [[nodiscard]] const char* end() const { return m_data + m_length; }
    [[nodiscard]] char* begin() { return m_data; }
    [[nodiscard]] char* end() { return m_data + m_length; }

private:
    /// @brief Grows the buffer to at least minCapacity characters.
    void Grow(usize minCapacity);

    Core::Memory::Allocator* m_allocator = nullptr;
    char*                    m_data      = nullptr;
    usize                    m_length    = 0;
    usize                    m_capacity  = 0; // Max chars storable (excl. null)
};

} // namespace Genesis
