#pragma once

/// @file RenderSettingsComponent.h
/// @brief Scene-level render settings stored in ECS.

namespace Genesis::Scene
{

/// @brief Scene-level render settings.
struct RenderSettingsComponent
{
    bool enableFrustumCulling = true;
    bool enableOcclusionCulling = false;
};

} // namespace Genesis::Scene
