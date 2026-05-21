#pragma once

/// @file ConsolePanel.h
/// @brief Log viewer console panel with severity filtering.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Log/Log.h>
#include <Genesis/Editor/PanelDrawContext.h>

namespace Genesis::Editor
{

/// @brief ImGui panel displaying engine log messages with severity filtering.
///
/// Captures log messages from the engine's Log system and displays them
/// with color-coded severity. Supports filtering by severity level,
/// auto-scrolling, and clearing.
class ConsolePanel
{
public:
    ConsolePanel() = default;
    ~ConsolePanel() = default;

    /// @brief Draws the console panel.
    /// @return true if content was modified.
    [[nodiscard]] bool Draw(PanelDrawContext& ctx, bool* pOpen = nullptr);

    /// @brief Clears all captured log entries.
    void Clear();

private:
    static constexpr u32 kMaxEntries = 512;

    struct LogEntry
    {
        char text[256] = {};
        Core::Log::Severity severity = Core::Log::Severity::Info;
    };

    LogEntry m_entries[kMaxEntries] = {};
    u32      m_writeIndex = 0;
    u32      m_count      = 0;
    bool     m_autoScroll = true;
    bool     m_showTrace  = false;
    bool     m_showDebug  = true;
    bool     m_showInfo   = true;
    bool     m_showWarn   = true;
    bool     m_showError  = true;
};

} // namespace Genesis::Editor
