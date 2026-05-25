#include <Genesis/Physics/PhysicsSystem.h>

#include <Genesis/Core/Log/Log.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/CommandBuffer.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/Gameplay/GameplayComponents.h>
#include <Genesis/Scene/ActiveComponent.h>
#include <Genesis/Scene/TransformSystem.h>
#include <Genesis/Physics/PhysicsComponents.h>
#include <Genesis/Physics/PhysicsQueries.h>

#include <algorithm>
#include <cmath>
#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtx/norm.hpp>

namespace Genesis::Physics
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Physics;
static constexpr f32 kGroundSupportDotThreshold = 0.6f;
static constexpr f32 kSleepLinearThreshold = 0.03f;
static constexpr f32 kSleepAngularThreshold = 0.08f;
static constexpr f32 kSleepDelaySeconds = 0.45f;
static constexpr f32 kPositionalCorrectionPercent = 0.8f;
static constexpr f32 kPositionalCorrectionSlop = 0.01f;
static constexpr f32 kGroundedRelativeSpeedThreshold = 0.1f;
static constexpr f32 kVelocityRestClamp = 0.01f;

static u64 s_physicsFrameCounter = 0;
}

u64 GetPhysicsFrameCounter()
{
    return s_physicsFrameCounter;
}

struct BodyPresentationPose
{
    Vec3 position = Vec3::Zero();
    Quat rotation = Quat::Identity();
};

static void InitializeInterpolationState(const Scene::TransformComponent& tx, PhysicsBodyComponent& body)
{
    body.previousSimPosition = tx.localPosition;
    body.previousSimRotation = tx.localRotation;
    body.currentSimPosition = tx.localPosition;
    body.currentSimRotation = tx.localRotation;
    body.interpolationStateInitialized = true;
    body.presentationApplied = false;
}

static void AssignTransformPose(Scene::TransformComponent& tx, const Vec3& position, const Quat& rotation)
{
    const bool positionChanged = !tx.localPosition.ApproxEqual(position);
    const bool rotationChanged = !tx.localRotation.ApproxEqual(rotation);
    if (!positionChanged && !rotationChanged)
    {
        return;
    }

    tx.localPosition = position;
    tx.localRotation = rotation;
    tx.dirty = true;
}

[[nodiscard]] static Quat IntegrateAngularVelocity(const Quat& rotation,
                                                  const glm::vec3& angularVelocity,
                                                  f32 dt)
{
    if (dt <= 0.0f || glm::length2(angularVelocity) <= kEpsilon)
    {
        return rotation;
    }

    const f32 angularSpeed = glm::length(angularVelocity);
    if (angularSpeed <= kEpsilon)
    {
        return rotation;
    }

    const glm::vec3 axis = angularVelocity / angularSpeed;
    const Quat deltaRotation = Quat::FromAxisAngle(
        Vec3(axis.x, axis.y, axis.z),
        angularSpeed * dt);
    return Quat(deltaRotation * rotation).Normalized();
}

[[nodiscard]] static BodyPresentationPose ComputePresentationPose(const PhysicsBodyComponent& body,
                                                                  f32 alpha,
                                                                  f32 fixedDt)
{
    BodyPresentationPose pose{};
    pose.position = body.currentSimPosition;
    pose.rotation = body.currentSimRotation;

    switch (body.interpolation)
    {
        case BodyInterpolation::Interpolate:
        {
            const f32 clampedAlpha = std::clamp(alpha, 0.0f, 1.0f);
            pose.position = Vec3::Lerp(body.previousSimPosition, body.currentSimPosition, clampedAlpha);
            pose.rotation = Quat::Slerp(body.previousSimRotation, body.currentSimRotation, clampedAlpha);
            break;
        }

        case BodyInterpolation::Extrapolate:
        {
            const f32 clampedAlpha = std::max(alpha, 0.0f);
            const Vec3 linearVelocity(body.velocity.x, body.velocity.y, body.velocity.z);
            pose.position = body.currentSimPosition + linearVelocity * (fixedDt * clampedAlpha);
            pose.rotation = IntegrateAngularVelocity(
                body.currentSimRotation,
                body.angularVelocity,
                fixedDt * clampedAlpha);
            break;
        }

        case BodyInterpolation::None:
        default:
            break;
    }

    return pose;
}

[[nodiscard]] static f32 ComputeAngularSupportRadius(const ColliderComponent& collider)
{
    const f32 maxHalfExtent = std::max(collider.worldHalfExtents.x,
                            std::max(collider.worldHalfExtents.y, collider.worldHalfExtents.z));
    switch (collider.type)
    {
        case ColliderType::Sphere:
            return std::max(collider.worldRadius, 0.05f);
        case ColliderType::Capsule:
            return std::max(collider.worldHeight * 0.5f, collider.worldRadius);
        case ColliderType::Plane:
            return std::max(maxHalfExtent, 0.05f);
        case ColliderType::Mesh:
            return std::max(maxHalfExtent, 0.05f);
        case ColliderType::Box:
        default:
            return std::max(maxHalfExtent, 0.05f);
    }
}

static void ApplyGroundAlignmentTorque(const Scene::TransformComponent& tx,
                                       const ColliderComponent& collider,
                                       const Vec3& supportNormal,
                                       f32 deltaTime,
                                       PhysicsBodyComponent& body)
{
    if (!IsDynamicBody(body) || !body.useGravity)
    {
        return;
    }

    // Only apply on upward support contacts (ground-like collisions).
    if (supportNormal.Dot(Vec3::Up()) < kGroundSupportDotThreshold)
    {
        return;
    }

    const Vec3 localUp = tx.localRotation.GetUp();
    const Vec3 worldUp = Vec3::Up();
    const Vec3 tiltVector = localUp.Cross(worldUp);
    const f32 tiltLenSq = tiltVector.LengthSquared();
    const f32 tiltSin = std::sqrt(tiltLenSq);

    // Deadzone prevents tiny contact-normal jitter from injecting angular drift.
    if (tiltSin < 0.02f)
    {
        const f32 settleFactor = std::clamp(1.0f - 12.0f * deltaTime, 0.0f, 1.0f);
        body.angularVelocity.x *= settleFactor;
        body.angularVelocity.z *= settleFactor;
        return;
    }

    // Approximate gravity-induced toppling acceleration.
    const f32 supportRadius = ComputeAngularSupportRadius(collider);
    Vec3 angularAccel = tiltVector * (9.81f / supportRadius);
    const f32 accelLen = angularAccel.Length();
    if (accelLen > 12.0f)
    {
        angularAccel *= (12.0f / accelLen);
    }

    body.angularVelocity += angularAccel * deltaTime;
}

static void ApplyContactFrictionTorque(PhysicsBodyComponent& body,
                                       const Vec3& supportNormal,
                                       f32 friction,
                                       f32 deltaTime)
{
    if (!IsDynamicBody(body) || body.isSleeping)
    {
        return;
    }

    if (supportNormal.Dot(Vec3::Up()) < kGroundSupportDotThreshold)
    {
        return;
    }

    const Vec3 n = supportNormal.NormalizedSafe();
    const Vec3 linearVel = body.velocity;
    const Vec3 supportLinear = linearVel - n * linearVel.Dot(n);
    const f32 linearFrictionRate = std::max(0.0f, friction * 6.0f);
    const f32 linearFrictionFactor = std::clamp(linearFrictionRate * deltaTime, 0.0f, 1.0f);
    body.velocity -= supportLinear * linearFrictionFactor;

    const Vec3 angularVel = body.angularVelocity;
    const Vec3 spinAroundNormal = n * angularVel.Dot(n);
    const Vec3 rollSpin = angularVel - spinAroundNormal;

    const f32 rollingRate = std::max(0.0f, friction * 9.0f);
    const f32 torsionalRate = std::max(0.0f, friction * 3.0f);
    const f32 rollingFactor = std::clamp(rollingRate * deltaTime, 0.0f, 1.0f);
    const f32 torsionalFactor = std::clamp(torsionalRate * deltaTime, 0.0f, 1.0f);

    body.angularVelocity -= rollSpin * rollingFactor;
    body.angularVelocity -= spinAroundNormal * torsionalFactor;
}

void RestorePhysicsBodySimulationTransforms(ECS::Registry& registry)
{
    ECS::Query<ECS::Write<Scene::TransformComponent>, ECS::Write<PhysicsBodyComponent>> query(registry);
    query.ForEach([](Scene::TransformComponent& tx, PhysicsBodyComponent& body)
    {
        if (!body.interpolationStateInitialized)
        {
            InitializeInterpolationState(tx, body);
            return;
        }

        if (!body.presentationApplied)
        {
            const bool externalTransformEdit = !tx.localPosition.ApproxEqual(body.currentSimPosition)
                || !tx.localRotation.ApproxEqual(body.currentSimRotation);
            if (externalTransformEdit)
            {
                InitializeInterpolationState(tx, body);
            }
            return;
        }

        AssignTransformPose(tx, body.currentSimPosition, body.currentSimRotation);
        body.presentationApplied = false;
    });
}

void AdvancePhysicsBodyInterpolationHistory(ECS::Registry& registry)
{
    ECS::Query<ECS::Write<Scene::TransformComponent>, ECS::Write<PhysicsBodyComponent>> query(registry);
    query.ForEach([](Scene::TransformComponent& tx, PhysicsBodyComponent& body)
    {
        if (!body.interpolationStateInitialized)
        {
            InitializeInterpolationState(tx, body);
            return;
        }

        body.previousSimPosition = body.currentSimPosition;
        body.previousSimRotation = body.currentSimRotation;
        body.currentSimPosition = tx.localPosition;
        body.currentSimRotation = tx.localRotation;
        body.presentationApplied = false;
    });
}

void ApplyPhysicsBodyPresentation(ECS::Registry& registry, f32 alpha, f32 fixedDt)
{
    ECS::Query<ECS::Write<Scene::TransformComponent>, ECS::Write<PhysicsBodyComponent>> query(registry);
    query.ForEach([&](Scene::TransformComponent& tx, PhysicsBodyComponent& body)
    {
        if (!body.interpolationStateInitialized)
        {
            InitializeInterpolationState(tx, body);
        }

        if (body.interpolation == BodyInterpolation::None)
        {
            AssignTransformPose(tx, body.currentSimPosition, body.currentSimRotation);
            body.presentationApplied = false;
            return;
        }

        const BodyPresentationPose pose = ComputePresentationPose(body, alpha, fixedDt);
        AssignTransformPose(tx, pose.position, pose.rotation);
        body.presentationApplied = !pose.position.ApproxEqual(body.currentSimPosition)
            || !pose.rotation.ApproxEqual(body.currentSimRotation);
    });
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
    ClearQueryCaches();
    GEN_LOG_INFO(kLogCategory, "[PhysicsSystem] Shutdown");
}

void PhysicsSystem::Update(
    f32 deltaTime,
    ECS::Registry& registry,
    [[maybe_unused]] ECS::CommandBuffer& commandBuffer)
{
    m_contacts.clear();

    // Cache active-in-hierarchy results so deeply nested entities avoid
    // redundant parent-chain walks across the integration/resolution passes.
    Core::Memory::Allocator* allocator = registry.GetAllocator();
    HashMap<ECS::Entity, bool, ECS::EntityHash> activeCache(allocator);
    auto isActiveInHierarchy = [&](ECS::Entity entity) -> bool
    {
        const bool* cached = activeCache.Find(entity);
        if (cached != nullptr)
        {
            return *cached;
        }
        const bool active = Scene::IsEntityActiveInHierarchy(entity, registry);
        activeCache.Insert(entity, active);
        return active;
    };

    // Integrate only entities that have both a body and a collider.
    ECS::Query<ECS::Write<Scene::TransformComponent>, ECS::Write<PhysicsBodyComponent>, ECS::Read<ColliderComponent>> integrationQuery(registry);
    integrationQuery.ForEachWithEntity(
        [&registry, deltaTime, &isActiveInHierarchy](ECS::Entity entity,
                               Scene::TransformComponent& tx,
                               PhysicsBodyComponent& body,
                               [[maybe_unused]] const ColliderComponent& collider)
    {
        if (!isActiveInHierarchy(entity))
        {
            return;
        }

        UpdateInverseMass(body);
        if (!IsDynamicBody(body))
        {
            if (IsStaticBody(body))
            {
                body.velocity = glm::vec3(0.0f);
                body.angularVelocity = glm::vec3(0.0f);
            }
            return;
        }

        if (body.isSleeping)
        {
            const bool hasWakeVelocity = glm::length2(body.velocity) > (kSleepLinearThreshold * kSleepLinearThreshold)
                                      || glm::length2(body.angularVelocity) > (kSleepAngularThreshold * kSleepAngularThreshold);
            if (!hasWakeVelocity)
            {
                body.velocity = glm::vec3(0.0f);
                body.angularVelocity = glm::vec3(0.0f);
                return;
            }

            body.isSleeping = false;
            body.sleepTimer = 0.0f;
        }

        if (body.useGravity)
        {
            body.velocity.y += -9.81f * deltaTime;
        }

        const f32 linearDampingFactor = glm::clamp(1.0f - body.linearDamping * deltaTime, 0.0f, 1.0f);
        const f32 angularDampingFactor = glm::clamp(1.0f - body.angularDamping * deltaTime, 0.0f, 1.0f);
        body.velocity *= linearDampingFactor;
        body.angularVelocity *= angularDampingFactor;

        tx.localPosition += body.velocity * deltaTime;
        if (glm::length2(body.angularVelocity) > kEpsilon)
        {
            const f32 angularSpeed = glm::length(body.angularVelocity);
            const glm::vec3 axis = body.angularVelocity / angularSpeed;
            const Quat deltaRotation = Quat::FromAxisAngle(axis, angularSpeed * deltaTime);
            tx.localRotation = Quat(deltaRotation * tx.localRotation).Normalized();
        }

        tx.dirty = true;
    });

    // Detect contacts after integration so resolution uses up-to-date positions.
    m_broadphase.Rebuild(registry);
    ++s_physicsFrameCounter;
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

        if (!CanCollide(colA->layers, colB->layers))
        {
            continue;
        }

        ContactManifold manifold{};
        if (ComputeContact(candidate.a, *txA, *colA, candidate.b, *txB, *colB, manifold))
        {
            m_contacts.push_back(manifold);
        }
    }

    ResolveContacts(deltaTime, registry);

    // Anti-jitter: clamp tiny residual velocities after contact resolution.
    ECS::Query<ECS::Write<PhysicsBodyComponent>> restClampQuery(registry);
    restClampQuery.ForEachWithEntity([&registry, &isActiveInHierarchy](ECS::Entity entity, PhysicsBodyComponent& body)
    {
        if (!isActiveInHierarchy(entity))
        {
            return;
        }

        if (!IsDynamicBody(body))
        {
            return;
        }

        if (glm::length(body.velocity) < kVelocityRestClamp)
        {
            body.velocity = glm::vec3(0.0f);
        }
        if (glm::length(body.angularVelocity) < kVelocityRestClamp)
        {
            body.angularVelocity = glm::vec3(0.0f);
        }
    });

    UpdateSleepStates(deltaTime, registry);
}

void PhysicsSystem::ResolveContacts([[maybe_unused]] f32 deltaTime, ECS::Registry& registry)
{
    m_contactedDynamicBodies.clear();
    m_supportedDynamicBodies.clear();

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

        const bool entityAIsCharacter = registry.HasComponent<Gameplay::CharacterControllerComponent>(c.entityA);
        const bool entityBIsCharacter = registry.HasComponent<Gameplay::CharacterControllerComponent>(c.entityB);
        if (entityAIsCharacter || entityBIsCharacter)
        {
            // Character controller movement owns character collision response.
            continue;
        }

        if (bodyA != nullptr)
        {
            UpdateInverseMass(*bodyA);
        }
        if (bodyB != nullptr)
        {
            UpdateInverseMass(*bodyB);
        }

        const f32 invMassA = (bodyA != nullptr && IsDynamicBody(*bodyA)) ? std::max(bodyA->inverseMass, 0.0f) : 0.0f;
        const f32 invMassB = (bodyB != nullptr && IsDynamicBody(*bodyB)) ? std::max(bodyB->inverseMass, 0.0f) : 0.0f;

        if (bodyA != nullptr && invMassA > 0.0f)
        {
            m_contactedDynamicBodies.insert(c.entityA);
            if (Vec3(-c.normal).Dot(Vec3::Up()) >= kGroundSupportDotThreshold)
            {
                m_supportedDynamicBodies.insert(c.entityA);
            }
        }
        if (bodyB != nullptr && invMassB > 0.0f)
        {
            m_contactedDynamicBodies.insert(c.entityB);
            if (c.normal.Dot(Vec3::Up()) >= kGroundSupportDotThreshold)
            {
                m_supportedDynamicBodies.insert(c.entityB);
            }
        }

        const f32 invMassSum = invMassA + invMassB;
        if (invMassSum <= kEpsilon)
        {
            continue;
        }

        // Positional correction.
        const f32 slop = kPositionalCorrectionSlop;
        const f32 percent = kPositionalCorrectionPercent;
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

        // Keep gravity-driven toppling active on support contacts even at near-rest.
        if (bodyA != nullptr && invMassA > 0.0f)
        {
            ApplyGroundAlignmentTorque(*txA, *colA, -c.normal, deltaTime, *bodyA);
            ApplyContactFrictionTorque(*bodyA, -c.normal, std::max(bodyA->friction, 0.0f), deltaTime);
        }
        if (bodyB != nullptr && invMassB > 0.0f)
        {
            ApplyGroundAlignmentTorque(*txB, *colB, c.normal, deltaTime, *bodyB);
            ApplyContactFrictionTorque(*bodyB, c.normal, std::max(bodyB->friction, 0.0f), deltaTime);
        }

        // Velocity projection.
        glm::vec3 velA = (bodyA != nullptr) ? bodyA->velocity : glm::vec3(0.0f);
        glm::vec3 velB = (bodyB != nullptr) ? bodyB->velocity : glm::vec3(0.0f);
        const Vec3 relVel = velB - velA;
        const f32 velAlongNormal = relVel.Dot(c.normal);

        const bool groundedContact = (c.penetration > 0.0f)
            && (std::fabs(velAlongNormal) < kGroundedRelativeSpeedThreshold);
        if (groundedContact)
        {
            if (bodyA != nullptr && invMassA > 0.0f)
            {
                const Vec3 normalA = -c.normal;
                const f32 vnSelfA = Vec3(bodyA->velocity).Dot(normalA);
                if (vnSelfA < 0.0f)
                {
                    bodyA->velocity -= normalA * vnSelfA;
                }
            }
            if (bodyB != nullptr && invMassB > 0.0f)
            {
                const f32 vnSelfB = Vec3(bodyB->velocity).Dot(c.normal);
                if (vnSelfB < 0.0f)
                {
                    bodyB->velocity -= c.normal * vnSelfB;
                }
            }
        }

        if (velAlongNormal > 0.0f)
        {
            continue;
        }

        const f32 e = 0.0f;
        const f32 impulseMag = -(1.0f + e) * velAlongNormal / invMassSum;
        const Vec3 impulse = c.normal * impulseMag;
        const Vec3 combinedLinearImpulse = impulse;

        if (bodyA != nullptr && invMassA > 0.0f)
        {
            bodyA->velocity -= impulse * invMassA;
        }
        if (bodyB != nullptr && invMassB > 0.0f)
        {
            bodyB->velocity += impulse * invMassB;
        }

        // Coulomb-style friction impulse along contact tangent.
        const Vec3 tangentRaw = relVel - c.normal * velAlongNormal;
        const f32 tangentLenSq = tangentRaw.LengthSquared();
        const Vec3 tangent = (tangentLenSq > kEpsilon)
            ? (tangentRaw / std::sqrt(tangentLenSq))
            : Vec3::Zero();
        const f32 jt = (tangentLenSq > kEpsilon)
            ? (-relVel.Dot(tangent) / invMassSum)
            : 0.0f;
        const f32 frictionA = (bodyA != nullptr) ? std::max(bodyA->friction, 0.0f) : 0.0f;
        const f32 frictionB = (bodyB != nullptr) ? std::max(bodyB->friction, 0.0f) : 0.0f;
        const f32 mu = std::sqrt(frictionA * frictionB);
        const f32 frictionMag = std::clamp(jt, -impulseMag * mu, impulseMag * mu);
        const Vec3 frictionImpulse = tangent * frictionMag;
        const Vec3 combinedImpulse = combinedLinearImpulse + frictionImpulse;

        if (bodyA != nullptr && invMassA > 0.0f)
        {
            bodyA->velocity -= frictionImpulse * invMassA;
        }
        if (bodyB != nullptr && invMassB > 0.0f)
        {
            bodyB->velocity += frictionImpulse * invMassB;
        }

        // Approximate contact-point angular impulse from support lever arm.
        if (bodyA != nullptr && invMassA > 0.0f)
        {
            const f32 supportRadiusA = ComputeAngularSupportRadius(*colA);
            const Vec3 leverA = Vec3(-txA->localRotation.GetUp()).NormalizedSafe();
            const Vec3 contactOffsetA = (leverA.LengthSquared() > kEpsilon) ? (leverA * supportRadiusA) : (-c.normal * supportRadiusA);
            const Vec3 impulseOnA = -combinedImpulse;
            ApplyAngularImpulse(*bodyA, contactOffsetA.Cross(impulseOnA));
            bodyA->isSleeping = false;
            bodyA->sleepTimer = 0.0f;
        }
        if (bodyB != nullptr && invMassB > 0.0f)
        {
            const f32 supportRadiusB = ComputeAngularSupportRadius(*colB);
            const Vec3 leverB = Vec3(txB->localRotation.GetUp()).NormalizedSafe();
            const Vec3 contactOffsetB = (leverB.LengthSquared() > kEpsilon) ? (leverB * supportRadiusB) : (c.normal * supportRadiusB);
            const Vec3 impulseOnB = combinedImpulse;
            ApplyAngularImpulse(*bodyB, contactOffsetB.Cross(impulseOnB));
            bodyB->isSleeping = false;
            bodyB->sleepTimer = 0.0f;
        }
    }
}

void PhysicsSystem::UpdateSleepStates(f32 deltaTime, ECS::Registry& registry)
{
    ECS::Query<ECS::Write<PhysicsBodyComponent>> sleepQuery(registry);
    sleepQuery.ForEachWithEntity([&](ECS::Entity entity, PhysicsBodyComponent& body)
    {
        if (!Scene::IsEntityActiveInHierarchy(entity, registry))
        {
            return;
        }

        UpdateInverseMass(body);
        if (!IsDynamicBody(body))
        {
            body.isSleeping = false;
            body.sleepTimer = 0.0f;
            return;
        }

        const f32 linearSpeedSq = glm::length2(body.velocity);
        const f32 angularSpeedSq = glm::length2(body.angularVelocity);
        const bool belowSleepSpeed = linearSpeedSq <= (kSleepLinearThreshold * kSleepLinearThreshold)
                                  && angularSpeedSq <= (kSleepAngularThreshold * kSleepAngularThreshold);
        const bool hasSupport = (m_supportedDynamicBodies.find(entity) != m_supportedDynamicBodies.end());
        const bool hasContact = (m_contactedDynamicBodies.find(entity) != m_contactedDynamicBodies.end());

        if (body.isSleeping)
        {
            const bool shouldWake = !belowSleepSpeed || (!hasSupport && !hasContact);
            if (shouldWake)
            {
                body.isSleeping = false;
                body.sleepTimer = 0.0f;
            }
            else
            {
                body.velocity = glm::vec3(0.0f);
                body.angularVelocity = glm::vec3(0.0f);
            }
            return;
        }

        if (!hasSupport || !belowSleepSpeed)
        {
            body.sleepTimer = 0.0f;
            return;
        }

        body.sleepTimer += deltaTime;
        if (body.sleepTimer >= kSleepDelaySeconds)
        {
            body.isSleeping = true;
            body.velocity = glm::vec3(0.0f);
            body.angularVelocity = glm::vec3(0.0f);
        }
    });
}

} // namespace Genesis::Physics
