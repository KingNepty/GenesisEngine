#pragma once

/// @file PostProcessSettingsPanel.h
/// @brief ImGui panel for scene-level post process settings.

namespace Genesis::ECS { class Registry; }
namespace Genesis::ECS { struct Entity; }

namespace Genesis::Editor
{

class PostProcessSettingsPanel
{
public:
    PostProcessSettingsPanel() = default;
    ~PostProcessSettingsPanel() = default;

    [[nodiscard]] bool Draw(ECS::Registry& registry, ECS::Entity* outCreatedEntity, bool* pOpen = nullptr);
    [[nodiscard]] bool Draw(ECS::Registry& registry, bool* pOpen = nullptr);
};

} // namespace Genesis::Editor
