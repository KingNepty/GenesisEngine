/// @file ConsolePanel.cpp
/// @brief Log viewer console panel with severity filtering and color coding.

#include <Genesis/Editor/Panels/ConsolePanel.h>
#include <Genesis/Core/Log/Log.h>
#include <imgui.h>
#include <cstring>
#include <cstdio>

namespace Genesis::Editor
{

// ── Severity Color LUT ──────────────────────────────────────────────────────

static ImVec4 GetSeverityColor(Core::Log::Severity severity)
{
    switch (severity)
    {
        case Core::Log::Severity::Trace: return ImVec4(0.55f, 0.55f, 0.55f, 1.0f);
        case Core::Log::Severity::Debug: return ImVec4(0.90f, 0.90f, 0.90f, 1.0f);
        case Core::Log::Severity::Info:  return ImVec4(0.40f, 1.00f, 0.40f, 1.0f);
        case Core::Log::Severity::Warn:  return ImVec4(1.00f, 1.00f, 0.40f, 1.0f);
        case Core::Log::Severity::Error: return ImVec4(1.00f, 0.40f, 0.40f, 1.0f);
        case Core::Log::Severity::Fatal: return ImVec4(1.00f, 0.20f, 0.20f, 1.0f);
    }
    return ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
}

static const char* GetSeverityTag(Core::Log::Severity severity)
{
    switch (severity)
    {
        case Core::Log::Severity::Trace: return "[TRACE]";
        case Core::Log::Severity::Debug: return "[DEBUG]";
        case Core::Log::Severity::Info:  return "[INFO] ";
        case Core::Log::Severity::Warn:  return "[WARN] ";
        case Core::Log::Severity::Error: return "[ERROR]";
        case Core::Log::Severity::Fatal: return "[FATAL]";
    }
    return "[?]";
}

// ── ConsolePanel::Draw ──────────────────────────────────────────────────────

bool ConsolePanel::Draw(PanelDrawContext& /*ctx*/, bool* pOpen)
{
    if (!ImGui::Begin("Console", pOpen))
    {
        ImGui::End();
        return false;
    }

    // ── Toolbar ─────────────────────────────────────────────────────────
    if (ImGui::SmallButton("Clear"))
    {
        Clear();
    }

    ImGui::SameLine();
    ImGui::Checkbox("Auto-scroll", &m_autoScroll);

    ImGui::SameLine();
    ImGui::Separator();

    // Severity filter toggles.
    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, GetSeverityColor(Core::Log::Severity::Trace));
    ImGui::Checkbox("Trace", &m_showTrace);
    ImGui::PopStyleColor();

    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, GetSeverityColor(Core::Log::Severity::Debug));
    ImGui::Checkbox("Debug", &m_showDebug);
    ImGui::PopStyleColor();

    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, GetSeverityColor(Core::Log::Severity::Info));
    ImGui::Checkbox("Info", &m_showInfo);
    ImGui::PopStyleColor();

    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, GetSeverityColor(Core::Log::Severity::Warn));
    ImGui::Checkbox("Warn", &m_showWarn);
    ImGui::PopStyleColor();

    ImGui::SameLine();
    ImGui::PushStyleColor(ImGuiCol_Text, GetSeverityColor(Core::Log::Severity::Error));
    ImGui::Checkbox("Error", &m_showError);
    ImGui::PopStyleColor();

    ImGui::Separator();

    // ── Log entries ─────────────────────────────────────────────────────
    ImGui::BeginChild("LogScrollRegion", ImVec2(0.0f, 0.0f), false,
                      ImGuiWindowFlags_HorizontalScrollbar);

    if (m_count == 0)
    {
        ImGui::TextDisabled("Console is empty.");
    }
    else
    {
        u32 start = (m_count >= kMaxEntries) ? m_writeIndex : 0;

        for (u32 i = 0; i < m_count; ++i)
        {
            u32 idx = (start + i) % kMaxEntries;
            const LogEntry& entry = m_entries[idx];

            // Apply severity filter.
            bool show = false;
            switch (entry.severity)
            {
                case Core::Log::Severity::Trace: show = m_showTrace; break;
                case Core::Log::Severity::Debug: show = m_showDebug; break;
                case Core::Log::Severity::Info:  show = m_showInfo;  break;
                case Core::Log::Severity::Warn:  show = m_showWarn;  break;
                case Core::Log::Severity::Error: show = m_showError; break;
                case Core::Log::Severity::Fatal: show = m_showError; break;
            }

            if (!show)
            {
                continue;
            }

            ImVec4 color = GetSeverityColor(entry.severity);
            ImGui::PushStyleColor(ImGuiCol_Text, color);
            ImGui::Text("%s %s", GetSeverityTag(entry.severity), entry.text);
            ImGui::PopStyleColor();
        }
    }

    // Auto-scroll to bottom when new content arrives.
    if (m_autoScroll && ImGui::GetScrollY() >= ImGui::GetScrollMaxY())
    {
        ImGui::SetScrollHereY(1.0f);
    }

    ImGui::EndChild();
    ImGui::End();
    return false;
}

// ── ConsolePanel::Clear ─────────────────────────────────────────────────────

void ConsolePanel::Clear()
{
    m_writeIndex = 0;
    m_count = 0;
}

} // namespace Genesis::Editor
