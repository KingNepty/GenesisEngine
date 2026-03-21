#pragma once

/// @file AnimationSystem.h
/// @brief ECS system that evaluates skeletal animation clips into bone matrices.

#include <Genesis/Core/Types.h>
#include <Genesis/ECS/System.h>

namespace Genesis::Scene
{

class AnimationSystem final : public ECS::System
{
public:
    AnimationSystem();

    void Initialize() override;
    void Shutdown() override;
    void Update(f32 deltaTime, ECS::Registry& registry, ECS::CommandBuffer& commandBuffer) override;
};

} // namespace Genesis::Scene
