#include <Genesis/Physics/PhysicsSystem.h>

#include <Genesis/Core/Log/Log.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/CommandBuffer.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/Scene/TransformSystem.h>
#include <Genesis/Physics/PhysicsComponents.h>

#include <algorithm>
#include <chrono>

namespace Genesis::Physics
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Physics;
}

PhysicsSystem::PhysicsSystem()
{
    SetName("PhysicsSystem");
    DeclareWrite<Scene::TransformComponent>();
    DeclareRead<ColliderComponent>();
    DeclareWrite<PhysicsBodyComponent>();
}

void PhysicsSystem::Initialize()
{
    GEN_LOG_INFO(kLogCategory, "[PhysicsSystem] Initialized");
}

void PhysicsSystem::Shutdown()
{
    GEN_LOG_INFO(kLogCategory, "[PhysicsSystem] Shutdown");
}

void PhysicsSystem::Update(
    f32 deltaTime,
    ECS::Registry& registry,
    [[maybe_unused]] ECS::CommandBuffer& commandBuffer)
{
    const auto startTime = std::chrono::high_resolution_clock::now();
    m_contacts.clear();

    m_broadphase.Rebuild(registry);
    for (const BroadphaseCandidate& candidate : m_broadphase.Candidates())
    {
        const Scene::TransformComponent* txA = registry.TryGetComponent<Scene::TransformComponent>(candidate.a);
        const Scene::TransformComponent* txB = registry.TryGetComponent<Scene::TransformComponent>(candidate.b);
        PhysicsColliderComponent* colA = registry.TryGetComponent<PhysicsColliderComponent>(candidate.a);
        PhysicsColliderComponent* colB = registry.TryGetComponent<PhysicsColliderComponent>(candidate.b);
        if (txA == nullptr || txB == nullptr || colA == nullptr || colB == nullptr)
        {
            continue;
        }

        SyncColliderWorldData(*txA, *colA);
        SyncColliderWorldData(*txB, *colB);

        ContactManifold manifold{};
        if (ComputeContact(candidate.a, *txA, *colA, candidate.b, *txB, *colB, manifold))
        {
            m_contacts.push_back(manifold);
        }
    }

    // Integrate non-kinematic bodies.
    ECS::Query<ECS::Write<Scene::TransformComponent>, ECS::Write<PhysicsBodyComponent>> integrationQuery(registry);
    integrationQuery.ForEach([deltaTime](Scene::TransformComponent& tx, PhysicsBodyComponent& body)
    {
        if (body.kinematic)
        {
            return;
        }

        if (body.useGravity)
        {
            body.linearVelocity.y += -9.81f * deltaTime;
        }

        tx.localPosition += body.linearVelocity * deltaTime;
        tx.dirty = true;
    });

    ResolveContacts(deltaTime, registry);

    static u32 s_physicsFrames = 0;
    static f64 s_physicsMs = 0.0;
    ++s_physicsFrames;
    s_physicsMs += std::chrono::duration<f64, std::milli>(std::chrono::high_resolution_clock::now() - startTime).count();
    if (s_physicsFrames >= 120u)
    {
        GEN_LOG_INFO(kLogCategory,
                     "[PhysicsSystem] avg=%.3f ms, contacts=%zu",
                     s_physicsMs / static_cast<f64>(s_physicsFrames),
                     m_contacts.size());
        s_physicsFrames = 0;
        s_physicsMs = 0.0;
    }
}

void PhysicsSystem::ResolveContacts([[maybe_unused]] f32 deltaTime, ECS::Registry& registry)
{
    for (const ContactManifold& c : m_contacts)
    {
        Scene::TransformComponent* txA = registry.TryGetComponent<Scene::TransformComponent>(c.entityA);
        Scene::TransformComponent* txB = registry.TryGetComponent<Scene::TransformComponent>(c.entityB);
        PhysicsBodyComponent* bodyA = registry.TryGetComponent<PhysicsBodyComponent>(c.entityA);
        PhysicsBodyComponent* bodyB = registry.TryGetComponent<PhysicsBodyComponent>(c.entityB);

        const ColliderComponent* colA = registry.TryGetComponent<ColliderComponent>(c.entityA);
        const ColliderComponent* colB = registry.TryGetComponent<ColliderComponent>(c.entityB);
        if (txA == nullptr || txB == nullptr || colA == nullptr || colB == nullptr)
        {
            continue;
        }

        if (c.trigger)
        {
            continue;
        }

        const f32 invMassA = (bodyA != nullptr && !bodyA->kinematic) ? std::max(bodyA->inverseMass, 0.0f) : 0.0f;
        const f32 invMassB = (bodyB != nullptr && !bodyB->kinematic) ? std::max(bodyB->inverseMass, 0.0f) : 0.0f;
        const f32 invMassSum = invMassA + invMassB;
        if (invMassSum <= kEpsilon)
        {
            continue;
        }

        // Positional correction.
        const f32 slop = 0.001f;
        const f32 percent = 0.8f;
        const f32 correctionMag = std::max(c.penetration - slop, 0.0f) * percent / invMassSum;
        const Vec3 correction = c.normal * correctionMag;

        if (invMassA > 0.0f)
        {
            txA->localPosition -= correction * invMassA;
            txA->dirty = true;
        }
        if (invMassB > 0.0f)
        {
            txB->localPosition += correction * invMassB;
            txB->dirty = true;
        }

        // Velocity projection.
        Vec3 velA = (bodyA != nullptr) ? bodyA->linearVelocity : Vec3::Zero();
        Vec3 velB = (bodyB != nullptr) ? bodyB->linearVelocity : Vec3::Zero();
        const Vec3 relVel = velB - velA;
        const f32 velAlongNormal = relVel.Dot(c.normal);
        if (velAlongNormal > 0.0f)
        {
            continue;
        }

        const f32 restitutionA = (bodyA != nullptr) ? bodyA->restitution : 0.0f;
        const f32 restitutionB = (bodyB != nullptr) ? bodyB->restitution : 0.0f;
        const f32 e = std::min(restitutionA, restitutionB);
        const f32 impulseMag = -(1.0f + e) * velAlongNormal / invMassSum;
        const Vec3 impulse = c.normal * impulseMag;

        if (bodyA != nullptr && invMassA > 0.0f)
        {
            bodyA->linearVelocity -= impulse * invMassA;
        }
        if (bodyB != nullptr && invMassB > 0.0f)
        {
            bodyB->linearVelocity += impulse * invMassB;
        }
    }
}

} // namespace Genesis::Physics
