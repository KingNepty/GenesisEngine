#pragma once

/// @file PostProcessSettingsPanel.h
/// @brief ImGui panel for scene-level post process settings.

#include <Genesis/Editor/PanelDrawContext.h>

namespace Genesis::ECS { struct Entity; }

namespace Genesis::Editor
{

class PostProcessSettingsPanel
{
public:
    PostProcessSettingsPanel() = default;
    ~PostProcessSettingsPanel() = default;

    /// @brief Draws post process settings panel (auto-creates entity if missing).
    [[nodiscard]] bool Draw(PanelDrawContext& ctx, bool* pOpen = nullptr, ECS::Entity* outCreatedEntity = nullptr);
};

} // namespace Genesis::Editor
