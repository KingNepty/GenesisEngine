#pragma once

/// @file AbilitySystem.h
/// @brief Lightweight gameplay ability executor (CanActivate/Activate/Tick/End).

#include <Genesis/Gameplay/GameplaySystem.h>

namespace Genesis::Gameplay
{

class AbilitySystem final : public GameplaySystem
{
public:
    void OnFixedUpdate(GameplayWorld& world, f32 fixedDt) override;
};

} // namespace Genesis::Gameplay
