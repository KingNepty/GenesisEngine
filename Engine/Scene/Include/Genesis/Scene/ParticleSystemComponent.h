#pragma once

/// @file ParticleSystemComponent.h
/// @brief Authoring-time particle system component used by editor/runtime scene data.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/Vec3.h>
#include <Genesis/Core/Math/Vec4.h>
#include <Genesis/Asset/AssetID.h>
#include <Genesis/Scene/MeshComponent.h>

namespace Genesis::Scene
{

enum class ParticleShapeType : u32
{
    Cone = 0,
    Sphere = 1,
    Box = 2,
    Cylinder = 3,
    Hemisphere = 4,
};

enum class ParticleRenderType : u32
{
    Billboard = 0,
    Mesh = 1,
};

/// @brief Minimal particle system authoring data for first-pass editor support.
struct ParticleSystemComponent
{
    bool playing = true;
    bool looping = true;
    bool worldSpace = false;

    u32 maxParticles = 256;
    f32 emissionRate = 32.0f;
    f32 duration = 5.0f;

    f32 lifetimeMin = 0.60f;
    f32 lifetimeMax = 1.20f;

    f32 startSpeed = 2.0f;
    f32 speedRandomness = 0.5f;
    Vec3 gravity = Vec3(0.0f, -1.0f, 0.0f);

    Vec4 startColor = Vec4(1.0f, 1.0f, 1.0f, 1.0f);
    Vec4 endColor = Vec4(1.0f, 1.0f, 1.0f, 0.0f);

    f32 startSize = 0.15f;
    f32 endSize = 0.05f;

    ParticleShapeType shapeType = ParticleShapeType::Cone;

    // Cone shape parameters.
    f32  coneRadius = 0.35f;
    f32  coneLength = 0.9f;
    f32  coneAngleDegrees = 28.0f;
    bool coneEmitFromVolume = true;

    // Sphere shape parameters.
    f32  sphereRadius = 0.5f;
    bool sphereEmitFromVolume = true;

    // Box shape parameters.
    Vec3 boxExtents = Vec3(0.5f, 0.5f, 0.5f);

    // Cylinder shape parameters.
    f32  cylinderRadius = 0.4f;
    f32  cylinderHeight = 1.0f;
    bool cylinderEmitFromVolume = true;

    // Hemisphere shape parameters.
    f32  hemisphereRadius = 0.5f;
    bool hemisphereEmitFromVolume = true;

    ParticleRenderType renderType = ParticleRenderType::Billboard;
    MeshGeometryType   meshGeometryType = MeshGeometryType::Sphere;
    Asset::AssetID     spriteMaterialAssetId{};

    u32 randomSeed = 1337u;
};

} // namespace Genesis::Scene
