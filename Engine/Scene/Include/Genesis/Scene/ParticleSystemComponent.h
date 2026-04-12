#pragma once

/// @file ParticleSystemComponent.h
/// @brief Authoring-time particle system component used by editor/runtime scene data.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/Vec3.h>
#include <Genesis/Core/Math/Vec4.h>

namespace Genesis::Scene
{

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

    u32 randomSeed = 1337u;
};

} // namespace Genesis::Scene
