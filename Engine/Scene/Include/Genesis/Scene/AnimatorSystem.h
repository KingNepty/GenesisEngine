#pragma once

/// @file AnimatorSystem.h
/// @brief ECS system that evaluates animator state machines and blend trees.

#include <Genesis/Core/Types.h>
#include <Genesis/ECS/System.h>

namespace Genesis::Scene
{

class AnimatorSystem final : public ECS::System
{
public:
    AnimatorSystem();

    void Initialize() override;
    void Shutdown() override;
    void Update(f32 deltaTime, ECS::Registry& registry, ECS::CommandBuffer& commandBuffer) override;
};

} // namespace Genesis::Scene
