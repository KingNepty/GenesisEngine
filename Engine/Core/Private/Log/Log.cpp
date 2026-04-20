/// @file Log.cpp
/// @brief Implementation of the Genesis logging system.
/// @details Category-based, severity-filtered logging to stdout/stderr.
///          Uses C stdio for thread-safe output (C11 guarantees).
///          No dynamic allocation in the log path.

#include <Genesis/Core/Log/Log.h>  // Matching header
#include <Genesis/Core/Assert.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>

#if defined(_WIN32)
    #include <windows.h>
    #include <io.h>
#else
    #include <unistd.h>
#endif

namespace Genesis::Core::Log
{

// ── Internal State ──────────────────────────────────────────────────────────
// Note: These are file-local (internal linkage), not global mutable state
// accessible from outside this TU. The Log module functions provide the
// interface. This is acceptable per R-ARCH-01 since the state is module-private
// and only reachable through the explicit function API.

namespace
{

/// @brief Current minimum severity threshold.
Severity s_minSeverity = Severity::Trace;

/// @brief Per-category enable flags. All enabled by default.
bool s_categoryEnabled[static_cast<u16>(Category::Count)] = {
    true, // Core
    true, // Renderer
    true, // ECS
    true, // Physics
    true, // Asset
    true, // Platform
    true, // JobSystem
    true, // Scene
    true, // Game
    true, // Editor
};

/// @brief ANSI color codes indexed by Severity.
const char* const kSeverityColors[] = {
    "\033[90m",    // Trace:  dark gray
    "\033[36m",    // Debug:  cyan
    "\033[37m",    // Info:   white
    "\033[33m",    // Warn:   yellow
    "\033[31m",    // Error:  red
    "\033[1;31m",  // Fatal:  bold red
};

/// @brief ANSI reset code.
const char* const kColorReset = "\033[0m";

/// @brief Maximum length for a single formatted log message.
constexpr usize kMaxMessageLength = 1024;

/// @brief Maximum length for the final output line (with prefix, file, etc.).
constexpr usize kMaxOutputLength = 2048;

/// @brief Thread-local recursion depth guard for log emission.
thread_local u32 s_logDepth = 0;

[[nodiscard]] FILE* GetOutputStream(Severity severity)
{
    return (severity >= Severity::Warn) ? stderr : stdout;
}

[[nodiscard]] bool SupportsAnsiColor(FILE* stream)
{
#if defined(_WIN32)
    const i32 fd = _fileno(stream);
    if (fd < 0 || _isatty(fd) == 0)
    {
        return false;
    }

    const DWORD stdHandleId = (stream == stdout) ? STD_OUTPUT_HANDLE : STD_ERROR_HANDLE;
    HANDLE handle = GetStdHandle(stdHandleId);
    if (handle == INVALID_HANDLE_VALUE || handle == nullptr)
    {
        return false;
    }

    DWORD mode = 0;
    if (!GetConsoleMode(handle, &mode))
    {
        return false;
    }

    if ((mode & ENABLE_VIRTUAL_TERMINAL_PROCESSING) == 0)
    {
        if (!SetConsoleMode(handle, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING))
        {
            return false;
        }
    }

    return true;
#else
    const i32 fd = fileno(stream);
    return (fd >= 0) && (isatty(fd) != 0);
#endif
}

} // anonymous namespace

// ── Configuration ───────────────────────────────────────────────────────────

void SetMinSeverity(Severity severity)
{
    s_minSeverity = severity;
}

[[nodiscard]] Severity GetMinSeverity()
{
    return s_minSeverity;
}

void SetCategoryEnabled(Category category, bool enabled)
{
    u16 index = static_cast<u16>(category);
    GEN_ASSERT(index < static_cast<u16>(Category::Count), "Invalid log category");
    s_categoryEnabled[index] = enabled;
}

[[nodiscard]] bool IsCategoryEnabled(Category category)
{
    u16 index = static_cast<u16>(category);
    if (index >= static_cast<u16>(Category::Count)) [[unlikely]]
    {
        return false;
    }
    return s_categoryEnabled[index];
}

// ── String Conversion ───────────────────────────────────────────────────────

[[nodiscard]] const char* SeverityToString(Severity severity)
{
    switch (severity)
    {
    case Severity::Trace: return "TRACE";
    case Severity::Debug: return "DEBUG";
    case Severity::Info:  return "INFO";
    case Severity::Warn:  return "WARN";
    case Severity::Error: return "ERROR";
    case Severity::Fatal: return "FATAL";
    }
    return "???";
}

[[nodiscard]] const char* CategoryToString(Category category)
{
    switch (category)
    {
    case Category::Core:      return "Core";
    case Category::Renderer:  return "Renderer";
    case Category::ECS:       return "ECS";
    case Category::Physics:   return "Physics";
    case Category::Asset:     return "Asset";
    case Category::Platform:  return "Platform";
    case Category::JobSystem: return "JobSystem";
    case Category::Scene:     return "Scene";
    case Category::Game:      return "Game";
    case Category::Editor:    return "Editor";
    default:                  return "Unknown";
    }
}

// ── Core Log Output ─────────────────────────────────────────────────────────

void LogMessage(
    Severity severity,
    Category category,
    const char* file,
    i32 line,
    const char* fmt, ...)
{
    // Re-entrant log calls can recurse indefinitely (for example when runtime
    // internals emit logs while a log is already being formatted/emitted).
    // Guard per-thread to prevent stack overflow.
    if (s_logDepth > 0)
    {
        return;
    }
    ++s_logDepth;

    // Early-out: severity filter
    if (severity < s_minSeverity)
    {
        --s_logDepth;
        return;
    }

    // Early-out: category filter
    if (!IsCategoryEnabled(category))
    {
        --s_logDepth;
        return;
    }

    // Format the user message
    char message[kMaxMessageLength];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(message, kMaxMessageLength, fmt, args);
    va_end(args);

    // Extract just the filename from the full path
    const char* filename = file;
    for (const char* p = file; *p != '\0'; ++p)
    {
        if (*p == '/' || *p == '\\')
        {
            filename = p + 1;
        }
    }

    FILE* outputStream = GetOutputStream(severity);
    const bool useColor = SupportsAnsiColor(outputStream);

    // Format the final output line
    char output[kMaxOutputLength];
    if (useColor)
    {
        std::snprintf(output, kMaxOutputLength,
            "%s[%-5s] [%-9s] %s (%s:%d)%s\n",
            kSeverityColors[static_cast<u8>(severity)],
            SeverityToString(severity),
            CategoryToString(category),
            message,
            filename,
            line,
            kColorReset);
    }
    else
    {
        std::snprintf(output, kMaxOutputLength,
            "[%-5s] [%-9s] %s (%s:%d)\n",
            SeverityToString(severity),
            CategoryToString(category),
            message,
            filename,
            line);
    }

    // Output to selected stream (thread-safe per C11 stdio guarantees)
    std::fputs(output, outputStream);
    std::fflush(outputStream);

    // Fatal: abort after logging
    if (severity == Severity::Fatal) [[unlikely]]
    {
        --s_logDepth;
        std::abort();
    }

    --s_logDepth;
}

} // namespace Genesis::Core::Log
