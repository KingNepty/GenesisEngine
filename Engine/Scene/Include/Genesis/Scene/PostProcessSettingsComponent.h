#pragma once

/// @file PostProcessSettingsComponent.h
/// @brief Scene-level post process settings stored in ECS.

#include <Genesis/Core/Math/Vec3.h>

namespace Genesis::Scene
{

/// @brief Scene-level post process settings.
struct PostProcessSettingsComponent
{
    bool enableSSAO = false;
    f32  ssaoRadius = 0.5f;
    f32  ssaoBias = 0.025f;
    f32  ssaoIntensity = 1.0f;

    bool enableFog = false;
    Vec3 fogColor = Vec3(0.5f, 0.6f, 0.7f);
    f32  fogDensity = 0.02f;

    // Future post stage controls (plumbed now, implementation staged later).
    bool enableExposure = false;
    f32  exposure = 1.0f;

    bool enableToneMapping = false;

    bool enableGammaCorrection = false;
    f32  gamma = 2.2f;

    bool enableColorGrading = false;
    f32  saturation = 1.0f;
};

} // namespace Genesis::Scene
