#pragma once

/// @file Hash.h
/// @brief Hash traits and utility functions for engine containers.
/// @details Provides the Hash<K> functor template with specializations for
///          common key types, plus FNV-1a hashing for raw byte sequences.
///          Used by HashMap and StringId.

#include <Genesis/Core/Types.h>

namespace Genesis
{

// ── FNV-1a Constants ────────────────────────────────────────────────────────

/// @brief FNV-1a 64-bit offset basis.
constexpr u64 kFnv1aOffsetBasis = 14695981039346656037ULL;

/// @brief FNV-1a 64-bit prime.
constexpr u64 kFnv1aPrime = 1099511628211ULL;

// ── Raw Byte Hashing ────────────────────────────────────────────────────────

/// @brief Computes a FNV-1a 64-bit hash over a byte sequence.
/// @param data Pointer to the data to hash.
/// @param size Number of bytes.
/// @return 64-bit FNV-1a hash value.
constexpr u64 Fnv1aHash(const char* data, usize size)
{
    u64 hash = kFnv1aOffsetBasis;
    for (usize i = 0; i < size; ++i)
    {
        hash ^= static_cast<u64>(static_cast<u8>(data[i]));
        hash *= kFnv1aPrime;
    }
    return hash;
}

// ── Integer Bit Mixing (splitmix64-style) ───────────────────────────────────

/// @brief Mixes bits of a 64-bit integer for use as a hash.
/// @param x The value to mix.
/// @return Mixed hash value.
[[nodiscard]] constexpr u64 MixHash64(u64 x)
{
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return x;
}

/// @brief Mixes bits of a 32-bit integer for use as a hash.
/// @param x The value to mix.
/// @return Mixed hash value (as u64).
[[nodiscard]] constexpr u64 MixHash32(u32 x)
{
    return MixHash64(static_cast<u64>(x));
}

// ── Hash Trait ──────────────────────────────────────────────────────────────

/// @brief Primary hash functor template. Must be specialized for custom types.
///
/// Specializations must provide:
/// @code
///     u64 operator()(const K& key) const;
/// @endcode
template<typename K>
struct Hash;

/// @brief Equality comparison functor. Default uses operator==.
/// @tparam T Type to compare.
template<typename T>
struct EqualTo
{
    [[nodiscard]] constexpr bool operator()(const T& a, const T& b) const
    {
        return a == b;
    }
};

// ── Specializations for Integral Types ──────────────────────────────────────

template<>
struct Hash<u8>
{
    [[nodiscard]] constexpr u64 operator()(u8 key) const { return MixHash64(key); }
};

template<>
struct Hash<u16>
{
    [[nodiscard]] constexpr u64 operator()(u16 key) const { return MixHash64(key); }
};

template<>
struct Hash<u32>
{
    [[nodiscard]] constexpr u64 operator()(u32 key) const { return MixHash32(key); }
};

template<>
struct Hash<u64>
{
    [[nodiscard]] constexpr u64 operator()(u64 key) const { return MixHash64(key); }
};

template<>
struct Hash<i8>
{
    [[nodiscard]] constexpr u64 operator()(i8 key) const { return MixHash64(static_cast<u64>(key)); }
};

template<>
struct Hash<i16>
{
    [[nodiscard]] constexpr u64 operator()(i16 key) const { return MixHash64(static_cast<u64>(key)); }
};

template<>
struct Hash<i32>
{
    [[nodiscard]] constexpr u64 operator()(i32 key) const { return MixHash64(static_cast<u64>(key)); }
};

template<>
struct Hash<i64>
{
    [[nodiscard]] constexpr u64 operator()(i64 key) const { return MixHash64(static_cast<u64>(key)); }
};

// ── Pointer Hash ────────────────────────────────────────────────────────────

template<typename T>
struct Hash<T*>
{
    [[nodiscard]] u64 operator()(T* key) const
    {
        return MixHash64(reinterpret_cast<u64>(key));
    }
};

} // namespace Genesis
