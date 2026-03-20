#pragma once

/// @file GameplaySystem.h
/// @brief Gameplay-system interface layered above ECS scheduler execution.

#include <Genesis/Core/Types.h>

namespace Genesis::Gameplay
{

class GameplayWorld;

class GameplaySystem
{
public:
    virtual ~GameplaySystem() = default;

    virtual void OnBeginPlay(GameplayWorld& world) { (void)world; }
    virtual void OnEndPlay(GameplayWorld& world) { (void)world; }
    virtual void OnFixedUpdate(GameplayWorld& world, f32 fixedDt)
    {
        (void)world;
        (void)fixedDt;
    }
    virtual void OnUpdate(GameplayWorld& world, f32 dt)
    {
        (void)world;
        (void)dt;
    }
};

} // namespace Genesis::Gameplay
