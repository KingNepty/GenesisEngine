#pragma once

/// @file StringId.h
/// @brief Hashed string identifier for fast string comparison.
/// @details StringId stores a 64-bit FNV-1a hash of a string. Comparisons
///          are O(1) integer comparisons instead of O(n) string comparisons.
///          Hash can be computed at compile time via constexpr constructors.
///          Used for resource names, event names, and any string-keyed lookup.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Containers/Hash.h>
#include <Genesis/Core/String/StringView.h>

namespace Genesis
{

/// @brief Hashed string identifier (FNV-1a 64-bit).
///
/// Stores only the hash value — the original string is not retained.
/// In debug builds, consider using a debug string table to resolve
/// hashes back to their source strings for logging.
///
/// @code
///     constexpr StringId meshName("player_mesh");
///     if (assetName == meshName) { /* ... */ }
///
///     // Compile-time literal
///     constexpr StringId eventId = "collision"_sid;
/// @endcode
class StringId
{
public:
    /// @brief Constructs an invalid/empty StringId (hash = 0).
    constexpr StringId()
        : m_hash(0)
    {
    }

    /// @brief Constructs a StringId from a null-terminated C string.
    /// @param str Null-terminated string to hash.
    constexpr StringId(const char* str) // NOLINT — intentional implicit conversion
        : m_hash(str ? Fnv1aHash(str, ConstexprStrlen(str)) : 0)
    {
    }

    /// @brief Constructs a StringId from a string pointer and explicit length.
    /// @param str Pointer to the string data.
    /// @param length Number of characters to hash.
    constexpr StringId(const char* str, usize length)
        : m_hash(str ? Fnv1aHash(str, length) : 0)
    {
    }

    /// @brief Constructs a StringId from a StringView.
    /// @param view The string view to hash.
    constexpr StringId(StringView view)
        : m_hash(view.Data() ? Fnv1aHash(view.Data(), view.Length()) : 0)
    {
    }

    /// @brief Constructs a StringId from a pre-computed hash value.
    /// @param hash The pre-computed FNV-1a hash.
    [[nodiscard]] static constexpr StringId FromHash(u64 hash)
    {
        StringId id;
        id.m_hash = hash;
        return id;
    }

    // Default copy/move — trivial
    StringId(const StringId&) = default;
    StringId& operator=(const StringId&) = default;
    StringId(StringId&&) = default;
    StringId& operator=(StringId&&) = default;
    ~StringId() = default;

    // ── Accessors ───────────────────────────────────────────────────────────

    /// @brief Returns the 64-bit hash value.
    [[nodiscard]] constexpr u64 GetHash() const { return m_hash; }

    /// @brief Returns true if this is a valid (non-zero) StringId.
    [[nodiscard]] constexpr bool IsValid() const { return m_hash != 0; }

    // ── Comparison ──────────────────────────────────────────────────────────

    [[nodiscard]] constexpr bool operator==(StringId other) const { return m_hash == other.m_hash; }
    [[nodiscard]] constexpr bool operator!=(StringId other) const { return m_hash != other.m_hash; }
    [[nodiscard]] constexpr bool operator<(StringId other) const { return m_hash < other.m_hash; }
    [[nodiscard]] constexpr bool operator>(StringId other) const { return m_hash > other.m_hash; }
    [[nodiscard]] constexpr bool operator<=(StringId other) const { return m_hash <= other.m_hash; }
    [[nodiscard]] constexpr bool operator>=(StringId other) const { return m_hash >= other.m_hash; }

private:
    /// @brief Constexpr strlen for compile-time hash computation.
    [[nodiscard]] static constexpr usize ConstexprStrlen(const char* str)
    {
        usize len = 0;
        while (str[len] != '\0')
        {
            ++len;
        }
        return len;
    }

    u64 m_hash = 0;
};

// ── Hash Specialization ─────────────────────────────────────────────────────

/// @brief Hash specialization for StringId (identity — already hashed).
template<>
struct Hash<StringId>
{
    [[nodiscard]] constexpr u64 operator()(StringId id) const { return id.GetHash(); }
};

// ── User-Defined Literal ────────────────────────────────────────────────────

/// @brief Compile-time string hashing literal: "name"_sid
/// @code
///     constexpr StringId id = "player"_sid;
/// @endcode
[[nodiscard]] constexpr StringId operator""_sid(const char* str, usize length)
{
    return StringId(str, length);
}

} // namespace Genesis
