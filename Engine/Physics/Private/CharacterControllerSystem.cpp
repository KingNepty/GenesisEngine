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

namespace Genesis::Physics
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Physics;
static constexpr f32 kGroundProbeDistance = 0.1f;
static constexpr f32 kGroundSnapDistance = 0.2f;
static constexpr f32 kGroundNormalMinDot = 0.7f;
static constexpr f32 kMinVerticalDisplacement = 0.001f;
static constexpr f32 kMinSweepDistance = 0.0001f;
static constexpr i32 kMaxSweepIterations = 2;
static constexpr f32 kStartOverlapFractionEpsilon = 0.0001f;
static constexpr f32 kTangentialContactDotThreshold = 0.2f;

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

} // namespace

void CharacterControllerSystem::OnFixedUpdate(Gameplay::GameplayWorld& world, f32 fixedDt)
{
    ECS::Registry* registry = world.GetRegistry();
    if (registry == nullptr)
    {
        return;
    }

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

        // STEP 1: Ground probe (detection only, no movement).
        SweepHit groundHit{};
        const bool hasGroundSweep = SweepCapsule(
            *registry,
            center,
            std::max(ComputeCapsuleBodyHeight(collider) * 0.5f, 0.0f),
            collider.radius,
            Vec3::Down(),
            kGroundProbeDistance,
            collisionFilter,
            groundHit);
        const bool grounded = hasGroundSweep
                           && groundHit.entity != entity
                           && groundHit.normal.Dot(up) > kGroundNormalMinDot;

        // STEP 2: Apply gravity.
        if (grounded && jumpPressed)
        {
            controller.velocity.y = controller.jumpVelocity;
        }
        else if (grounded && controller.velocity.y <= 0.0f)
        {
            controller.velocity.y = 0.0f;
        }
        else
        {
            controller.velocity.y -= controller.gravity * fixedDt;
        }

        // STEP 3: Apply horizontal input.
        Vec3 moveInput(inputRight, 0.0f, -inputForward);
        if (moveInput.LengthSquared() > 1.0f)
        {
            moveInput = moveInput.NormalizedSafe();
        }
        controller.velocity.x = moveInput.x * controller.moveSpeed;
        controller.velocity.z = moveInput.z * controller.moveSpeed;

        // STEP 4: Compute displacement.
        Vec3 displacement = controller.velocity * fixedDt;
        if (std::fabs(displacement.y) < kMinVerticalDisplacement)
        {
            displacement.y = -kMinVerticalDisplacement;
        }

        // STEP 5: Sweep + slide.
        // Resolve horizontal and vertical movement separately so tiny downward
        // stabilization sweeps cannot mask horizontal input intent.
        f32 sweepHitDistance = -1.0f;
        auto moveWithSweepSlide = [&](const Vec3& requested, bool updateSweepDistance)
        {
            Vec3 remaining = requested;
            for (i32 iteration = 0; iteration < kMaxSweepIterations; ++iteration)
            {
                SweepHit hit{};
                f32 hitDistance = -1.0f;
                const bool hasHit = SweepForDisplacement(
                    *registry,
                    collider,
                    center,
                    remaining,
                    collisionFilter,
                    hit,
                    hitDistance);

                if (!hasHit || hit.entity == entity)
                {
                    position = Vec3(position + remaining);
                    center = CenterFromFeet(position, feetToCenter);
                    break;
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

                if (updateSweepDistance)
                {
                    sweepHitDistance = hitDistance;
                }

                const Vec3 unresolved = remaining * (1.0f - hitT);
                remaining = Vec3(unresolved - hit.normal * unresolved.Dot(hit.normal));
                if (remaining.Length() <= kMinSweepDistance)
                {
                    break;
                }
            }
        };

        moveWithSweepSlide(Vec3(displacement.x, 0.0f, displacement.z), false);
        moveWithSweepSlide(Vec3(0.0f, displacement.y, 0.0f), true);

        // STEP 6: Recompute center after move.
        center = CenterFromFeet(position, feetToCenter);

        // STEP 7: Snap to ground (only when grounded from step 1).
        if (grounded)
        {
            SweepHit snapHit{};
            const bool hasSnap = SweepCapsule(
                *registry,
                center,
                std::max(ComputeCapsuleBodyHeight(collider) * 0.5f, 0.0f),
                collider.radius,
                Vec3::Down(),
                kGroundSnapDistance,
                collisionFilter,
                snapHit);

            if (hasSnap && snapHit.entity != entity && snapHit.normal.Dot(up) > kGroundNormalMinDot)
            {
                const f32 snapDistance = kGroundSnapDistance * std::clamp(snapHit.fraction, 0.0f, 1.0f);
                position = Vec3(position + Vec3::Down() * snapDistance);
                center = CenterFromFeet(position, feetToCenter);
            }
        }

        tx.localPosition = center;
        tx.dirty = true;
        controller.grounded = grounded;

     //   GEN_LOG_INFO(
     //       kLogCategory,
     //       "[CharacterController] grounded=%d velocityY=%.4f sweepHitDist=%.4f",
     //       grounded ? 1 : 0,
     //       controller.velocity.y,
     //       sweepHitDistance);
    });
}

} // namespace Genesis::Physics
