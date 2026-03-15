#pragma once

/// @file MathCommon.h
/// @brief Common math utility functions and constants used throughout the engine.
/// @details Provides alignment helpers, power-of-two checks, min/max, math
///          constants (pi, epsilon), trigonometric helpers, and other fundamental
///          math operations. All constexpr where possible.

#include <Genesis/Core/Types.h>

#include <cmath>

namespace Genesis
{

// ── Mathematical Constants ──────────────────────────────────────────────────

/// @brief Pi (3.14159...).
constexpr f32 kPi = 3.14159265358979323846f;

/// @brief Two times Pi (6.28318...).
constexpr f32 kTwoPi = 2.0f * kPi;

/// @brief Half of Pi (1.57079...).
constexpr f32 kHalfPi = 0.5f * kPi;

/// @brief One over Pi (0.31830...).
constexpr f32 kInvPi = 1.0f / kPi;

/// @brief Euler's number (2.71828...).
constexpr f32 kEuler = 2.71828182845904523536f;

/// @brief General-purpose floating-point comparison epsilon.
constexpr f32 kEpsilon = 1e-6f;

/// @brief Smaller epsilon for high-precision comparisons.
constexpr f32 kSmallEpsilon = 1e-8f;

/// @brief Large epsilon for loose comparisons (e.g., geometry).
constexpr f32 kLargeEpsilon = 1e-4f;

/// @brief Maximum representable f32 value.
constexpr f32 kF32Max = 3.402823466e+38f;

/// @brief Lowest representable f32 value (most negative).
constexpr f32 kF32Lowest = -3.402823466e+38f;

/// @brief Positive infinity.
constexpr f32 kInfinity = kF32Max;

// ── Alignment Utilities ─────────────────────────────────────────────────────

/// @brief Aligns a value up to the next multiple of alignment.
/// @param value The value to align.
/// @param alignment The alignment boundary (must be a power of 2).
/// @return The aligned value.
[[nodiscard]] constexpr usize AlignUp(usize value, usize alignment)
{
    return (value + (alignment - 1)) & ~(alignment - 1);
}

/// @brief Aligns a value down to the previous multiple of alignment.
/// @param value The value to align.
/// @param alignment The alignment boundary (must be a power of 2).
/// @return The aligned value.
[[nodiscard]] constexpr usize AlignDown(usize value, usize alignment)
{
    return value & ~(alignment - 1);
}

/// @brief Checks if a value is a power of two.
/// @param value The value to check.
/// @return true if value is a power of two, false otherwise.
[[nodiscard]] constexpr bool IsPowerOfTwo(usize value)
{
    return value != 0 && (value & (value - 1)) == 0;
}

/// @brief Checks if a pointer is aligned to the given boundary.
/// @param ptr The pointer to check.
/// @param alignment The alignment boundary (must be a power of 2).
/// @return true if the pointer is properly aligned.
[[nodiscard]] inline bool IsAligned(const void* ptr, usize alignment)
{
    return (reinterpret_cast<usize>(ptr) & (alignment - 1)) == 0;
}

// ── Min / Max / Clamp ───────────────────────────────────────────────────────

/// @brief Returns the minimum of two values.
template<typename T>
[[nodiscard]] constexpr T Min(T a, T b)
{
    return (a < b) ? a : b;
}

/// @brief Returns the maximum of two values.
template<typename T>
[[nodiscard]] constexpr T Max(T a, T b)
{
    return (a > b) ? a : b;
}

/// @brief Clamps a value between a minimum and maximum.
template<typename T>
[[nodiscard]] constexpr T Clamp(T value, T minVal, T maxVal)
{
    return Min(Max(value, minVal), maxVal);
}

// ── Interpolation ───────────────────────────────────────────────────────────

/// @brief Linearly interpolates between a and b by t.
/// @param a Start value.
/// @param b End value.
/// @param t Interpolation factor [0, 1].
[[nodiscard]] constexpr f32 Lerp(f32 a, f32 b, f32 t)
{
    return a + (b - a) * t;
}

/// @brief Inverse lerp: computes t from value in range [a, b].
/// @param a Range start.
/// @param b Range end.
/// @param value The value to find t for.
/// @return t such that Lerp(a, b, t) == value.
[[nodiscard]] constexpr f32 InverseLerp(f32 a, f32 b, f32 value)
{
    return (b != a) ? (value - a) / (b - a) : 0.0f;
}

/// @brief Remaps a value from one range to another.
/// @param value Input value.
/// @param fromMin Source range minimum.
/// @param fromMax Source range maximum.
/// @param toMin Destination range minimum.
/// @param toMax Destination range maximum.
[[nodiscard]] constexpr f32 Remap(f32 value, f32 fromMin, f32 fromMax, f32 toMin, f32 toMax)
{
    return Lerp(toMin, toMax, InverseLerp(fromMin, fromMax, value));
}

/// @brief Smooth interpolation using Hermite polynomial (3t² - 2t³).
/// @param t Interpolation factor [0, 1].
[[nodiscard]] constexpr f32 SmoothStep(f32 t)
{
    t = Clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// ── Scalar Math ─────────────────────────────────────────────────────────────

/// @brief Returns the absolute value.
template<typename T>
[[nodiscard]] constexpr T Abs(T value)
{
    return (value < T(0)) ? -value : value;
}

/// @brief Returns the sign of a value: -1, 0, or +1.
template<typename T>
[[nodiscard]] constexpr T Sign(T value)
{
    return (value > T(0)) ? T(1) : ((value < T(0)) ? T(-1) : T(0));
}

/// @brief Returns the square root of a value.
/// @param value Non-negative value.
[[nodiscard]] inline f32 Sqrt(f32 value)
{
    return std::sqrt(value);
}

/// @brief Returns the reciprocal square root (1 / sqrt(value)).
/// @param value Positive value.
[[nodiscard]] inline f32 InvSqrt(f32 value)
{
    return 1.0f / std::sqrt(value);
}

/// @brief Returns the floor of a value.
[[nodiscard]] inline f32 Floor(f32 value)
{
    return std::floor(value);
}

/// @brief Returns the ceiling of a value.
[[nodiscard]] inline f32 Ceil(f32 value)
{
    return std::ceil(value);
}

/// @brief Returns the value modulo divisor (floating-point).
[[nodiscard]] inline f32 Fmod(f32 value, f32 divisor)
{
    return std::fmod(value, divisor);
}

// ── Trigonometry ────────────────────────────────────────────────────────────

/// @brief Converts degrees to radians.
[[nodiscard]] constexpr f32 DegToRad(f32 degrees)
{
    return degrees * (kPi / 180.0f);
}

/// @brief Converts radians to degrees.
[[nodiscard]] constexpr f32 RadToDeg(f32 radians)
{
    return radians * (180.0f / kPi);
}

/// @brief Returns the sine of an angle in radians.
[[nodiscard]] inline f32 Sin(f32 radians)
{
    return std::sin(radians);
}

/// @brief Returns the cosine of an angle in radians.
[[nodiscard]] inline f32 Cos(f32 radians)
{
    return std::cos(radians);
}

/// @brief Returns the tangent of an angle in radians.
[[nodiscard]] inline f32 Tan(f32 radians)
{
    return std::tan(radians);
}

/// @brief Returns the arc sine in radians.
[[nodiscard]] inline f32 Asin(f32 value)
{
    return std::asin(value);
}

/// @brief Returns the arc cosine in radians.
[[nodiscard]] inline f32 Acos(f32 value)
{
    return std::acos(value);
}

/// @brief Returns the arc tangent of y/x in radians, using signs to determine quadrant.
[[nodiscard]] inline f32 Atan2(f32 y, f32 x)
{
    return std::atan2(y, x);
}

// ── Comparison ──────────────────────────────────────────────────────────────

/// @brief Checks if two floating-point values are approximately equal.
/// @param a First value.
/// @param b Second value.
/// @param epsilon Tolerance for comparison.
[[nodiscard]] constexpr bool ApproxEqual(f32 a, f32 b, f32 epsilon = kEpsilon)
{
    return Abs(a - b) <= epsilon;
}

/// @brief Checks if a value is approximately zero.
/// @param value Value to check.
/// @param epsilon Tolerance.
[[nodiscard]] constexpr bool ApproxZero(f32 value, f32 epsilon = kEpsilon)
{
    return Abs(value) <= epsilon;
}

// ── Bit Utilities ───────────────────────────────────────────────────────────

/// @brief Rounds up to the next power of two.
/// @param value The value to round up.
/// @return The next power of two >= value.
[[nodiscard]] constexpr u32 NextPowerOfTwo(u32 value)
{
    if (value == 0)
    {
        return 1;
    }
    value--;
    value |= value >> 1;
    value |= value >> 2;
    value |= value >> 4;
    value |= value >> 8;
    value |= value >> 16;
    value++;
    return value;
}

/// @brief Default alignment for general allocations.
constexpr usize kDefaultAlignment = alignof(void*);

} // namespace Genesis
