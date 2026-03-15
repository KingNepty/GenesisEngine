#pragma once

/// @file ShadowTypes.h
/// @brief Public shadow system type definitions (Phase 15-RT).
/// @details Shared between the public Renderer API and internal shadow
///          subsystems.  No Vulkan types are referenced here.

#include <Genesis/Core/Types.h>

namespace Genesis::Render
{

/// @brief Active shadow rendering mode (Phase 15-RT).
///
/// RayTraced is the default and only production mode.  CSMDebug exists for
/// development comparison only and is never shipped in production.
enum class ShadowMode : u8
{
    RayTraced = 0,   ///< Default — RT shadows via ray queries (compute).
    CSMDebug  = 1    ///< Debug-only — classic CSM + PCF (not for production).
};

/// @brief RT performance tier — determines shadow quality, NOT technique.
///
/// Both tiers use ray-traced shadows; the tier only controls resolution,
/// ray budget, and denoise quality.
enum class RTPerformanceTier : u8
{
    SoftwareRT  = 0,   ///< RT extensions, no HW cores — reduced quality.
    HardwareRT  = 1    ///< Dedicated RT cores — full quality.
};

} // namespace Genesis::Render
