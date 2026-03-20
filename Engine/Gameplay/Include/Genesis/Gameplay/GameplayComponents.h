#pragma once

/// @file GameplayComponents.h
/// @brief Core gameplay-oriented ECS components for initial playable loop work.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/String/StringId.h>
#include <Genesis/Core/Math/Vec3.h>

namespace Genesis::Gameplay
{

struct CharacterControllerComponent
{
    f32 radius = 0.4f;
    f32 height = 1.8f;

    f32 moveSpeed = 5.0f;
    f32 jumpVelocity = 6.5f;
    f32 gravity = 24.0f;

    Vec3 velocity = Vec3::Zero();
    bool grounded = false;
};

struct CameraFollowComponent
{
    f32 followDistance = 4.5f;
    f32 followHeight = 2.0f;
    f32 followSharpness = 10.0f;
};

struct HealthComponent
{
    f32 current = 100.0f;
    f32 max = 100.0f;
};

struct TeamComponent
{
    i32 teamId = 0;
};

struct InteractableComponent
{
    StringId interactionTag{};
    f32 interactionRadius = 2.0f;
    bool enabled = true;
};

struct DamageOnContactComponent
{
    f32 damage = 10.0f;
    bool destroyOnContact = false;
};

struct LifetimeComponent
{
    f32 remainingSeconds = 0.0f;
    bool destroyWhenExpired = true;
};

} // namespace Genesis::Gameplay
