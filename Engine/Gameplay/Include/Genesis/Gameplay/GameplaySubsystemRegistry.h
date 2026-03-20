#pragma once

/// @file GameplaySubsystemRegistry.h
/// @brief Per-world gameplay subsystem registry.

#include <Genesis/Gameplay/GameplaySystem.h>

#include <vector>

namespace Genesis::Gameplay
{

class GameplayWorld;

class GameplaySubsystemRegistry
{
public:
    void Register(GameplaySystem* system);
    void Unregister(GameplaySystem* system);
    void Clear();

    void OnBeginPlay(GameplayWorld& world);
    void OnEndPlay(GameplayWorld& world);
    void OnFixedUpdate(GameplayWorld& world, f32 fixedDt);
    void OnUpdate(GameplayWorld& world, f32 dt);

private:
    std::vector<GameplaySystem*> m_systems{};
};

} // namespace Genesis::Gameplay
