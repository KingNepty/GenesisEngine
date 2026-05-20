#pragma once

/// @file MaterialComponent.h
/// @brief Scene material component for entity-level material authoring.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/Vec2.h>
#include <Genesis/Core/Math/Vec3.h>
#include <Genesis/Core/Math/Vec4.h>
#include <Genesis/Asset/AssetID.h>

namespace Genesis::Scene
{

/// @brief Material shading model.
enum class MaterialType : u32
{
    Lit = 0,
    Unlit = 1,
    Translucent = 2,
};

/// @brief Alpha handling mode.
enum class AlphaType : u32
{
    Opaque = 0,
    Masked = 1,
    Transparent = 2,
};

/// @brief UV addressing mode.
enum class UVType : u32
{
    Repeat = 0,
    Wrap = 1,
};

/// @brief Wind displacement weight distribution mode.
enum class WindDistributionType : u32
{
    VertexColor = 0,
    Uniform = 1,
    Gradient = 2,
    Random = 3,
};

/// @brief Authoring material data stored on scene entities.
struct MaterialComponent
{
    MaterialType materialType = MaterialType::Lit;
    f32          roughness    = 0.5f;
    f32          specular     = 0.5f;
    f32          metallic     = 0.0f;
    bool         twoSided     = false;
    AlphaType    alphaType    = AlphaType::Opaque;
    f32          alphaCutoff  = 0.5f;
    Vec4         baseColor    = Vec4::One();
    u32          textureIndex = 0;
    Asset::AssetID albedoTextureAssetId{};
    Asset::AssetID normalTextureAssetId{};
    f32          normalMapIntensity = 1.0f;
    UVType       uvType = UVType::Repeat;
    Vec2         uvTiling = Vec2::One();
    Vec2         uvOffset = Vec2::Zero();
    Vec2         uvScrollSpeed = Vec2::Zero();
    f32          uvRotationSpeed = 0.0f;
    Vec3         emissiveColor = Vec3::Zero();
    f32          emissiveIntensity = 1.0f;
    Asset::AssetID emissiveTextureAssetId{};
    bool         windEnabled = false;
    WindDistributionType windDistributionType = WindDistributionType::VertexColor;
    f32          windAmplitude = 0.04f;
    f32          windFrequency = 1.0f;
    f32          windStiffness = 0.35f;
    f32          windGustStrength = 0.20f;

    bool         foliageGradientEnabled = false;
    Vec3         foliageRootColor = Vec3(0.20f, 0.25f, 0.05f);
    Vec3         foliageTipColor = Vec3(0.55f, 0.65f, 0.12f);
    f32          foliageGradientStrength = 1.0f;
    f32          foliageAlbedoInfluence = 1.0f;
};

} // namespace Genesis::Scene
