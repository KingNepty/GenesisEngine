#pragma once

/// @file Types.h
/// @brief Foundation type aliases for the entire Genesis Engine.
/// @details Provides fixed-width integer types, floating-point types,
///          size types, and common sentinel values. Every engine file
///          should include this header rather than using built-in types directly.

#include <cstddef>
#include <cstdint>

namespace Genesis
{

// ── Integer Types ───────────────────────────────────────────────────────────

using u8  = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

using i8  = std::int8_t;
using i16 = std::int16_t;
using i32 = std::int32_t;
using i64 = std::int64_t;

// ── Floating-Point Types ────────────────────────────────────────────────────

using f32 = float;
using f64 = double;

// ── Size Types ──────────────────────────────────────────────────────────────

using usize = std::size_t;
using isize = std::ptrdiff_t;

// ── Sentinel Values ─────────────────────────────────────────────────────────

/// @brief Invalid index sentinel (0xFFFFFFFF). Used for "no value" in u32 indices.
constexpr u32 kInvalidIndex = ~u32(0);

/// @brief Invalid 64-bit handle sentinel.
constexpr u64 kInvalidHandle = ~u64(0);

// ── Byte Type ───────────────────────────────────────────────────────────────

/// @brief Untyped byte alias for raw memory operations.
using Byte = u8;

// ── Null Pointer Type ───────────────────────────────────────────────────────

using NullptrType = std::nullptr_t;

} // namespace Genesis
