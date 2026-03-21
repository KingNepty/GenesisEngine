#pragma once

/// @file PostProcessSettingsComponent.h
/// @brief Scene-level post process settings stored in ECS.

#include <Genesis/Core/Math/Vec3.h>

namespace Genesis::Scene
{

enum class AntiAliasingMode : int
{
    None = 0,
    FXAA = 1,
    TAA = 2,
    SMAA = 3,
    MSAA = 4,
    MSAA2x = 4,
    MSAA4x = 7,
    MSAA8x = 8,
};

/// @brief Scene-level post process settings.
struct PostProcessSettingsComponent
{
    AntiAliasingMode antiAliasingMode = AntiAliasingMode::None;
    f32 fxaaEdgeThreshold = 0.10f;
    f32 fxaaSubpixelBlend = 0.55f;
    f32 taaBaseBlend = 0.16f;
    f32 taaMotionBlend = 0.55f;
    f32 taaDepthRejection = 0.002f;
    f32 taaSharpness = 0.22f;
    f32 smaaEdgeThreshold = 0.08f;
    f32 smaaMaxSearchSteps = 24.0f;
    f32 smaaCornerRounding = 12.0f;

    bool enableSSAO = false;
    f32  ssaoRadius = 0.5f;
    f32  ssaoBias = 0.025f;
    f32  ssaoIntensity = 1.0f;

    bool enableFog = false;
    Vec3 fogColor = Vec3(0.5f, 0.6f, 0.7f);
    f32  fogDensity = 0.02f;

    bool enableExposure = false;
    bool autoExposure = false; // false = manual, true = auto.
    f32  exposure = 1.0f;

    bool enableToneMapping = false;

    bool enableBloom = false;
    f32  bloomThreshold = 1.0f;
    f32  bloomIntensity = 0.8f;

    bool enableGammaCorrection = false;
    f32  gamma = 2.2f;

    bool enableColorGrading = false;
    f32  saturation = 1.0f;
};

} // namespace Genesis::Scene
