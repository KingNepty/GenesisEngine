#pragma once

/// @file Log.h
/// @brief Category-based, severity-filtered logging system.
/// @details Provides GEN_LOG_* macros for diagnostic output throughout the engine.
///          Severity filtering and category-based routing allow fine-grained
///          control over log output. Thread-safe via C stdio guarantees.
///          No dynamic allocation in the logging hot path.

#include <Genesis/Core/Types.h>

namespace Genesis::Core::Log
{

// ── Severity Levels ─────────────────────────────────────────────────────────

/// @brief Log message severity levels, ordered from least to most severe.
enum class Severity : u8
{
    Trace = 0,   ///< Extremely verbose. Disabled in Release.
    Debug = 1,   ///< Development diagnostics. Disabled in Release.
    Info  = 2,   ///< Normal operational messages.
    Warn  = 3,   ///< Abnormal but recoverable situations.
    Error = 4,   ///< Errors that affect functionality.
    Fatal = 5    ///< Unrecoverable errors. Program will abort.
};

// ── Log Categories ──────────────────────────────────────────────────────────

/// @brief Log categories for filtering output by engine subsystem.
enum class Category : u16
{
    Core      = 0,
    Renderer  = 1,
    ECS       = 2,
    Physics   = 3,
    Asset     = 4,
    Platform  = 5,
    JobSystem = 6,
    Scene     = 7,
    Game      = 8,
    Editor    = 9,
    Count
};

// ── Configuration ───────────────────────────────────────────────────────────

/// @brief Sets the minimum severity level for log output.
/// @param severity Messages below this severity will be suppressed.
void SetMinSeverity(Severity severity);

/// @brief Gets the current minimum severity level.
/// @return The current minimum severity level.
[[nodiscard]] Severity GetMinSeverity();

/// @brief Enables or disables a specific log category.
/// @param category The category to modify.
/// @param enabled true to enable, false to suppress.
void SetCategoryEnabled(Category category, bool enabled);

/// @brief Checks if a category is enabled for output.
/// @param category The category to check.
/// @return true if the category is enabled.
[[nodiscard]] bool IsCategoryEnabled(Category category);

// ── Core Log Function ───────────────────────────────────────────────────────

/// @brief Outputs a log message if severity and category pass filters.
/// @param severity Message severity.
/// @param category Message category.
/// @param file Source file (typically __FILE__).
/// @param line Source line (typically __LINE__).
/// @param fmt Printf-style format string.
/// @param ... Format arguments.
void LogMessage(
    Severity severity,
    Category category,
    const char* file,
    i32 line,
    const char* fmt, ...);

/// @brief Returns the string name of a severity level.
/// @param severity The severity to convert.
/// @return Static string (e.g., "TRACE", "INFO", "ERROR").
[[nodiscard]] const char* SeverityToString(Severity severity);

/// @brief Returns the string name of a category.
/// @param category The category to convert.
/// @return Static string (e.g., "Core", "Renderer", "ECS").
[[nodiscard]] const char* CategoryToString(Category category);

} // namespace Genesis::Core::Log

// ── Log Macros ──────────────────────────────────────────────────────────────

/// @brief Trace-level log (extremely verbose, stripped in Release).
#if defined(GEN_DEBUG) && !defined(NDEBUG)
    #define GEN_LOG_TRACE(category, fmt, ...)                                   \
        ::Genesis::Core::Log::LogMessage(                                       \
            ::Genesis::Core::Log::Severity::Trace,                              \
            (category), __FILE__, __LINE__, (fmt), ##__VA_ARGS__)
#else
    #define GEN_LOG_TRACE(category, fmt, ...) ((void)0)
#endif

/// @brief Debug-level log (development diagnostics, stripped in Release).
#if defined(GEN_DEBUG) && !defined(NDEBUG)
    #define GEN_LOG_DEBUG(category, fmt, ...)                                   \
        ::Genesis::Core::Log::LogMessage(                                       \
            ::Genesis::Core::Log::Severity::Debug,                              \
            (category), __FILE__, __LINE__, (fmt), ##__VA_ARGS__)
#else
    #define GEN_LOG_DEBUG(category, fmt, ...) ((void)0)
#endif

/// @brief Info-level log (normal operational messages).
#define GEN_LOG_INFO(category, fmt, ...)                                        \
    ::Genesis::Core::Log::LogMessage(                                           \
        ::Genesis::Core::Log::Severity::Info,                                   \
        (category), __FILE__, __LINE__, (fmt), ##__VA_ARGS__)

/// @brief Warning-level log (abnormal but recoverable).
#define GEN_LOG_WARN(category, fmt, ...)                                        \
    ::Genesis::Core::Log::LogMessage(                                           \
        ::Genesis::Core::Log::Severity::Warn,                                   \
        (category), __FILE__, __LINE__, (fmt), ##__VA_ARGS__)

/// @brief Error-level log (errors that affect functionality).
#define GEN_LOG_ERROR(category, fmt, ...)                                       \
    ::Genesis::Core::Log::LogMessage(                                           \
        ::Genesis::Core::Log::Severity::Error,                                  \
        (category), __FILE__, __LINE__, (fmt), ##__VA_ARGS__)

/// @brief Fatal-level log (unrecoverable, program will abort after logging).
#define GEN_LOG_FATAL(category, fmt, ...)                                       \
    ::Genesis::Core::Log::LogMessage(                                           \
        ::Genesis::Core::Log::Severity::Fatal,                                  \
        (category), __FILE__, __LINE__, (fmt), ##__VA_ARGS__)
