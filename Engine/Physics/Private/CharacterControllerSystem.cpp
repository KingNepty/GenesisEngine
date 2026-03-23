#include <Genesis/Physics/CharacterControllerSystem.h>

#include <Genesis/Gameplay/GameplayWorld.h>
#include <Genesis/Gameplay/InputActionRuntime.h>
#include <Genesis/Gameplay/GameplayComponents.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/Scene/TransformSystem.h>
#include <Genesis/Physics/PhysicsQueries.h>
#include <Genesis/Physics/PhysicsNarrowphase.h>
#include <Genesis/Physics/PhysicsComponents.h>
#include <Genesis/Core/Math/MathCommon.h>
#include <Genesis/Core/Log/Log.h>

#include <algorithm>
#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace Genesis::Physics
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Physics;
static constexpr f32 kSkinWidth = 0.02f;
static constexpr f32 kGroundProbeDistance = kSkinWidth + 0.1f;
static constexpr f32 kMaxGroundDistance = kSkinWidth + 0.05f;
static constexpr f32 kSlopeThresholdDot = 0.75f;
static constexpr f32 kGroundGraceTime = 0.1f;
static constexpr f32 kMinSweepDistance = 0.0001f;
static constexpr i32 kMaxSweepIterations = 2;
static constexpr f32 kStartOverlapFractionEpsilon = 0.0001f;
static constexpr f32 kTangentialContactDotThreshold = 0.2f;
static constexpr f32 kAirborneDownwardBias = -0.01f;
static constexpr f32 kCharacterPushImpulseScale = 0.08f;
static constexpr f32 kCharacterPushMaxDeltaSpeed = 0.6f;
static constexpr f32 kCharacterPushMinSpeed = 0.15f;
static constexpr i32 kGroundProbeMaxDynamicSkips = 4;

[[nodiscard]] static u64 GroundMemoryKey(ECS::Entity entity)
{
    return (static_cast<u64>(entity.generation) << 32u) | static_cast<u64>(entity.index);
}

[[nodiscard]] static f32 ComputeCapsuleBodyHeight(const PhysicsColliderComponent& collider)
{
    return std::max(collider.height - collider.radius * 2.0f, 0.0f);
}

[[nodiscard]] static f32 ComputeFeetToCenterOffset(const PhysicsColliderComponent& collider)
{
    // Height here is the cylindrical body height, while radius accounts for caps.
    return collider.radius + ComputeCapsuleBodyHeight(collider) * 0.5f;
}

[[nodiscard]] static Vec3 CenterFromFeet(const Vec3& feetPosition, f32 feetToCenter)
{
    return feetPosition + Vec3::Up() * feetToCenter;
}

[[nodiscard]] static Vec3 FeetFromCenter(const Vec3& centerPosition, f32 feetToCenter)
{
    return centerPosition - Vec3::Up() * feetToCenter;
}

[[nodiscard]] static bool SweepForDisplacement(
    ECS::Registry& registry,
    const PhysicsColliderComponent& collider,
    Vec3 capsuleCenter,
    const Vec3& displacement,
    const PhysicsQueryFilter& filter,
    SweepHit& outHit,
    f32& outHitDistance)
{
    const f32 moveDistance = displacement.Length();
    if (moveDistance <= kMinSweepDistance)
    {
        return false;
    }

    const Vec3 direction = displacement / moveDistance;
    const bool hasHit = SweepCapsule(
        registry,
        capsuleCenter,
        std::max(ComputeCapsuleBodyHeight(collider) * 0.5f, 0.0f),
        std::max(collider.radius, 0.01f),
        direction,
        moveDistance,
        filter,
        outHit);

    if (!hasHit)
    {
        return false;
    }

    const f32 clampedFraction = std::clamp(outHit.fraction, 0.0f, 1.0f);
    outHitDistance = moveDistance * clampedFraction;
    return true;
}

[[nodiscard]] static bool IsDynamicRigidBodyEntity(ECS::Registry& registry, ECS::Entity entity)
{
    const PhysicsBodyComponent* body = registry.TryGetComponent<PhysicsBodyComponent>(entity);
    return (body != nullptr) && IsDynamicBody(*body);
}

static void TryPushDynamicBody(ECS::Registry& registry,
                               ECS::Entity hitEntity,
                               const Vec3& hitNormal,
                               const Vec3& characterVelocity)
{
    PhysicsBodyComponent* body = registry.TryGetComponent<PhysicsBodyComponent>(hitEntity);
    if (body == nullptr || !IsDynamicBody(*body))
    {
        return;
    }

    const Vec3 pushDir = Vec3(-hitNormal.x, 0.0f, -hitNormal.z).NormalizedSafe();
    if (pushDir.LengthSquared() <= kEpsilon)
    {
        return;
    }

    const Vec3 planarVelocity = Vec3(characterVelocity.x, 0.0f, characterVelocity.z);
    const f32 speedIntoBody = std::max(0.0f, planarVelocity.Dot(pushDir));
    if (speedIntoBody <= kCharacterPushMinSpeed)
    {
        return;
    }

    const f32 bodyMass = std::max(body->mass, 0.001f);
    const f32 deltaSpeed = std::min(speedIntoBody * kCharacterPushImpulseScale, kCharacterPushMaxDeltaSpeed);
    const f32 pushImpulseMagnitude = deltaSpeed * bodyMass;
    ApplyImpulse(*body, pushDir * pushImpulseMagnitude);
}

} // namespace

void CharacterControllerSystem::OnFixedUpdate(Gameplay::GameplayWorld& world, f32 fixedDt)
{
    ECS::Registry* registry = world.GetRegistry();
    if (registry == nullptr)
    {
        return;
    }

    static f32 s_groundedClock = 0.0f;
    static std::unordered_map<u64, f32> s_lastGroundedTime;
    s_groundedClock += fixedDt;

    const auto* moveForward = world.InputActions().FindAction(StringId("Move.Forward"));
    const auto* moveRight = world.InputActions().FindAction(StringId("Move.Right"));
    const auto* jump = world.InputActions().FindAction(StringId("Jump"));
    f32 inputForward = (moveForward != nullptr) ? moveForward->value : 0.0f;
    f32 inputRight = (moveRight != nullptr) ? moveRight->value : 0.0f;
    const bool jumpPressed = (jump != nullptr) && jump->IsPressed();

    ECS::Query<ECS::Write<Scene::TransformComponent>,
               ECS::Write<Gameplay::CharacterControllerComponent>,
               ECS::Write<PhysicsColliderComponent>> query(*registry);
    query.ForEachWithEntity([&](ECS::Entity entity,
                                Scene::TransformComponent& tx,
                                Gameplay::CharacterControllerComponent& controller,
                                PhysicsColliderComponent& collider)
    {
        std::unordered_set<u64> pushedBodiesThisFrame;

        if (PhysicsBodyComponent* body = registry->TryGetComponent<PhysicsBodyComponent>(entity);
            body != nullptr)
        {
            body->bodyType = BodyType::Kinematic;
            body->useGravity = false;
            body->isSleeping = false;
            body->sleepTimer = 0.0f;
            UpdateInverseMass(*body);
        }

        if (collider.type != ColliderType::Capsule)
        {
            controller.grounded = false;
            return;
        }

        // STEP 0: Read state (feet position + velocity + capsule).
        collider.radius = std::max(collider.radius, 0.01f);
        collider.height = std::max(collider.height, collider.radius * 2.0f + 0.001f);

        const f32 feetToCenter = ComputeFeetToCenterOffset(collider);
        const Vec3 up = Vec3::Up();
        Vec3 position = FeetFromCenter(tx.localPosition, feetToCenter);
        Vec3 center = CenterFromFeet(position, feetToCenter);

        const PhysicsQueryFilter collisionFilter{
            .mask = 0xFFFFFFFFu,
            .includeTriggers = false,
            .excludeEntity = entity,
        };

        // STEP 1: Compute movement input and horizontal velocity.
        Vec3 moveInput(inputRight, 0.0f, -inputForward);
        if (moveInput.LengthSquared() > 1.0f)
        {
            moveInput = moveInput.NormalizedSafe();
        }
        controller.velocity.x = moveInput.x * controller.moveSpeed;
        controller.velocity.z = moveInput.z * controller.moveSpeed;

        // Use previous frame grounding only for jump takeoff intent.
        if (controller.grounded && jumpPressed)
        {
            controller.velocity.y = controller.jumpVelocity;
        }

        // STEP 2: Build desired displacement using current velocity state.
        Vec3 displacement = controller.velocity * fixedDt;

        // STEP 3: Sweep + slide movement.
        // Resolve horizontal and vertical movement separately so tiny downward
        // stabilization sweeps cannot mask horizontal input intent.
        f32 sweepHitDistance = -1.0f;
        Vec3 lastHitNormal = Vec3::Zero();
        auto moveWithSweepSlide = [&](const Vec3& requested, bool updateSweepDistance, bool horizontalPass)
        {
            Vec3 remaining = requested;
            PhysicsQueryFilter moveFilter = collisionFilter;
            const i32 maxIterations = kMaxSweepIterations + kGroundProbeMaxDynamicSkips;
            for (i32 iteration = 0; iteration < maxIterations; ++iteration)
            {
                SweepHit hit{};
                f32 hitDistance = -1.0f;
                const bool hasHit = SweepForDisplacement(
                    *registry,
                    collider,
                    center,
                    remaining,
                    moveFilter,
                    hit,
                    hitDistance);

                if (!hasHit || hit.entity == entity)
                {
                    position = Vec3(position + remaining);
                    center = CenterFromFeet(position, feetToCenter);
                    break;
                }

                if (IsDynamicRigidBodyEntity(*registry, hit.entity)
                    && horizontalPass)
                {
                    const u64 pushedKey = GroundMemoryKey(hit.entity);
                    if (pushedBodiesThisFrame.insert(pushedKey).second)
                    {
                        TryPushDynamicBody(*registry, hit.entity, hit.normal, controller.velocity);
                    }
                }

                // If sweep starts in overlap but requested movement is mostly
                // tangential to the reported contact normal, don't let the
                // fraction-0 hit freeze movement intent.
                if (hit.fraction <= kStartOverlapFractionEpsilon)
                {
                    const Vec3 moveDir = remaining.NormalizedSafe();
                    const f32 contactDot = std::fabs(hit.normal.Dot(moveDir));
                    if (contactDot < kTangentialContactDotThreshold)
                    {
                        position = Vec3(position + remaining);
                        center = CenterFromFeet(position, feetToCenter);
                        break;
                    }
                }

                const f32 hitT = std::clamp(hit.fraction, 0.0f, 1.0f);
                const Vec3 toContact = remaining * hitT;
                position = Vec3(position + toContact);
                center = CenterFromFeet(position, feetToCenter);
                lastHitNormal = hit.normal;

                if (updateSweepDistance)
                {
                    sweepHitDistance = hitDistance;
                }

                const Vec3 unresolved = remaining * (1.0f - hitT);

                // Horizontal pass keeps tangential sliding behavior.
                // Vertical pass is axis-strict so steep normals cannot cancel
                // downward motion and leave the controller suspended.
                if (horizontalPass)
                {
                    remaining = Vec3(unresolved - hit.normal * unresolved.Dot(hit.normal));

                    // Preserve climb component when sliding on valid slope ground,
                    // but block artificial vertical changes on walls.
                    if (hit.normal.Dot(up) <= kSlopeThresholdDot)
                    {
                        remaining.y = 0.0f;
                    }
                }
                else
                {
                    remaining = Vec3(0.0f, unresolved.y, 0.0f);
                }

                if (remaining.Length() <= kMinSweepDistance)
                {
                    break;
                }
            }
        };

        moveWithSweepSlide(Vec3(displacement.x, 0.0f, displacement.z), false, true);
        moveWithSweepSlide(Vec3(0.0f, displacement.y, 0.0f), true, false);

        // STEP 4: Recompute grounded AFTER movement.
        center = CenterFromFeet(position, feetToCenter);

        struct GroundProbeResult
        {
            bool hasHit = false;
            bool hasWalkableHit = false;
            bool validGround = false;
            f32 hitDistance = std::numeric_limits<f32>::max();
            f32 normalDotUp = -1.0f;
            f32 walkableDistance = std::numeric_limits<f32>::max();
            f32 walkableNormalDotUp = -1.0f;
            Vec3 normal = Vec3::Zero();
        };

        auto probeGround = [&](const Vec3& probeCenter) -> GroundProbeResult
        {
            GroundProbeResult out{};
            const Vec3 probeDir(0.0f, -1.0f, 0.0f);

            auto sampleAt = [&](const Vec3& sampleCenter) -> bool
            {
                PhysicsQueryFilter groundFilter = collisionFilter;
                for (i32 skip = 0; skip < kGroundProbeMaxDynamicSkips; ++skip)
                {
                    SweepHit hit{};
                    const bool hasHit = SweepCapsule(
                        *registry,
                        sampleCenter,
                        std::max(ComputeCapsuleBodyHeight(collider) * 0.5f, 0.0f),
                        collider.radius,
                        probeDir,
                        kGroundProbeDistance,
                        groundFilter,
                        hit);

                    if (!hasHit || hit.entity == entity)
                    {
                        return false;
                    }

                    if (IsDynamicRigidBodyEntity(*registry, hit.entity))
                    {
                        groundFilter.excludeEntitySecondary = hit.entity;
                        continue;
                    }

                    const f32 hitDistance = kGroundProbeDistance * std::clamp(hit.fraction, 0.0f, 1.0f);
                    const f32 normalDotUp = hit.normal.Dot(up);

                    if (!out.hasHit || hitDistance < out.hitDistance)
                    {
                        out.hasHit = true;
                        out.hitDistance = hitDistance;
                        out.normal = hit.normal;
                        out.normalDotUp = normalDotUp;
                    }

                    if (normalDotUp >= kSlopeThresholdDot)
                    {
                        out.hasWalkableHit = true;
                        if (hitDistance < out.walkableDistance)
                        {
                            out.walkableDistance = hitDistance;
                            out.walkableNormalDotUp = normalDotUp;
                        }

                        if (hitDistance <= kMaxGroundDistance)
                        {
                            out.validGround = true;
                            out.hitDistance = hitDistance;
                            out.normal = hit.normal;
                            out.normalDotUp = normalDotUp;
                            return true;
                        }
                    }

                    return false;
                }

                return false;
            };

            // Center sample first.
            if (sampleAt(probeCenter))
            {
                return out;
            }

            // If center sample catches wall-normal start overlap, probe a few
            // lateral points to find a valid floor normal under the capsule.
            const f32 lateral = std::max(collider.radius * 0.35f, 0.02f);
            const Vec3 offsets[] = {
                Vec3(lateral, 0.0f, 0.0f),
                Vec3(-lateral, 0.0f, 0.0f),
                Vec3(0.0f, 0.0f, lateral),
                Vec3(0.0f, 0.0f, -lateral),
            };

            for (const Vec3& offset : offsets)
            {
                if (sampleAt(probeCenter + offset))
                {
                    return out;
                }
            }

            return out;
        };

        GroundProbeResult postMoveGround = probeGround(center);
        bool finalGrounded = postMoveGround.validGround;

        const u64 memoryKey = GroundMemoryKey(entity);
        auto itLastGrounded = s_lastGroundedTime.find(memoryKey);
        if (itLastGrounded == s_lastGroundedTime.end())
        {
            itLastGrounded = s_lastGroundedTime.emplace(memoryKey, -1000.0f).first;
        }
        f32& lastGroundedTime = itLastGrounded->second;
        if (finalGrounded)
        {
            lastGroundedTime = s_groundedClock;
        }
        else if (postMoveGround.hasWalkableHit &&
                 postMoveGround.walkableDistance <= (kMaxGroundDistance + kSkinWidth) &&
                 (s_groundedClock - lastGroundedTime) < kGroundGraceTime)
        {
            finalGrounded = true;
        }

        // STEP 5: Apply gravity only from FINAL grounded state.
        if (!finalGrounded)
        {
            controller.velocity.y -= controller.gravity * fixedDt;
            controller.velocity.y = std::min(controller.velocity.y, kAirborneDownwardBias);
        }
        else if (controller.velocity.y < 0.0f)
        {
            controller.velocity.y = 0.0f;
        }

        // STEP 6: Snap to ground after movement.
        if (finalGrounded && postMoveGround.validGround)
        {
            const f32 snapDistance = std::clamp(postMoveGround.hitDistance, 0.0f, kMaxGroundDistance);
            if (snapDistance > kMinSweepDistance)
            {
                position = Vec3(position + Vec3::Down() * snapDistance);
                center = CenterFromFeet(position, feetToCenter);
            }
        }

        tx.localPosition = center;
        tx.dirty = true;
        controller.grounded = finalGrounded;

        const f32 groundDistanceForLog = postMoveGround.validGround
            ? postMoveGround.hitDistance
            : (postMoveGround.hasWalkableHit ? postMoveGround.walkableDistance : -1.0f);
        const f32 groundDotUpForLog = postMoveGround.validGround
            ? postMoveGround.normalDotUp
            : (postMoveGround.hasWalkableHit ? postMoveGround.walkableNormalDotUp : -1.0f);

        if (finalGrounded)
        {
            GEN_LOG_INFO(
                kLogCategory,
                "[CharacterController] grounded=1 groundDist=%.4f groundDotUp=%.4f lastGroundedTime=%.3f sweepHitNormal=(%.3f,%.3f,%.3f) velocityY=%.4f sweepHitDist=%.4f",
                groundDistanceForLog,
                groundDotUpForLog,
                lastGroundedTime,
                lastHitNormal.x,
                lastHitNormal.y,
                lastHitNormal.z,
                controller.velocity.y,
                sweepHitDistance);
        }
    });
}

} // namespace Genesis::Physics
