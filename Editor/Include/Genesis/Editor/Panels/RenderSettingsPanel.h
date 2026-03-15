#pragma once

/// @file RenderSettingsPanel.h
/// @brief ImGui panel for scene-level render settings.

namespace Genesis::ECS { class Registry; }

namespace Genesis::Editor
{

class RenderSettingsPanel
{
public:
    RenderSettingsPanel() = default;
    ~RenderSettingsPanel() = default;

    [[nodiscard]] bool Draw(ECS::Registry& registry, bool* pOpen = nullptr);
};

} // namespace Genesis::Editor
