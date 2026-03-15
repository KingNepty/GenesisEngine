/// @file PostProcessSettingsPanel.cpp
/// @brief Implementation of scene-level post process settings panel.

#include <Genesis/Editor/Panels/PostProcessSettingsPanel.h>

#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/Scene/PostProcessSettingsComponent.h>

#include <imgui.h>

namespace Genesis::Editor
{

bool PostProcessSettingsPanel::Draw(ECS::Registry& registry, ECS::Entity* outCreatedEntity, bool* pOpen)
{
    bool changed = false;
    ImGui::Begin("Post Process Settings", pOpen);

    if (outCreatedEntity != nullptr)
    {
        *outCreatedEntity = ECS::Entity::Invalid();
    }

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
            if (outCreatedEntity != nullptr)
            {
                *outCreatedEntity = entity;
            }
            changed = true;
        }

        ImGui::End();
        return changed;
    }

    Scene::PostProcessSettingsComponent& settings =
        registry.GetComponent<Scene::PostProcessSettingsComponent>(settingsEntity);

    if (ImGui::CollapsingHeader("Anti-Aliasing", ImGuiTreeNodeFlags_DefaultOpen))
    {
        int aaMode = static_cast<int>(settings.antiAliasingMode);
        static const char* kAaModes[] = { "None", "FXAA", "TAA", "SMAA", "MSAA", "SMAA x2", "SMAA x4" };
        if (ImGui::Combo("Mode", &aaMode, kAaModes, IM_ARRAYSIZE(kAaModes)))
        {
            settings.antiAliasingMode = static_cast<Scene::AntiAliasingMode>(aaMode);
            changed = true;
        }

        if (settings.antiAliasingMode == Scene::AntiAliasingMode::MSAA)
        {
            ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.2f, 1.0f),
                "MSAA is not recommended when deferred renderer is used");
        }

        if (settings.antiAliasingMode == Scene::AntiAliasingMode::FXAA)
        {
            changed |= ImGui::DragFloat("FXAA Edge Threshold", &settings.fxaaEdgeThreshold, 0.001f, 0.01f, 0.50f);
            changed |= ImGui::DragFloat("FXAA Subpixel Blend", &settings.fxaaSubpixelBlend, 0.005f, 0.0f, 1.0f);
        }
        else if (settings.antiAliasingMode == Scene::AntiAliasingMode::SMAA
            || settings.antiAliasingMode == Scene::AntiAliasingMode::SMAA2x
            || settings.antiAliasingMode == Scene::AntiAliasingMode::SMAA4x)
        {
            changed |= ImGui::DragFloat("SMAA Edge Threshold", &settings.smaaEdgeThreshold, 0.001f, 0.01f, 0.50f);
            changed |= ImGui::DragFloat("SMAA Max Search Steps", &settings.smaaMaxSearchSteps, 1.0f, 4.0f, 64.0f);
            changed |= ImGui::DragFloat("SMAA Corner Rounding", &settings.smaaCornerRounding, 1.0f, 0.0f, 100.0f);
        }
        else if (settings.antiAliasingMode == Scene::AntiAliasingMode::TAA)
        {
            ImGui::TextDisabled("TAA settings will appear when TAA is implemented.");
        }
        else if (settings.antiAliasingMode == Scene::AntiAliasingMode::MSAA)
        {
            ImGui::TextDisabled("MSAA settings will appear when MSAA is implemented.");
        }

        if (settings.antiAliasingMode == Scene::AntiAliasingMode::TAA
            || settings.antiAliasingMode == Scene::AntiAliasingMode::MSAA)
        {
            ImGui::TextDisabled("Only FXAA and SMAA variants are currently implemented.");
        }
    }

    if (ImGui::CollapsingHeader("SSAO", ImGuiTreeNodeFlags_DefaultOpen))
    {
        changed |= ImGui::Checkbox("Enable SSAO", &settings.enableSSAO);
        changed |= ImGui::DragFloat("SSAO Radius", &settings.ssaoRadius, 0.01f, 0.01f, 5.0f);
        changed |= ImGui::DragFloat("SSAO Bias", &settings.ssaoBias, 0.001f, 0.0f, 0.5f);
        changed |= ImGui::DragFloat("SSAO Intensity", &settings.ssaoIntensity, 0.01f, 0.0f, 4.0f);
    }

    if (ImGui::CollapsingHeader("Fog", ImGuiTreeNodeFlags_DefaultOpen))
    {
        changed |= ImGui::Checkbox("Enable Fog", &settings.enableFog);
        changed |= ImGui::ColorEdit3("Fog Color", &settings.fogColor.x);
        changed |= ImGui::DragFloat("Fog Density", &settings.fogDensity, 0.001f, 0.0f, 1.0f);
    }

    if (ImGui::CollapsingHeader("Exposure", ImGuiTreeNodeFlags_DefaultOpen))
    {
        ImGui::PushID("ExposureSection");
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
            changed |= ImGui::DragFloat("Manual Exposure", &settings.exposure, 0.01f, 0.0f, 16.0f);
        }
        ImGui::PopID();
    }

    if (ImGui::CollapsingHeader("Tone && Gamma", ImGuiTreeNodeFlags_DefaultOpen))
    {
        changed |= ImGui::Checkbox("Enable Tone Mapping", &settings.enableToneMapping);
        changed |= ImGui::Checkbox("Enable Gamma Correction", &settings.enableGammaCorrection);
        changed |= ImGui::DragFloat("Gamma", &settings.gamma, 0.01f, 0.5f, 4.0f);
    }

    if (ImGui::CollapsingHeader("Color Grading", ImGuiTreeNodeFlags_DefaultOpen))
    {
        changed |= ImGui::Checkbox("Enable Color Grading", &settings.enableColorGrading);
        changed |= ImGui::DragFloat("Saturation", &settings.saturation, 0.01f, 0.0f, 2.0f);
    }

    ImGui::TextDisabled("These settings are scene-persistent and runtime-readable.");

    ImGui::End();
    return changed;
}

bool PostProcessSettingsPanel::Draw(ECS::Registry& registry, bool* pOpen)
{
    return Draw(registry, nullptr, pOpen);
}

} // namespace Genesis::Editor
