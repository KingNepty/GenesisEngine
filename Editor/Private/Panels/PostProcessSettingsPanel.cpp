/// @file PostProcessSettingsPanel.cpp
/// @brief Implementation of scene-level post process settings panel.

#include <Genesis/Editor/Panels/PostProcessSettingsPanel.h>
#include <Genesis/Editor/ImGuiPanelHelpers.h>

#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/Scene/PostProcessSettingsComponent.h>

#include <imgui.h>

namespace Genesis::Editor
{

namespace
{

struct AaModeOption
{
    const char* label;
    Scene::AntiAliasingMode mode;
};

void ApplyFxaaPreset(Scene::PostProcessSettingsComponent& settings, int presetIndex)
{
    switch (presetIndex)
    {
    case 0: // Crisp
        settings.fxaaEdgeThreshold = 0.13f;
        settings.fxaaSubpixelBlend = 0.40f;
        break;
    case 1: // Balanced
        settings.fxaaEdgeThreshold = 0.10f;
        settings.fxaaSubpixelBlend = 0.55f;
        break;
    case 2: // Soft
        settings.fxaaEdgeThreshold = 0.07f;
        settings.fxaaSubpixelBlend = 0.70f;
        break;
    default:
        break;
    }
}

void ApplyTaaPreset(Scene::PostProcessSettingsComponent& settings, int presetIndex)
{
    switch (presetIndex)
    {
    case 0: // Crisp
        settings.taaBaseBlend = 0.20f;
        settings.taaMotionBlend = 0.70f;
        settings.taaDepthRejection = 0.0012f;
        settings.taaSharpness = 0.30f;
        break;
    case 1: // Balanced
        settings.taaBaseBlend = 0.16f;
        settings.taaMotionBlend = 0.55f;
        settings.taaDepthRejection = 0.0020f;
        settings.taaSharpness = 0.22f;
        break;
    case 2: // Soft
        settings.taaBaseBlend = 0.12f;
        settings.taaMotionBlend = 0.40f;
        settings.taaDepthRejection = 0.0032f;
        settings.taaSharpness = 0.10f;
        break;
    default:
        break;
    }
}

void ApplySmaaPreset(Scene::PostProcessSettingsComponent& settings, int presetIndex)
{
    switch (presetIndex)
    {
    case 0: // Crisp
        settings.smaaEdgeThreshold = 0.10f;
        settings.smaaMaxSearchSteps = 16.0f;
        settings.smaaCornerRounding = 8.0f;
        break;
    case 1: // Balanced
        settings.smaaEdgeThreshold = 0.08f;
        settings.smaaMaxSearchSteps = 24.0f;
        settings.smaaCornerRounding = 12.0f;
        break;
    case 2: // Soft
        settings.smaaEdgeThreshold = 0.06f;
        settings.smaaMaxSearchSteps = 32.0f;
        settings.smaaCornerRounding = 20.0f;
        break;
    default:
        break;
    }
}

bool DrawPresetButtons(const char* idSuffix, Scene::PostProcessSettingsComponent& settings, void (*applyPreset)(Scene::PostProcessSettingsComponent&, int))
{
    bool changed = false;
    ImGui::PushID(idSuffix);
    ImGui::TextDisabled("Presets");
    if (DrawPresetChip("Crisp"))
    {
        applyPreset(settings, 0);
        changed = true;
    }
    ImGui::SameLine();
    if (DrawPresetChip("Balanced"))
    {
        applyPreset(settings, 1);
        changed = true;
    }
    ImGui::SameLine();
    if (DrawPresetChip("Soft"))
    {
        applyPreset(settings, 2);
        changed = true;
    }
    ImGui::PopID();
    return changed;
}

} // namespace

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

    const auto isMsaaMode = [](Scene::AntiAliasingMode mode)
    {
        return mode == Scene::AntiAliasingMode::MSAA
            || mode == Scene::AntiAliasingMode::MSAA2x
            || mode == Scene::AntiAliasingMode::MSAA4x
            || mode == Scene::AntiAliasingMode::MSAA8x;
    };

    if (BeginInspectorSection({"PostProcessAA", "Anti-Aliasing", nullptr, nullptr, true}))
    {
        static const AaModeOption kAaModes[] =
        {
            { "None", Scene::AntiAliasingMode::None },
            { "FXAA", Scene::AntiAliasingMode::FXAA },
            { "TAA", Scene::AntiAliasingMode::TAA },
            { "SMAA", Scene::AntiAliasingMode::SMAA },
            { "MSAA x2", Scene::AntiAliasingMode::MSAA2x },
            { "MSAA x4", Scene::AntiAliasingMode::MSAA4x },
            { "MSAA x8", Scene::AntiAliasingMode::MSAA8x }
        };

        int aaModeIndex = 0;
        for (int i = 0; i < static_cast<int>(IM_ARRAYSIZE(kAaModes)); ++i)
        {
            if (kAaModes[i].mode == settings.antiAliasingMode)
            {
                aaModeIndex = i;
                break;
            }
        }

        auto modeLabelGetter = [](void* data, int idx, const char** outText) -> bool
        {
            const AaModeOption* modes = static_cast<const AaModeOption*>(data);
            *outText = modes[idx].label;
            return true;
        };

        if (BeginPropertyGrid("AntiAliasingGrid"))
        {
            DrawPropertyRowLabel("Mode");
            if (ImGui::Combo("##AAMode", &aaModeIndex, modeLabelGetter, (void*)kAaModes, IM_ARRAYSIZE(kAaModes)))
            {
                settings.antiAliasingMode = kAaModes[aaModeIndex].mode;
                changed = true;
            }
            EndPropertyGrid();
        }

        if (isMsaaMode(settings.antiAliasingMode))
        {
            DrawSectionDescription("MSAA adds memory/bandwidth cost in deferred rendering. Use x2 for the best cost/quality balance in complex scenes.");
        }

        if (settings.antiAliasingMode == Scene::AntiAliasingMode::FXAA)
        {
            changed |= DrawPresetButtons("FXAA", settings, ApplyFxaaPreset);
            if (BeginPropertyGrid("FXAAGrid"))
            {
                changed |= DrawPropertySliderFloat("FXAA Edge Threshold", &settings.fxaaEdgeThreshold, 0.01f, 0.50f, "%.3f");
                changed |= DrawPropertySliderFloat("FXAA Subpixel Blend", &settings.fxaaSubpixelBlend, 0.0f, 1.0f, "%.3f");
                EndPropertyGrid();
            }
            DrawSectionDescription("Lower subpixel blend keeps details crisper and reduces blur.");
        }
        else if (settings.antiAliasingMode == Scene::AntiAliasingMode::SMAA)
        {
            changed |= DrawPresetButtons("SMAA", settings, ApplySmaaPreset);
            if (BeginPropertyGrid("SMAAGrid"))
            {
                changed |= DrawPropertySliderFloat("SMAA Edge Threshold", &settings.smaaEdgeThreshold, 0.01f, 0.50f, "%.3f");
                changed |= DrawPropertyDragFloat("SMAA Max Search Steps", &settings.smaaMaxSearchSteps, 1.0f, 4.0f, 64.0f);
                changed |= DrawPropertyDragFloat("SMAA Corner Rounding", &settings.smaaCornerRounding, 1.0f, 0.0f, 100.0f);
                EndPropertyGrid();
            }
            DrawSectionDescription("Lower corner rounding keeps corners sharper; raise search steps for cleaner edges.");
        }
        else if (settings.antiAliasingMode == Scene::AntiAliasingMode::TAA)
        {
            changed |= DrawPresetButtons("TAA", settings, ApplyTaaPreset);
            if (BeginPropertyGrid("TAAGrid"))
            {
                changed |= DrawPropertySliderFloat("TAA Base Blend", &settings.taaBaseBlend, 0.05f, 0.60f, "%.3f");
                changed |= DrawPropertySliderFloat("TAA Motion Blend", &settings.taaMotionBlend, 0.20f, 0.90f, "%.3f");
                changed |= DrawPropertyDragFloat("TAA Depth Rejection", &settings.taaDepthRejection, 0.0001f, 0.0005f, 0.02f, "%.4f");
                changed |= DrawPropertySliderFloat("TAA Sharpness", &settings.taaSharpness, 0.0f, 0.60f, "%.3f");
                EndPropertyGrid();
            }
            DrawSectionDescription("Higher blend/sharpness keeps edges crisper; lower depth rejection reduces ghosting.");
        }
        else if (isMsaaMode(settings.antiAliasingMode))
        {
            DrawSectionDescription("MSAA is controlled by AA mode: x2/x4/x8.");
        }
        EndInspectorSection();
    }

    const bool ssaoWasEnabled = settings.enableSSAO;
    if (BeginInspectorSection({"PostProcessSSAO", "SSAO", nullptr, nullptr, true, &settings.enableSSAO}))
    {
        changed |= (settings.enableSSAO != ssaoWasEnabled);
        if (BeginPropertyGrid("SSAOGrid"))
        {
            changed |= DrawPropertySliderFloat("SSAO Radius", &settings.ssaoRadius, 0.01f, 5.0f, "%.3f");
            changed |= DrawPropertySliderFloat("SSAO Bias", &settings.ssaoBias, 0.0f, 0.5f, "%.3f");
            changed |= DrawPropertySliderFloat("SSAO Intensity", &settings.ssaoIntensity, 0.0f, 4.0f, "%.3f");
            EndPropertyGrid();
        }
        EndInspectorSection();
    }

    const bool fogWasEnabled = settings.enableFog;
    if (BeginInspectorSection({"PostProcessFog", "Fog", nullptr, nullptr, true, &settings.enableFog}))
    {
        changed |= (settings.enableFog != fogWasEnabled);
        if (BeginPropertyGrid("FogGrid"))
        {
            changed |= DrawPropertyColor3("Fog Color", &settings.fogColor.x);
            changed |= DrawPropertySliderFloat("Fog Density", &settings.fogDensity, 0.0f, 1.0f, "%.3f");
            EndPropertyGrid();
        }
        EndInspectorSection();
    }

    const bool exposureWasEnabled = settings.enableExposure;
    if (BeginInspectorSection({"PostProcessExposure", "Exposure", nullptr, nullptr, true, &settings.enableExposure}))
    {
        changed |= (settings.enableExposure != exposureWasEnabled);
        ImGui::PushID("ExposureSection");
        int exposureMode = settings.autoExposure ? 1 : 0;
        static const char* kExposureModes[] = { "Manual", "Auto" };
        if (BeginPropertyGrid("ExposureGrid"))
        {
            if (DrawPropertyCombo("Exposure Mode", &exposureMode, kExposureModes, IM_ARRAYSIZE(kExposureModes)))
            {
                settings.autoExposure = (exposureMode == 1);
                changed = true;
            }
            if (settings.autoExposure)
            {
                changed |= DrawPropertySliderFloat("Auto Exposure Compensation", &settings.exposure, 0.0f, 4.0f, "%.3f");
            }
            else
            {
                changed |= DrawPropertySliderFloat("Manual Exposure", &settings.exposure, 0.0f, 16.0f, "%.3f");
            }
            EndPropertyGrid();
        }
        ImGui::PopID();
        EndInspectorSection();
    }

    const bool toneMappingWasEnabled = settings.enableToneMapping;
    if (BeginInspectorSection({"PostProcessToneGamma", "Tone & Gamma", nullptr, nullptr, true, &settings.enableToneMapping}))
    {
        changed |= (settings.enableToneMapping != toneMappingWasEnabled);
        if (BeginPropertyGrid("ToneGammaGrid"))
        {
            changed |= DrawPropertyCheckbox("Enable Bloom", &settings.enableBloom);
            changed |= DrawPropertySliderFloat("Bloom Threshold", &settings.bloomThreshold, 0.0f, 8.0f, "%.3f");
            changed |= DrawPropertySliderFloat("Bloom Intensity", &settings.bloomIntensity, 0.0f, 4.0f, "%.3f");
            changed |= DrawPropertyCheckbox("Enable Gamma Correction", &settings.enableGammaCorrection);
            changed |= DrawPropertySliderFloat("Gamma", &settings.gamma, 0.5f, 4.0f, "%.3f");
            EndPropertyGrid();
        }
        EndInspectorSection();
    }

    const bool colorGradingWasEnabled = settings.enableColorGrading;
    if (BeginInspectorSection({"PostProcessColorGrading", "Color Grading", nullptr, nullptr, true, &settings.enableColorGrading}))
    {
        changed |= (settings.enableColorGrading != colorGradingWasEnabled);
        if (BeginPropertyGrid("ColorGradingGrid"))
        {
            changed |= DrawPropertySliderFloat("Saturation", &settings.saturation, 0.0f, 2.0f, "%.3f");
            EndPropertyGrid();
        }
        EndInspectorSection();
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
