#pragma once

/// @file OrbitCameraSystem.h
/// @brief Gameplay-level third-person orbit camera system.

#include <Genesis/Gameplay/GameplaySystem.h>

namespace Genesis::Physics
{

class OrbitCameraSystem final : public Gameplay::GameplaySystem
{
public:
    void OnBeginPlay(Gameplay::GameplayWorld& world) override;
    void OnUpdate(Gameplay::GameplayWorld& world, f32 dt) override;
};

} // namespace Genesis::Physics
