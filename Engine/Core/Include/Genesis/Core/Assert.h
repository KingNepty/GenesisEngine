#pragma once

/// @file Assert.h
/// @brief Assertion macros for the Genesis Engine.
/// @details Provides debug-only assertions (GEN_ASSERT), always-on verification
///          (GEN_VERIFY), fatal error termination (GEN_FATAL), and unreachable
///          code markers (GEN_UNREACHABLE). No exceptions are used — assertions
///          trigger a debug break or program abort.

#include <Genesis/Core/Types.h>

#include <cstdio>
#include <cstdlib>

// ── Platform-Specific Debug Break ───────────────────────────────────────────

#if defined(_MSC_VER)
    #define GEN_DEBUG_BREAK() __debugbreak()
#elif defined(__clang__) || defined(__GNUC__)
    #define GEN_DEBUG_BREAK() __builtin_trap()
#else
    #define GEN_DEBUG_BREAK() std::abort()
#endif

// ── Internal Assertion Handler ──────────────────────────────────────────────

namespace Genesis::Core::Detail
{

/// @brief Internal assertion handler. Prints message and triggers debug break.
/// @param expression The stringified expression that failed.
/// @param file Source file where the assertion failed.
/// @param line Line number where the assertion failed.
/// @param message User-provided message (may be nullptr).
inline void AssertHandler(
    const char* expression,
    const char* file,
    Genesis::i32 line,
    const char* message)
{
    std::fprintf(stderr,
        "\n[GEN_ASSERT FAILED]\n"
        "  Expression: %s\n"
        "  File:       %s\n"
        "  Line:       %d\n"
        "  Message:    %s\n\n",
        expression,
        file,
        line,
        message ? message : "(none)");
    std::fflush(stderr);
    GEN_DEBUG_BREAK();
}

/// @brief Internal fatal error handler. Prints message and aborts.
/// @param file Source file where the fatal error was triggered.
/// @param line Line number where the fatal error was triggered.
/// @param message User-provided message.
inline void FatalHandler(
    const char* file,
    Genesis::i32 line,
    const char* message)
{
    std::fprintf(stderr,
        "\n[GEN_FATAL]\n"
        "  File:    %s\n"
        "  Line:    %d\n"
        "  Message: %s\n\n",
        file,
        line,
        message ? message : "(none)");
    std::fflush(stderr);
    std::abort();
}

} // namespace Genesis::Core::Detail

// ── GEN_ASSERT — Debug-Only Assertion ───────────────────────────────────────
// Stripped in Release and Shipping builds (NDEBUG defined).

#if defined(GEN_DEBUG) && !defined(NDEBUG)
    /// @brief Debug-only assertion. Stripped in Release/Shipping.
    /// @param expr Boolean expression to check.
    /// @param msg  Human-readable message describing the invariant.
    #define GEN_ASSERT(expr, msg)                                               \
        do                                                                      \
        {                                                                       \
            if (!(expr)) [[unlikely]]                                           \
            {                                                                   \
                ::Genesis::Core::Detail::AssertHandler(                         \
                    #expr, __FILE__, __LINE__, (msg));                          \
            }                                                                   \
        } while (false)
#else
    #define GEN_ASSERT(expr, msg) ((void)0)
#endif

// ── GEN_VERIFY — Always-On Assertion ────────────────────────────────────────
// Active in ALL build configurations, including Shipping.

/// @brief Always-on assertion. Active in all builds.
/// @param expr Boolean expression to check.
/// @param msg  Human-readable message describing the invariant.
#define GEN_VERIFY(expr, msg)                                                   \
    do                                                                          \
    {                                                                           \
        if (!(expr)) [[unlikely]]                                               \
        {                                                                       \
            ::Genesis::Core::Detail::AssertHandler(                             \
                #expr, __FILE__, __LINE__, (msg));                              \
        }                                                                       \
    } while (false)

// ── GEN_FATAL — Unconditional Abort ─────────────────────────────────────────

/// @brief Unconditional fatal error. Prints message and aborts.
/// @param msg Human-readable error description.
#define GEN_FATAL(msg)                                                          \
    do                                                                          \
    {                                                                           \
        ::Genesis::Core::Detail::FatalHandler(__FILE__, __LINE__, (msg));       \
    } while (false)

// ── GEN_UNREACHABLE — Dead Code Marker ──────────────────────────────────────

/// @brief Marks code that should never be reached. UB in Release if reached.
#if defined(GEN_DEBUG) && !defined(NDEBUG)
    #define GEN_UNREACHABLE()                                                   \
        do                                                                      \
        {                                                                       \
            ::Genesis::Core::Detail::FatalHandler(                             \
                __FILE__, __LINE__, "Unreachable code executed");               \
        } while (false)
#elif defined(_MSC_VER)
    #define GEN_UNREACHABLE() __assume(false)
#elif defined(__clang__) || defined(__GNUC__)
    #define GEN_UNREACHABLE() __builtin_unreachable()
#else
    #define GEN_UNREACHABLE() std::abort()
#endif
