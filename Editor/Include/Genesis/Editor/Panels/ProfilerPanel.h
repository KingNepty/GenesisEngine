#pragma once

/// @file ProfilerPanel.h
/// @brief ImGui panel for Runtime CPU/GPU profiling data.

#include <Genesis/Core/Types.h>
#include <Genesis/Editor/PanelDrawContext.h>

#include <array>

namespace Genesis::Editor
{

class ProfilerPanel
{
public:
    ProfilerPanel() = default;
    ~ProfilerPanel() = default;

    /// @brief Draws the profiler panel.
    /// @return true if content was modified.
    [[nodiscard]] bool Draw(PanelDrawContext& ctx, bool* pOpen = nullptr);

private:
    std::array<f32, 120> m_frameHistory{};
    usize                m_frameHistoryCursor = 0;
};

} // namespace Genesis::Editor
