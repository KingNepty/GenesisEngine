#pragma once

/// @file RenderSettingsComponent.h
/// @brief Scene-level render settings stored in ECS.

#include <Genesis/Core/Math/Vec2.h>

namespace Genesis::Scene
{

/// @brief Scene-level render settings.
struct RenderSettingsComponent
{
    bool enableFrustumCulling = true;
    bool enableOcclusionCulling = false;
    bool enableWind = true;
    bool freezeWindTime = false;
    float windSpeed = 1.0f;
    float windStrength = 1.0f;
    Vec2 windDirection = Vec2(1.0f, 0.0f);
};

} // namespace Genesis::Scene
