#pragma once

/// @file ProfilerPanel.h
/// @brief ImGui panel for Runtime CPU/GPU profiling data.

#include <Genesis/Core/Types.h>

#include <array>

namespace Genesis::Runtime
{
struct EngineContext;
}

namespace Genesis::Editor
{

class ProfilerPanel
{
public:
    ProfilerPanel() = default;
    ~ProfilerPanel() = default;

    void Draw(const Runtime::EngineContext& ctx, bool* pOpen = nullptr);

private:
    std::array<f32, 120> m_frameHistory{};
    usize                m_frameHistoryCursor = 0;
};

} // namespace Genesis::Editor
