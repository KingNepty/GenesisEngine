#include <Genesis/Physics/CharacterControllerSystem.h>

#include <Genesis/Gameplay/GameplayWorld.h>
#include <Genesis/Gameplay/InputActionRuntime.h>
#include <Genesis/Gameplay/GameplayComponents.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/Scene/TransformSystem.h>
#include <Genesis/Physics/PhysicsQueries.h>
#include <Genesis/Core/Math/MathCommon.h>

#include <algorithm>

namespace Genesis::Physics
{

namespace
{
static constexpr f32 kGroundProbeDistance = 0.08f;
static constexpr f32 kSkinWidth = 0.02f;
static constexpr f32 kMinMoveDistance = 0.0001f;
static constexpr i32 kMaxSlideIterations = 3;

[[nodiscard]] static f32 ComputeCapsuleHalfHeight(const Gameplay::CharacterControllerComponent& controller)
{
    const f32 halfBody = controller.height * 0.5f - controller.radius;
    return std::max(halfBody, 0.01f);
}

[[nodiscard]] static Vec3 MoveAndSlide(
    ECS::Registry& registry,
    ECS::Entity self,
    const Gameplay::CharacterControllerComponent& controller,
    Vec3 start,
    Vec3 displacement,
    const PhysicsQueryFilter& filter)
{
    const f32 capsuleHalfHeight = ComputeCapsuleHalfHeight(controller);
    const f32 capsuleRadius = std::max(controller.radius, 0.01f);

    Vec3 position = start;
    Vec3 remaining = displacement;

    for (i32 iteration = 0; iteration < kMaxSlideIterations; ++iteration)
    {
        const f32 moveLength = remaining.Length();
        if (moveLength <= kMinMoveDistance)
        {
            break;
        }

        const Vec3 moveDir = remaining / moveLength;

        SweepHit hit{};
        if (!SweepCapsule(
                registry,
                position,
                capsuleHalfHeight,
                capsuleRadius,
                moveDir,
                moveLength + kSkinWidth,
                filter,
                hit)
            || hit.entity == self)
        {
            position = Vec3(position + remaining);
            break;
        }

        const f32 traveled = std::max(moveLength * hit.fraction - kSkinWidth, 0.0f);
        position = Vec3(position + moveDir * traveled);

        const Vec3 consumed = moveDir * traveled;
        const Vec3 leftover = Vec3(remaining - consumed);
        remaining = Vec3(leftover - hit.normal * leftover.Dot(hit.normal));
    }

    return position;
}

[[nodiscard]] static bool IsGrounded(
    ECS::Registry& registry,
    ECS::Entity self,
    const Gameplay::CharacterControllerComponent& controller,
    Vec3 position,
    const PhysicsQueryFilter& filter)
{
    SweepHit hit{};
    const bool hasGround = SweepCapsule(
        registry,
        position,
        ComputeCapsuleHalfHeight(controller),
        std::max(controller.radius, 0.01f),
        Vec3::Down(),
        kGroundProbeDistance,
        filter,
        hit);

    return hasGround && hit.entity != self;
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

    const f32 inputForward = (moveForward != nullptr) ? moveForward->value : 0.0f;
    const f32 inputRight = (moveRight != nullptr) ? moveRight->value : 0.0f;
    const bool jumpPressed = (jump != nullptr) ? jump->IsPressed() : false;

    const PhysicsQueryFilter collisionFilter{.mask = 0xFFFFFFFFu, .includeTriggers = false};

    ECS::Query<ECS::Write<Scene::TransformComponent>, ECS::Write<Gameplay::CharacterControllerComponent>> query(*registry);
    query.ForEachWithEntity([&](ECS::Entity entity,
                                Scene::TransformComponent& tx,
                                Gameplay::CharacterControllerComponent& controller)
    {
        Vec3 moveInput(inputRight, 0.0f, -inputForward);
        if (moveInput.LengthSquared() > 1.0f)
        {
            moveInput = moveInput.NormalizedSafe();
        }

        controller.velocity.x = moveInput.x * controller.moveSpeed;
        controller.velocity.z = moveInput.z * controller.moveSpeed;

        if (controller.grounded && jumpPressed)
        {
            controller.velocity.y = controller.jumpVelocity;
            controller.grounded = false;
        }

        controller.velocity.y -= controller.gravity * fixedDt;

        const Vec3 desiredDisplacement = controller.velocity * fixedDt;
        const Vec3 startPosition = tx.localPosition;
        const Vec3 finalPosition = MoveAndSlide(
            *registry,
            entity,
            controller,
            startPosition,
            desiredDisplacement,
            collisionFilter);

        tx.localPosition = finalPosition;
        tx.dirty = true;

        controller.grounded = IsGrounded(*registry, entity, controller, tx.localPosition, collisionFilter);
        if (controller.grounded && controller.velocity.y < 0.0f)
        {
            controller.velocity.y = 0.0f;
        }
    });
}

} // namespace Genesis::Physics
