#pragma once

/// @file MaterialComponent.h
/// @brief Scene material component for entity-level material authoring.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/Vec4.h>
#include <Genesis/Asset/AssetID.h>

namespace Genesis::Scene
{

/// @brief Material shading model.
enum class MaterialType : u32
{
    Lit = 0,
    Unlit = 1,
};

/// @brief Alpha handling mode.
enum class AlphaType : u32
{
    Opaque = 0,
    Masked = 1,
    Transparent = 2,
};

/// @brief Authoring material data stored on scene entities.
struct MaterialComponent
{
    MaterialType materialType = MaterialType::Lit;
    f32          roughness    = 0.5f;
    f32          specular     = 0.5f;
    f32          metallic     = 0.0f;
    AlphaType    alphaType    = AlphaType::Opaque;
    f32          alphaCutoff  = 0.5f;
    Vec4         baseColor    = Vec4::One();
    u32          textureIndex = 0;
    Asset::AssetID albedoTextureAssetId{};
    Asset::AssetID normalTextureAssetId{};
    f32          normalMapIntensity = 1.0f;
};

} // namespace Genesis::Scene
