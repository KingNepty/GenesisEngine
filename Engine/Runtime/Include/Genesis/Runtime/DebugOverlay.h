#pragma once

/// @file DebugOverlay.h
/// @brief ImGui-based debug overlay displaying live engine diagnostics.
/// @details Shows FPS counter, memory stats (System + Frame allocators),
///          ECS entity/system counts, and a scrolling log viewer.
///          Toggle visibility with F1. Rendered as an ImGui window.

#include <Genesis/Core/Types.h>

namespace Genesis::Runtime
{

struct EngineContext;

/// @brief Live debug overlay rendered via ImGui (Phase 11.8).
///
/// Reads engine diagnostics from EngineContext and presents them in
/// an ImGui window. Designed to be called once per frame between
/// ImGuiNewFrame() and ImGui::Render().
///
/// Usage:
///   DebugOverlay overlay;
///   overlay.Initialize(ctx);
///
///   // Each frame (after ImGui::NewFrame, before ImGui::Render):
///   overlay.Draw(ctx);
///
///   overlay.Shutdown();
class DebugOverlay
{
public:
    DebugOverlay() = default;
    ~DebugOverlay() = default;

    DebugOverlay(const DebugOverlay&) = delete;
    DebugOverlay& operator=(const DebugOverlay&) = delete;
    DebugOverlay(DebugOverlay&&) = delete;
    DebugOverlay& operator=(DebugOverlay&&) = delete;

    /// @brief Initializes the debug overlay.
    /// @param ctx Engine context for reading diagnostics.
    void Initialize(EngineContext& ctx);

    /// @brief Shuts down the debug overlay.
    void Shutdown();

    /// @brief Draws the debug overlay. Call once per frame between
    ///        ImGui::NewFrame() and ImGui::Render().
    /// @param ctx Engine context for reading live statistics.
    void Draw(EngineContext& ctx);

    /// @brief Returns true if the overlay is currently visible.
    [[nodiscard]] bool IsVisible() const { return m_visible; }

    /// @brief Toggles overlay visibility.
    void SetVisible(bool visible) { m_visible = visible; }

private:
    bool m_visible       = true;
    bool m_showLogViewer = true;
    bool m_initialized   = false;

    // ── FPS Tracking ────────────────────────────────────────────────────
    f32  m_fpsHistory[120] = {};
    u32  m_fpsHistoryIndex = 0;
    f32  m_fpsSmoothed     = 0.0f;

    // ── Log Viewer ──────────────────────────────────────────────────────
    static constexpr u32 kMaxLogEntries = 256;
    struct LogEntry
    {
        char text[256] = {};
        u8   severity  = 0;     ///< Maps to Core::Log::Severity
    };
    LogEntry m_logEntries[kMaxLogEntries] = {};
    u32      m_logWriteIndex = 0;
    u32      m_logCount      = 0;
    bool     m_logAutoScroll = true;

    /// @brief Draws the FPS & timing panel.
    void DrawPerformancePanel(EngineContext& ctx);

    /// @brief Draws the memory statistics panel.
    void DrawMemoryPanel(EngineContext& ctx);

    /// @brief Draws the ECS statistics panel.
    void DrawECSPanel(EngineContext& ctx);

    /// @brief Draws the log viewer panel.
    void DrawLogViewer();

    /// @brief Draws the shadow mapping debug panel (Phase 15).
    void DrawShadowPanel(EngineContext& ctx);
};

} // namespace Genesis::Runtime
