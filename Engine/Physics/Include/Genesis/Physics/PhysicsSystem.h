#pragma once

/// @file PhysicsSystem.h
/// @brief Minimum-viable gameplay physics system (broadphase + narrowphase + resolution).

#include <Genesis/ECS/System.h>
#include <Genesis/Physics/PhysicsBroadphase.h>
#include <Genesis/Physics/PhysicsNarrowphase.h>

#include <vector>

namespace Genesis::Physics
{

class PhysicsSystem final : public ECS::System
{
public:
    PhysicsSystem();

    void Initialize() override;
    void Shutdown() override;
    void Update(f32 deltaTime, ECS::Registry& registry, ECS::CommandBuffer& commandBuffer) override;

private:
    void ResolveContacts(f32 deltaTime, ECS::Registry& registry);

    UniformGridBroadphase m_broadphase{};
    std::vector<ContactManifold> m_contacts{};
};

} // namespace Genesis::Physics
