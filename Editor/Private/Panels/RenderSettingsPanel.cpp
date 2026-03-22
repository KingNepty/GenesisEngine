/// @file RenderSettingsPanel.cpp
/// @brief Implementation of scene-level render settings panel.

#include <Genesis/Editor/Panels/RenderSettingsPanel.h>

#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/Scene/RenderSettingsComponent.h>

#include <imgui.h>

namespace Genesis::Editor
{

bool RenderSettingsPanel::Draw(ECS::Registry& registry, ECS::Entity* outCreatedEntity, bool* pOpen)
{
    bool changed = false;
    ImGui::Begin("Render Settings", pOpen);

    if (outCreatedEntity != nullptr)
    {
        *outCreatedEntity = ECS::Entity::Invalid();
    }

    ECS::Entity settingsEntity = ECS::Entity::Invalid();
    ECS::Query<ECS::Read<Scene::RenderSettingsComponent>> query(registry);
    query.ForEachWithEntity([&](ECS::Entity entity, const Scene::RenderSettingsComponent&)
    {
        if (!settingsEntity.IsValid())
        {
            settingsEntity = entity;
        }
    });

    if (!settingsEntity.IsValid())
    {
        ImGui::TextDisabled("No RenderSettingsComponent found in this scene");
        if (ImGui::Button("Create Render Settings"))
        {
            ECS::Entity entity = registry.CreateEntity();
            registry.AddComponent<Scene::RenderSettingsComponent>(entity, Scene::RenderSettingsComponent{});
            if (outCreatedEntity != nullptr)
            {
                *outCreatedEntity = entity;
            }
            changed = true;
        }

        ImGui::End();
        return changed;
    }

    Scene::RenderSettingsComponent& settings = registry.GetComponent<Scene::RenderSettingsComponent>(settingsEntity);

    changed |= ImGui::Checkbox("Enable Frustum Culling", &settings.enableFrustumCulling);
    changed |= ImGui::Checkbox("Enable Occlusion Culling", &settings.enableOcclusionCulling);

    ImGui::SeparatorText("Wind");
    changed |= ImGui::Checkbox("Enable Wind", &settings.enableWind);
    changed |= ImGui::Checkbox("Freeze Wind Time", &settings.freezeWindTime);
    changed |= ImGui::DragFloat("Wind Speed", &settings.windSpeed, 0.01f, 0.0f, 10.0f, "%.3f");
    changed |= ImGui::DragFloat("Wind Strength", &settings.windStrength, 0.01f, 0.0f, 8.0f, "%.3f");
    changed |= ImGui::DragFloat2("Wind Direction", &settings.windDirection.x, 0.01f, -1.0f, 1.0f, "%.3f");

    ImGui::TextDisabled("Occlusion culling is currently stored as scene config only.");

    ImGui::End();
    return changed;
}

bool RenderSettingsPanel::Draw(ECS::Registry& registry, bool* pOpen)
{
    return Draw(registry, nullptr, pOpen);
}

} // namespace Genesis::Editor
