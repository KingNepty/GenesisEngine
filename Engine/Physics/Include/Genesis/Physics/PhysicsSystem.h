#pragma once

/// @file PhysicsSystem.h
/// @brief Minimum-viable gameplay physics system (broadphase + narrowphase + resolution).

#include <Genesis/ECS/System.h>
#include <Genesis/Physics/PhysicsBroadphase.h>
#include <Genesis/Physics/PhysicsNarrowphase.h>

#include <unordered_set>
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
    void UpdateSleepStates(f32 deltaTime, ECS::Registry& registry);

    UniformGridBroadphase m_broadphase{};
    std::vector<ContactManifold> m_contacts{};
    std::unordered_set<ECS::Entity, ECS::EntityHash> m_contactedDynamicBodies{};
    std::unordered_set<ECS::Entity, ECS::EntityHash> m_supportedDynamicBodies{};
};

void RestorePhysicsBodySimulationTransforms(ECS::Registry& registry);
void AdvancePhysicsBodyInterpolationHistory(ECS::Registry& registry);
void ApplyPhysicsBodyPresentation(ECS::Registry& registry, f32 alpha, f32 fixedDt);
u64 GetPhysicsFrameCounter();

} // namespace Genesis::Physics
