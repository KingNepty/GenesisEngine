#pragma once

/// @file CharacterControllerSystem.h
/// @brief Gameplay-level character controller driven by input action map.

#include <Genesis/Gameplay/GameplaySystem.h>

namespace Genesis::Physics
{

class CharacterControllerSystem final : public Gameplay::GameplaySystem
{
public:
    void OnFixedUpdate(Gameplay::GameplayWorld& world, f32 fixedDt) override;
};

void ClearCharacterControllerState();

} // namespace Genesis::Physics
