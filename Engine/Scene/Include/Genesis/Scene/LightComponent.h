#pragma once

/// @file LightComponent.h
/// @brief Scene light components — directional, point, and spot lights.
/// @details Used by the rendering pipeline for lighting and shadow mapping.
///          Phase 15 adds shadow-casting support and point/spot light types.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/Vec3.h>

namespace Genesis::Scene
{

/// @brief Number of cascaded shadow map splits for directional lights.
static constexpr u32 kMaxShadowCascades = 4;

/// @brief Shadow map resolution per cascade (atlas is 2x this in each dimension).
static constexpr u32 kShadowCascadeResolution = 2048;

/// @brief Total shadow atlas size (2x2 grid of cascade textures).
static constexpr u32 kShadowAtlasSize = kShadowCascadeResolution * 2;

/// @brief Directional light component for scene entities.
struct DirectionalLightComponent
{
    Vec3 direction  = Vec3(0.25f, -1.0f, 0.2f).NormalizedSafe();
    Vec3 color      = Vec3::One();
    f32  intensity  = 1.0f;
    bool castShadows = false;
    f32  shadowBias  = 0.002f;
    f32  shadowNormalBias = 0.02f;
    f32  cascadeSplitLambda = 0.85f;   ///< PSSM split blend (0=uniform, 1=logarithmic).
    f32  shadowDistance = 50.0f;        ///< Max distance from camera for shadow coverage.
    f32  rtShadowMaxDistanceOverride = 0.0f; ///< RT cap override. <=0 uses capability default cap.
    bool dynamicShadowDistanceScaling = false; ///< Enables adaptive RT distance scaling under heavy/stress load.
};

/// @brief Point light component (omnidirectional).
struct PointLightComponent
{
    Vec3 color     = Vec3::One();
    f32  intensity = 1.0f;
    f32  radius    = 10.0f;            ///< Attenuation radius.
    bool castShadows = false;
    f32  shadowBias  = 0.005f;
};

/// @brief Spot light component (cone-shaped).
struct SpotLightComponent
{
    Vec3 direction   = Vec3(0.0f, -1.0f, 0.0f);
    Vec3 color       = Vec3::One();
    f32  intensity   = 1.0f;
    f32  range       = 20.0f;          ///< Attenuation range.
    f32  innerAngle  = 0.3490f;        ///< Inner cone half-angle in radians (~20 degrees).
    f32  outerAngle  = 0.5236f;        ///< Outer cone half-angle in radians (~30 degrees).
    bool castShadows = false;
    f32  shadowBias  = 0.003f;
};

/// @brief Skylight component (ambient hemisphere-style fill).
struct SkylightComponent
{
    static constexpr u32 kInvalidTextureIndex = 0xFFFFFFFFu;

    enum class SourceType : u32
    {
        CaptureScene = 0,
        SpecifiedCubemap = 1,
    };

    SourceType sourceType = SourceType::CaptureScene;
    bool realTimeRecapture = false;
    u32 captureRevision = 0;
    u32 specifiedCubemapTextureIndices[6] =
    {
        kInvalidTextureIndex,
        kInvalidTextureIndex,
        kInvalidTextureIndex,
        kInvalidTextureIndex,
        kInvalidTextureIndex,
        kInvalidTextureIndex,
    };

    Vec3 color     = Vec3::One();
    f32  intensity = 0.35f;
};

/// @brief Skybox rendering mode.
enum class SkyboxMode : u32
{
    Gradient = 0,
    Cubemap = 1,
};

/// @brief Skybox component controlling visible background rendering.
/// @details Cubemap mode uses six bindless 2D texture indices (+X, -X, +Y, -Y, +Z, -Z).
struct SkyboxComponent
{
    static constexpr u32 kInvalidTextureIndex = 0xFFFFFFFFu;

    SkyboxMode mode = SkyboxMode::Gradient;

    Vec3 gradientTopColor = Vec3(0.17f, 0.36f, 0.82f);
    Vec3 gradientHorizonColor = Vec3(0.68f, 0.78f, 0.93f);
    Vec3 gradientBottomColor = Vec3(0.93f, 0.96f, 0.99f);
    f32  gradientExponent = 1.0f;

    u32 cubemapTextureIndices[6] =
    {
        kInvalidTextureIndex,
        kInvalidTextureIndex,
        kInvalidTextureIndex,
        kInvalidTextureIndex,
        kInvalidTextureIndex,
        kInvalidTextureIndex,
    };
    Vec3 cubemapTint = Vec3::One();
    f32  cubemapExposure = 1.0f;

    // Optional ambient fallback when no explicit SkylightComponent is present.
    Vec3 ambientColor = Vec3(0.70f, 0.78f, 0.90f);
    f32  ambientIntensity = 0.18f;
};

} // namespace Genesis::Scene
