/// @file PostProcessSettingsPanel.cpp
/// @brief Implementation of scene-level post process settings panel.

#include <Genesis/Editor/Panels/PostProcessSettingsPanel.h>

#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/Scene/PostProcessSettingsComponent.h>

#include <imgui.h>

namespace Genesis::Editor
{

bool PostProcessSettingsPanel::Draw(ECS::Registry& registry, bool* pOpen)
{
    bool changed = false;
    ImGui::Begin("Post Process Settings", pOpen);

    ECS::Entity settingsEntity = ECS::Entity::Invalid();
    ECS::Query<ECS::Read<Scene::PostProcessSettingsComponent>> query(registry);
    query.ForEachWithEntity([&](ECS::Entity entity, const Scene::PostProcessSettingsComponent&)
    {
        if (!settingsEntity.IsValid())
        {
            settingsEntity = entity;
        }
    });

    if (!settingsEntity.IsValid())
    {
        ImGui::TextDisabled("No PostProcessSettingsComponent found in this scene");
        if (ImGui::Button("Create Post Process Settings"))
        {
            ECS::Entity entity = registry.CreateEntity();
            registry.AddComponent<Scene::PostProcessSettingsComponent>(
                entity,
                Scene::PostProcessSettingsComponent{});
            changed = true;
        }

        ImGui::End();
        return changed;
    }

    Scene::PostProcessSettingsComponent& settings =
        registry.GetComponent<Scene::PostProcessSettingsComponent>(settingsEntity);

    changed |= ImGui::Checkbox("Enable SSAO", &settings.enableSSAO);
    changed |= ImGui::DragFloat("SSAO Radius", &settings.ssaoRadius, 0.01f, 0.01f, 5.0f);
    changed |= ImGui::DragFloat("SSAO Bias", &settings.ssaoBias, 0.001f, 0.0f, 0.5f);
    changed |= ImGui::DragFloat("SSAO Intensity", &settings.ssaoIntensity, 0.01f, 0.0f, 4.0f);

    ImGui::Separator();

    changed |= ImGui::Checkbox("Enable Fog", &settings.enableFog);
    changed |= ImGui::ColorEdit3("Fog Color", &settings.fogColor.x);
    changed |= ImGui::DragFloat("Fog Density", &settings.fogDensity, 0.001f, 0.0f, 1.0f);

    ImGui::Separator();
    ImGui::Text("Exposure");
    changed |= ImGui::Checkbox("Enable Exposure", &settings.enableExposure);
    int exposureMode = settings.autoExposure ? 1 : 0;
    static const char* kExposureModes[] = { "Manual", "Auto" };
    if (ImGui::Combo("Exposure Mode", &exposureMode, kExposureModes, IM_ARRAYSIZE(kExposureModes)))
    {
        settings.autoExposure = (exposureMode == 1);
        changed = true;
    }
    if (settings.autoExposure)
    {
        changed |= ImGui::DragFloat("Auto Exposure Compensation", &settings.exposure, 0.01f, 0.0f, 4.0f);
    }
    else
    {
        changed |= ImGui::DragFloat("Exposure", &settings.exposure, 0.01f, 0.0f, 16.0f);
    }

    changed |= ImGui::Checkbox("Enable Tone Mapping", &settings.enableToneMapping);

    changed |= ImGui::Checkbox("Enable Gamma Correction", &settings.enableGammaCorrection);
    changed |= ImGui::DragFloat("Gamma", &settings.gamma, 0.01f, 0.5f, 4.0f);

    changed |= ImGui::Checkbox("Enable Color Grading", &settings.enableColorGrading);
    changed |= ImGui::DragFloat("Saturation", &settings.saturation, 0.01f, 0.0f, 2.0f);

    ImGui::TextDisabled("These settings are scene-persistent and runtime-readable.");

    ImGui::End();
    return changed;
}

} // namespace Genesis::Editor
