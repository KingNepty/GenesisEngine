#pragma once

/// @file RenderSettingsPanel.h
/// @brief ImGui panel for scene-level render settings.

#include <Genesis/Editor/PanelDrawContext.h>

namespace Genesis::ECS { struct Entity; }

namespace Genesis::Editor
{

class RenderSettingsPanel
{
public:
    RenderSettingsPanel() = default;
    ~RenderSettingsPanel() = default;

    /// @brief Draws render settings panel (auto-creates entity if missing).
    [[nodiscard]] bool Draw(PanelDrawContext& ctx, bool* pOpen = nullptr, ECS::Entity* outCreatedEntity = nullptr);
};

} // namespace Genesis::Editor
