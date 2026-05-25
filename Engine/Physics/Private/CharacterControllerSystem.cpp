#include <Genesis/Physics/CharacterControllerSystem.h>

#include <Genesis/Gameplay/GameplayWorld.h>
#include <Genesis/Gameplay/InputActionRuntime.h>
#include <Genesis/Gameplay/GameplayComponents.h>
#include <Genesis/Platform/Input.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/Scene/CameraComponent.h>
#include <Genesis/Scene/TransformSystem.h>
#include <Genesis/Physics/PhysicsQueries.h>
#include <Genesis/Physics/PhysicsBroadphase.h>
#include <Genesis/Physics/PhysicsNarrowphase.h>
#include <Genesis/Physics/PhysicsComponents.h>
#include <Genesis/Physics/PhysicsSystem.h>
#include <Genesis/Core/Math/MathCommon.h>
#include <Genesis/Core/Log/Log.h>

#include <algorithm>
#include <cmath>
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
static constexpr f32 kMinWalkableSlopeDot = 0.5f;
static constexpr f32 kGroundSnapDistance = 0.1f;
static constexpr f32 kGroundGraceTime = 0.1f;
static constexpr f32 kMinSweepDistance = 0.0001f;
static constexpr i32 kMaxSweepIterations = 2;
static constexpr f32 kStartOverlapFractionEpsilon = 0.0001f;
static constexpr f32 kStartOverlapResolvePenetrationEpsilon = 0.0005f;
static constexpr f32 kStartOverlapDepenetrationScale = 1.1f;
static constexpr i32 kOverlapRecoveryIterations = 4;
static constexpr f32 kOverlapRecoverySweepDistance = 0.05f;
static constexpr f32 kTangentialContactDotThreshold = 0.2f;
static constexpr f32 kAirborneDownwardBias = -0.01f;
static constexpr f32 kCharacterPushImpulseScale = 0.08f;
static constexpr f32 kCharacterPushMaxDeltaSpeed = 0.6f;
static constexpr f32 kCharacterPushMinSpeed = 0.15f;
static constexpr i32 kGroundProbeMaxDynamicSkips = 4;
static constexpr f32 kJumpImpulseRampTime = 0.12f;
static constexpr f32 kDefaultPlayCameraLookSensitivity = 0.0005f;
static constexpr f32 kPlayCameraLookSmoothingSharpness = 22.0f;
static constexpr f32 kDefaultPlayCameraPitchLimit = DegToRad(85.0f);
static constexpr f32 kCharacterFacingRotationSharpness = 14.0f;
static constexpr f32 kRotationDebugLogYawThreshold = DegToRad(0.01f);
static constexpr bool kEnableCharacterControllerTraceLogs = false;
static UniformGridBroadphase s_characterQueryBroadphase{};

struct ActivePlayCameraInputBasis
{
    ECS::Entity entity = ECS::Entity::Invalid();
    Vec3 planarForward = Vec3::Forward();
    Vec3 planarRight = Vec3::Right();
    ECS::Entity orbitEntity = ECS::Entity::Invalid();
    bool orbitControlled = false;
};

struct MouseLookState
{
    bool initialized = false;
    f64 lastMouseX = 0.0;
    f64 lastMouseY = 0.0;
    bool localAnglesInitialized = false;
    f32 localYaw = 0.0f;
    f32 localPitch = 0.0f;
    f32 localRoll = 0.0f;
    bool worldYawInitialized = false;
    f32 worldYaw = 0.0f;
    f32 smoothedDeltaX = 0.0f;
    f32 smoothedDeltaY = 0.0f;
};

static std::unordered_map<u64, MouseLookState> s_mouseLookByCamera;
static f32 s_groundedClock = 0.0f;
static std::unordered_map<u64, f32> s_lastGroundedTime;
static std::unordered_map<u64, u64> s_lastGroundHitLogSignature;
static std::unordered_map<u64, f32> s_jumpImpulseRemaining;
#if defined(_DEBUG)
static std::unordered_map<u64, f32> s_lastLoggedCameraYaw;
#endif

struct CharacterCapsuleShape
{
    ECS::Entity entity = ECS::Entity::Invalid();
    Scene::TransformComponent* transform = nullptr;
    PhysicsColliderComponent* collider = nullptr;
};

[[nodiscard]] static u64 CameraMemoryKey(ECS::Entity entity)
{
    return (static_cast<u64>(entity.generation) << 32u) | static_cast<u64>(entity.index);
}

[[nodiscard]] static Mat4x4 EffectiveWorldMatrix(const Scene::TransformComponent& transform)
{
    if (!transform.parent.IsValid())
    {
        return Mat4x4::TRS(transform.localPosition, transform.localRotation, transform.localScale);
    }

    return transform.worldMatrix;
}

[[nodiscard]] static Vec3 BuildPlanarDirectionOrFallback(const Vec3& direction, const Vec3& fallback)
{
    Vec3 planar(direction.x, 0.0f, direction.z);
    if (planar.LengthSquared() <= kEpsilon)
    {
        return fallback;
    }

    return planar.NormalizedSafe();
}

[[nodiscard]] static ECS::Entity FindAttachedOrbitCameraEntity(ECS::Registry& registry, ECS::Entity child)
{
    if (!child.IsValid())
    {
        return ECS::Entity::Invalid();
    }

    ECS::Entity current = child;
    for (i32 depth = 0; depth < 256 && current.IsValid(); ++depth)
    {
        if (registry.TryGetComponent<Gameplay::OrbitCameraComponent>(current) != nullptr)
        {
            return current;
        }

        const Scene::TransformComponent* transform = registry.TryGetComponent<Scene::TransformComponent>(current);
        if (transform == nullptr || !transform->parent.IsValid() || transform->parent == current)
        {
            break;
        }

        current = transform->parent;
    }

    return ECS::Entity::Invalid();
}

[[nodiscard]] static ActivePlayCameraInputBasis ResolveActivePlayCameraInputBasis(ECS::Registry& registry)
{
    ActivePlayCameraInputBasis out{};

    ECS::Query<ECS::Read<Scene::CameraComponent>, ECS::Read<Scene::TransformComponent>> cameraQuery(registry);
    cameraQuery.ForEachWithEntity(
        [&](ECS::Entity entity,
            const Scene::CameraComponent& camera,
            const Scene::TransformComponent& transform)
        {
            if (out.entity.IsValid() || !camera.isActive)
            {
                return;
            }

            out.entity = entity;

            const ECS::Entity orbitEntity = FindAttachedOrbitCameraEntity(registry, entity);
            if (orbitEntity.IsValid())
            {
                if (const Gameplay::OrbitCameraComponent* orbit =
                        registry.TryGetComponent<Gameplay::OrbitCameraComponent>(orbitEntity);
                    orbit != nullptr)
                {
                    const Quat yawRotation = Quat::FromEuler(0.0f, DegToRad(orbit->yaw), 0.0f);
                    out.orbitEntity = orbitEntity;
                    out.orbitControlled = true;
                    out.planarForward = BuildPlanarDirectionOrFallback(yawRotation.GetForward(), Vec3::Forward());
                    out.planarRight = BuildPlanarDirectionOrFallback(yawRotation.GetRight(), Vec3::Right());
                    return;
                }
            }

            out.planarForward = BuildPlanarDirectionOrFallback(
                transform.worldMatrix.TransformDirection(Vec3::Forward()),
                Vec3::Forward());
            out.planarRight = BuildPlanarDirectionOrFallback(
                transform.worldMatrix.TransformDirection(Vec3::Right()),
                Vec3::Right());

            if (std::fabs(out.planarForward.Dot(out.planarRight)) > 0.99f)
            {
                out.planarRight = Cross(out.planarForward, Vec3::Up()).NormalizedSafe();
                if (out.planarRight.LengthSquared() <= kEpsilon)
                {
                    out.planarRight = Vec3::Right();
                }
            }
        });

    return out;
}

[[nodiscard]] static bool IsEntityAttachedTo(ECS::Registry& registry, ECS::Entity child, ECS::Entity ancestor)
{
    if (!child.IsValid() || !ancestor.IsValid())
    {
        return false;
    }

    ECS::Entity current = child;
    for (i32 depth = 0; depth < 256 && current.IsValid(); ++depth)
    {
        if (current == ancestor)
        {
            return true;
        }

        const Scene::TransformComponent* transform = registry.TryGetComponent<Scene::TransformComponent>(current);
        if (transform == nullptr || !transform->parent.IsValid() || transform->parent == current)
        {
            return false;
        }

        current = transform->parent;
    }

    return false;
}

[[nodiscard]] static ECS::Entity FindAttachedCharacterControllerEntity(
    ECS::Registry& registry,
    ECS::Entity child)
{
    if (!child.IsValid())
    {
        return ECS::Entity::Invalid();
    }

    ECS::Entity current = child;
    for (i32 depth = 0; depth < 256 && current.IsValid(); ++depth)
    {
        const Scene::TransformComponent* transform = registry.TryGetComponent<Scene::TransformComponent>(current);
        if (transform == nullptr || !transform->parent.IsValid() || transform->parent == current)
        {
            break;
        }

        current = transform->parent;
        if (registry.TryGetComponent<Gameplay::CharacterControllerComponent>(current) != nullptr)
        {
            return current;
        }
    }

    return ECS::Entity::Invalid();
}

[[nodiscard]] static f32 ComputeYawFromPlanarForward(const Vec3& forward)
{
    const Vec3 planarForward = BuildPlanarDirectionOrFallback(forward, Vec3::Forward());
    return std::atan2(-planarForward.x, -planarForward.z);
}

[[nodiscard]] static Vec3 BuildPlanarForwardFromYaw(f32 yaw)
{
    const Quat yawRotation = Quat::FromEuler(0.0f, yaw, 0.0f);
    return BuildPlanarDirectionOrFallback(yawRotation.GetForward(), Vec3::Forward());
}

[[nodiscard]] static Vec3 BuildPlanarRightFromYaw(f32 yaw)
{
    const Quat yawRotation = Quat::FromEuler(0.0f, yaw, 0.0f);
    return BuildPlanarDirectionOrFallback(yawRotation.GetRight(), Vec3::Right());
}

[[nodiscard]] static f32 NormalizeYawRadians(f32 yaw)
{
    return std::remainder(yaw, kTwoPi);
}

[[nodiscard]] static f32 SmoothYawTowards(f32 currentYaw, f32 targetYaw, f32 sharpness, f32 dt)
{
    const f32 alpha = 1.0f - std::exp(-std::max(sharpness, 0.0f) * std::max(dt, 0.0f));
    const f32 deltaYaw = NormalizeYawRadians(targetYaw - currentYaw);
    return NormalizeYawRadians(currentYaw + deltaYaw * alpha);
}

[[nodiscard]] static f32 ExtractLocalYawRadians(const Quat& rotation)
{
    return ComputeYawFromPlanarForward(rotation.GetForward());
}

[[nodiscard]] static f32 ResolveEntityWorldYawFromLocalChain(ECS::Registry& registry, ECS::Entity entity)
{
    if (!entity.IsValid())
    {
        return 0.0f;
    }

    f32 worldYaw = 0.0f;
    ECS::Entity current = entity;
    for (i32 depth = 0; depth < 256 && current.IsValid(); ++depth)
    {
        const Scene::TransformComponent* transform = registry.TryGetComponent<Scene::TransformComponent>(current);
        if (transform == nullptr)
        {
            break;
        }

        worldYaw = NormalizeYawRadians(worldYaw + ExtractLocalYawRadians(transform->localRotation));
        if (!transform->parent.IsValid() || transform->parent == current)
        {
            break;
        }

        current = transform->parent;
    }

    return worldYaw;
}

[[nodiscard]] static f32 ResolveParentWorldYaw(ECS::Registry& registry, const Scene::TransformComponent& transform)
{
    if (!transform.parent.IsValid())
    {
        return 0.0f;
    }

    return ResolveEntityWorldYawFromLocalChain(registry, transform.parent);
}

static void PreserveCameraWorldYaw(ECS::Registry& registry, ECS::Entity cameraEntity, f32 desiredWorldYaw)
{
    if (!cameraEntity.IsValid())
    {
        return;
    }

    Scene::TransformComponent* cameraTransform = registry.TryGetComponent<Scene::TransformComponent>(cameraEntity);
    if (cameraTransform == nullptr)
    {
        return;
    }

    const u64 cameraKey = CameraMemoryKey(cameraEntity);
    MouseLookState& state = s_mouseLookByCamera[cameraKey];

    if (!state.localAnglesInitialized)
    {
        const Vec3 localForward = cameraTransform->localRotation.GetForward();
        state.localPitch = std::asin(std::clamp(localForward.y, -1.0f, 1.0f));
        state.localYaw = ComputeYawFromPlanarForward(localForward);
        state.localRoll = 0.0f;
        state.localAnglesInitialized = true;
    }

    const f32 parentYaw = ResolveParentWorldYaw(registry, *cameraTransform);
    const f32 localYaw = NormalizeYawRadians(desiredWorldYaw - parentYaw);
    state.localYaw = localYaw;
    cameraTransform->localRotation = Quat::FromEuler(state.localPitch, state.localYaw, state.localRoll);
    cameraTransform->dirty = true;
}

static void EnsureLocalLookAnglesInitialized(MouseLookState& state, const Scene::TransformComponent& cameraTransform)
{
    if (state.localAnglesInitialized)
    {
        return;
    }

    const Vec3 localForward = cameraTransform.localRotation.GetForward();
    state.localPitch = std::asin(std::clamp(localForward.y, -1.0f, 1.0f));
    state.localYaw = ComputeYawFromPlanarForward(localForward);
    state.localRoll = 0.0f;
    state.localAnglesInitialized = true;
}

static void EnsureWorldLookYawInitialized(MouseLookState& state, const Scene::TransformComponent& cameraTransform)
{
    if (state.worldYawInitialized)
    {
        return;
    }

    const Vec3 worldForward = cameraTransform.worldMatrix.TransformDirection(Vec3::Forward());
    state.worldYaw = ComputeYawFromPlanarForward(worldForward);
    state.worldYawInitialized = true;
}

static void ApplyMouseLookToActivePlayCamera(
    ECS::Registry& registry,
    const Platform::Input* input,
    ActivePlayCameraInputBasis& inOutBasis,
    bool allowMouseLook,
    f32 dt)
{
    if (input == nullptr || !inOutBasis.entity.IsValid())
    {
        return;
    }

    Scene::TransformComponent* cameraTransform =
        registry.TryGetComponent<Scene::TransformComponent>(inOutBasis.entity);
    if (cameraTransform == nullptr)
    {
        return;
    }

    const u64 cameraMemoryKey = CameraMemoryKey(inOutBasis.entity);
    MouseLookState& mouseLookState = s_mouseLookByCamera[cameraMemoryKey];

    const f64 mouseX = input->MouseX();
    const f64 mouseY = input->MouseY();
    const f32 rawMouseDeltaX = static_cast<f32>(input->MouseDeltaX());
    const f32 rawMouseDeltaY = static_cast<f32>(input->MouseDeltaY());
    if (!mouseLookState.initialized)
    {
        mouseLookState.initialized = true;
        mouseLookState.lastMouseX = mouseX;
        mouseLookState.lastMouseY = mouseY;
    }

    if (!allowMouseLook)
    {
        mouseLookState.lastMouseX = mouseX;
        mouseLookState.lastMouseY = mouseY;
        mouseLookState.smoothedDeltaX = 0.0f;
        mouseLookState.smoothedDeltaY = 0.0f;

        // Keep camera yaw authoritative even when look capture is disabled so
        // parent character rotation cannot leak back into camera basis.
        EnsureLocalLookAnglesInitialized(mouseLookState, *cameraTransform);
        EnsureWorldLookYawInitialized(mouseLookState, *cameraTransform);

        const f32 parentYaw = ResolveParentWorldYaw(registry, *cameraTransform);
        mouseLookState.localYaw = NormalizeYawRadians(mouseLookState.worldYaw - parentYaw);

        cameraTransform->localRotation = Quat::FromEuler(
            mouseLookState.localPitch,
            mouseLookState.localYaw,
            mouseLookState.localRoll);
        cameraTransform->dirty = true;

        inOutBasis.planarForward = BuildPlanarForwardFromYaw(mouseLookState.worldYaw);
        inOutBasis.planarRight = BuildPlanarRightFromYaw(mouseLookState.worldYaw);
        return;
    }

    f32 mouseDeltaX = static_cast<f32>(mouseX - mouseLookState.lastMouseX);
    f32 mouseDeltaY = static_cast<f32>(mouseY - mouseLookState.lastMouseY);
    mouseLookState.lastMouseX = mouseX;
    mouseLookState.lastMouseY = mouseY;

    // Fixed updates can run multiple substeps per rendered frame while input
    // deltas are sampled once. Gate look integration on per-sample deltas so
    // the same mouse sample is not re-applied across substeps.
    const bool hasMouseSampleMotion = (std::fabs(mouseDeltaX) > kEpsilon)
        || (std::fabs(mouseDeltaY) > kEpsilon);
    if (!hasMouseSampleMotion)
    {
        mouseDeltaX = 0.0f;
        mouseDeltaY = 0.0f;
        mouseLookState.smoothedDeltaX = 0.0f;
        mouseLookState.smoothedDeltaY = 0.0f;
    }
    else
    {
        const f32 smoothingAlpha = 1.0f - std::exp(-kPlayCameraLookSmoothingSharpness * std::max(dt, 0.0f));
        mouseLookState.smoothedDeltaX += (mouseDeltaX - mouseLookState.smoothedDeltaX) * smoothingAlpha;
        mouseLookState.smoothedDeltaY += (mouseDeltaY - mouseLookState.smoothedDeltaY) * smoothingAlpha;
    }

    const ECS::Entity attachedCharacter = FindAttachedCharacterControllerEntity(registry, inOutBasis.entity);
    Gameplay::CharacterControllerComponent* attachedController = nullptr;
    if (attachedCharacter.IsValid())
    {
        attachedController = registry.TryGetComponent<Gameplay::CharacterControllerComponent>(attachedCharacter);
    }

    const f32 lookSensitivity = std::max(
        (attachedController != nullptr) ? attachedController->lookSensitivity : kDefaultPlayCameraLookSensitivity,
        0.0f);
    const f32 pitchLimitRadians = DegToRad(std::clamp(
        (attachedController != nullptr) ? attachedController->lookPitchLimitDegrees : RadToDeg(kDefaultPlayCameraPitchLimit),
        1.0f,
        89.0f));
    const f32 yawDelta = mouseLookState.smoothedDeltaX * lookSensitivity;
    const f32 pitchDelta = -mouseLookState.smoothedDeltaY * lookSensitivity;

    EnsureLocalLookAnglesInitialized(mouseLookState, *cameraTransform);
    EnsureWorldLookYawInitialized(mouseLookState, *cameraTransform);

    mouseLookState.worldYaw = NormalizeYawRadians(mouseLookState.worldYaw + yawDelta);
    mouseLookState.localPitch = std::clamp(
        mouseLookState.localPitch + pitchDelta,
        -pitchLimitRadians,
        pitchLimitRadians);

    const f32 parentYaw = ResolveParentWorldYaw(registry, *cameraTransform);
    mouseLookState.localYaw = NormalizeYawRadians(mouseLookState.worldYaw - parentYaw);

    cameraTransform->localRotation = Quat::FromEuler(
        mouseLookState.localPitch,
        mouseLookState.localYaw,
        mouseLookState.localRoll);
    cameraTransform->dirty = true;

#if defined(_DEBUG)
    const bool hasAppliedLookDelta = (std::fabs(yawDelta) > kEpsilon) || (std::fabs(pitchDelta) > kEpsilon);
    if (kEnableCharacterControllerTraceLogs && (hasMouseSampleMotion || hasAppliedLookDelta))
    {
        GEN_LOG_INFO(
            kLogCategory,
            "[RotationTrace][CameraLook] cam=%u:%u rawDelta=(%.4f,%.4f) absDelta=(%.4f,%.4f) smoothDelta=(%.4f,%.4f) yawDelta=%.6f pitchDelta=%.6f worldYaw=%.6f localYaw=%.6f localPitch=%.6f parentYaw=%.6f",
            inOutBasis.entity.index,
            inOutBasis.entity.generation,
            rawMouseDeltaX,
            rawMouseDeltaY,
            mouseDeltaX,
            mouseDeltaY,
            mouseLookState.smoothedDeltaX,
            mouseLookState.smoothedDeltaY,
            yawDelta,
            pitchDelta,
            mouseLookState.worldYaw,
            mouseLookState.localYaw,
            mouseLookState.localPitch,
            parentYaw);
    }
#endif

    inOutBasis.planarForward = BuildPlanarForwardFromYaw(mouseLookState.worldYaw);
    inOutBasis.planarRight = BuildPlanarRightFromYaw(mouseLookState.worldYaw);
}

[[nodiscard]] static u64 GroundMemoryKey(ECS::Entity entity)
{
    return (static_cast<u64>(entity.generation) << 32u) | static_cast<u64>(entity.index);
}

[[nodiscard]] static f32 ComputeCapsuleBodyHeight(const PhysicsColliderComponent& collider)
{
    return std::max(collider.height - collider.radius * 2.0f, 0.0f);
}

[[nodiscard]] static f32 ComputeCapsuleRadiusScale(const Scene::TransformComponent& transform)
{
    const Mat4x4 world = EffectiveWorldMatrix(transform);
    const f32 scaleX = world.TransformDirection(Vec3::Right()).Length();
    const f32 scaleZ = world.TransformDirection(Vec3::Forward()).Length();
    return std::max(scaleX, scaleZ);
}

[[nodiscard]] static f32 ComputeCapsuleHeightScale(const Scene::TransformComponent& transform)
{
    return EffectiveWorldMatrix(transform).TransformDirection(Vec3::Up()).Length();
}

[[nodiscard]] static f32 ComputeScaledCapsuleRadius(
    const Scene::TransformComponent& transform,
    const PhysicsColliderComponent& collider)
{
    return std::max(collider.radius * ComputeCapsuleRadiusScale(transform), 0.01f);
}

[[nodiscard]] static f32 ComputeScaledCapsuleBodyHeight(
    const Scene::TransformComponent& transform,
    const PhysicsColliderComponent& collider)
{
    return std::max(ComputeCapsuleBodyHeight(collider) * ComputeCapsuleHeightScale(transform), 0.0f);
}

[[nodiscard]] static f32 ComputeFeetToCenterOffset(f32 radius, f32 bodyHeight)
{
    return radius + bodyHeight * 0.5f;
}

[[nodiscard]] static Vec3 CenterFromFeet(const Vec3& feetPosition, f32 feetToCenter)
{
    return feetPosition + Vec3::Up() * feetToCenter;
}

[[nodiscard]] static Vec3 FeetFromCenter(const Vec3& centerPosition, f32 feetToCenter)
{
    return centerPosition - Vec3::Up() * feetToCenter;
}

[[nodiscard]] static Vec3 ComputeCharacterWorldCenter(
    const Scene::TransformComponent& transform,
    const PhysicsColliderComponent& collider)
{
    return EffectiveWorldMatrix(transform).TransformPoint(collider.centerOffset);
}

[[nodiscard]] static Vec3 TransformWorldDirectionToParentLocal(
    ECS::Registry& registry,
    const Scene::TransformComponent& transform,
    const Vec3& worldDirection)
{
    if (!transform.parent.IsValid())
    {
        return worldDirection;
    }

    const Scene::TransformComponent* parentTransform =
        registry.TryGetComponent<Scene::TransformComponent>(transform.parent);
    if (parentTransform == nullptr)
    {
        return worldDirection;
    }

    const Mat4x4 parentInverse = EffectiveWorldMatrix(*parentTransform).Inverse();
    return parentInverse.TransformDirection(worldDirection);
}

[[nodiscard]] static bool IsAttachedToRoot(
    ECS::Registry& registry,
    ECS::Entity child,
    ECS::Entity root)
{
    return child == root || IsEntityAttachedTo(registry, child, root);
}

[[nodiscard]] static CharacterCapsuleShape ResolveCharacterCapsuleShape(
    ECS::Registry& registry,
    ECS::Entity controllerEntity)
{
    CharacterCapsuleShape out{};

    if (Scene::TransformComponent* transform =
            registry.TryGetComponent<Scene::TransformComponent>(controllerEntity);
        transform != nullptr)
    {
        PhysicsColliderComponent* collider = registry.TryGetComponent<PhysicsColliderComponent>(controllerEntity);
        if (collider != nullptr && collider->type == ColliderType::Capsule)
        {
            out.entity = controllerEntity;
            out.transform = transform;
            out.collider = collider;
            return out;
        }
    }

    ECS::Query<ECS::Write<Scene::TransformComponent>, ECS::Write<PhysicsColliderComponent>> query(registry);
    query.ForEachWithEntity(
        [&](ECS::Entity candidate,
            Scene::TransformComponent& transform,
            PhysicsColliderComponent& collider)
        {
            if (out.entity.IsValid() || candidate == controllerEntity || collider.type != ColliderType::Capsule)
            {
                return;
            }

            if (!IsEntityAttachedTo(registry, candidate, controllerEntity))
            {
                return;
            }

            out.entity = candidate;
            out.transform = &transform;
            out.collider = &collider;
        });

    return out;
}

[[nodiscard]] static bool SweepForDisplacement(
    ECS::Registry& registry,
    f32 capsuleBodyHalfHeight,
    f32 capsuleRadius,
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
        capsuleBodyHalfHeight,
        capsuleRadius,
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

[[nodiscard]] static bool IsRigidBodyEntity(ECS::Registry& registry, ECS::Entity entity)
{
    return registry.TryGetComponent<PhysicsBodyComponent>(entity) != nullptr;
}

[[nodiscard]] static bool IsWalkableSurfaceEntity(ECS::Registry& registry, ECS::Entity entity)
{
    return !IsDynamicRigidBodyEntity(registry, entity);
}

[[nodiscard]] static f32 ComputeSlopeDot(const Vec3& normal)
{
    return normal.Dot(Vec3::Up());
}

[[nodiscard]] static f32 ComputeSlopeDotAbs(const Vec3& normal)
{
    return std::fabs(ComputeSlopeDot(normal));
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

    const Vec3 planarVelocity = Vec3(characterVelocity.x, 0.0f, characterVelocity.z);
    // Sweep/contact normals are canonicalized as A->B (character->hit body).
    // Push impulse direction should follow that same outward direction.
    Vec3 pushDir = Vec3(hitNormal.x, 0.0f, hitNormal.z).NormalizedSafe();
    if (pushDir.LengthSquared() <= kEpsilon)
    {
        pushDir = planarVelocity.NormalizedSafe();
    }
    if (pushDir.LengthSquared() <= kEpsilon)
    {
        return;
    }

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

void ClearCharacterControllerState()
{
    s_mouseLookByCamera.clear();
    s_groundedClock = 0.0f;
    s_lastGroundedTime.clear();
    s_lastGroundHitLogSignature.clear();
    s_jumpImpulseRemaining.clear();
#if defined(_DEBUG)
    s_lastLoggedCameraYaw.clear();
#endif
}

void CharacterControllerSystem::OnFixedUpdate(Gameplay::GameplayWorld& world, f32 fixedDt)
{
    ECS::Registry* registry = world.GetRegistry();
    if (registry == nullptr)
    {
        return;
    }

    s_groundedClock += fixedDt;

    const auto* moveForward = world.InputActions().FindAction(StringId("Move.Forward"));
    const auto* moveRight = world.InputActions().FindAction(StringId("Move.Right"));
    const auto* jump = world.InputActions().FindAction(StringId("Jump"));
    const f32 nativeInputForward = (moveForward != nullptr) ? moveForward->value : 0.0f;
    const f32 nativeInputRight = (moveRight != nullptr) ? moveRight->value : 0.0f;
    const bool nativeJumpPressed = (jump != nullptr) && jump->IsPressed();

    ActivePlayCameraInputBasis activePlayCameraInputBasis = ResolveActivePlayCameraInputBasis(*registry);
    if (!activePlayCameraInputBasis.orbitControlled)
    {
        ApplyMouseLookToActivePlayCamera(
            *registry,
            world.GetLastInput(),
            activePlayCameraInputBasis,
            world.IsMouseLookEnabled(),
            fixedDt);
    }

    static u64 s_lastCharacterBroadphaseFrame = 0;
    const u64 physicsFrame = GetPhysicsFrameCounter();
    if (physicsFrame != s_lastCharacterBroadphaseFrame)
    {
        s_characterQueryBroadphase.Rebuild(*registry);
        s_lastCharacterBroadphaseFrame = physicsFrame;
    }
    BeginQueryBroadphaseContext(&s_characterQueryBroadphase);

    ECS::Query<ECS::Write<Scene::TransformComponent>,
               ECS::Write<Gameplay::CharacterControllerComponent>> query(*registry);
    query.ForEachWithEntity([&](ECS::Entity entity,
                                Scene::TransformComponent& tx,
                                Gameplay::CharacterControllerComponent& controller)
    {
        std::unordered_set<u64> pushedBodiesThisFrame;

        PhysicsBodyComponent* body = registry->TryGetComponent<PhysicsBodyComponent>(entity);
        if (body != nullptr)
        {
            body->bodyType = BodyType::Kinematic;
            body->useGravity = false;
            body->isSleeping = false;
            body->sleepTimer = 0.0f;
            UpdateInverseMass(*body);
        }

        CharacterCapsuleShape capsuleShape = ResolveCharacterCapsuleShape(*registry, entity);
        if (!capsuleShape.entity.IsValid()
            || capsuleShape.transform == nullptr
            || capsuleShape.collider == nullptr)
        {
            controller.grounded = false;
            return;
        }

        PhysicsColliderComponent& collider = *capsuleShape.collider;
        Scene::TransformComponent& shapeTx = *capsuleShape.transform;

        // STEP 0: Read state (feet position + velocity + capsule).
        collider.radius = std::max(collider.radius, 0.01f);
        collider.height = std::max(collider.height, collider.radius * 2.0f + 0.001f);

        const f32 capsuleRadius = ComputeScaledCapsuleRadius(shapeTx, collider);
        const f32 capsuleBodyHeight = ComputeScaledCapsuleBodyHeight(shapeTx, collider);
        const f32 capsuleBodyHalfHeight = std::max(capsuleBodyHeight * 0.5f, 0.0f);
        const f32 feetToCenter = ComputeFeetToCenterOffset(capsuleRadius, capsuleBodyHeight);
        const Vec3 initialCenter = ComputeCharacterWorldCenter(shapeTx, collider);
        Vec3 center = initialCenter;
        Vec3 position = FeetFromCenter(center, feetToCenter);

        const PhysicsQueryFilter collisionFilter{
            .mask = 0xFFFFFFFFu,
            .includeTriggers = false,
            .excludeEntity = entity,
            .excludeEntitySecondary = (capsuleShape.entity != entity) ? capsuleShape.entity : ECS::Entity::Invalid(),
        };
        const u64 controllerMemoryKey = GroundMemoryKey(entity);
        f32& jumpImpulseRemaining = s_jumpImpulseRemaining[controllerMemoryKey];

        f32 inputForward = nativeInputForward;
        f32 inputRight = nativeInputRight;
        const bool usingScriptMoveInput = controller.scriptDriven && controller.scriptMoveInputSubmitted;
        if (usingScriptMoveInput)
        {
            inputForward = controller.scriptMoveForward;
            inputRight = controller.scriptMoveRight;
        }

        const bool jumpPressed = nativeJumpPressed || controller.scriptJumpRequested;
        controller.scriptJumpRequested = false;

        // STEP 1: Compute movement input and horizontal velocity.
        Vec3 moveInput(inputRight, 0.0f, -inputForward);
        const bool useCameraRelativeInput = activePlayCameraInputBasis.entity.IsValid()
            && IsEntityAttachedTo(*registry, activePlayCameraInputBasis.entity, entity);
        if (useCameraRelativeInput)
        {
            moveInput = (activePlayCameraInputBasis.planarForward * inputForward)
                + (activePlayCameraInputBasis.planarRight * inputRight);
        }

        const f32 moveInputLengthSq = moveInput.LengthSquared();
        if (moveInputLengthSq > kEpsilon)
        {
            moveInput = moveInput.NormalizedSafe();
        }
        else
        {
            moveInput = Vec3::Zero();
        }

        controller.velocity.x = moveInput.x * controller.moveSpeed;
        controller.velocity.z = moveInput.z * controller.moveSpeed;

        if (moveInput.LengthSquared() > kEpsilon)
        {
            const f32 targetWorldYaw = ComputeYawFromPlanarForward(moveInput);
            const f32 parentYaw = ResolveParentWorldYaw(*registry, tx);
            const f32 currentWorldYaw = NormalizeYawRadians(parentYaw + ExtractLocalYawRadians(tx.localRotation));
            const f32 nextWorldYaw =
                SmoothYawTowards(currentWorldYaw, targetWorldYaw, kCharacterFacingRotationSharpness, fixedDt);
            tx.localRotation = Quat::FromEuler(0.0f, NormalizeYawRadians(nextWorldYaw - parentYaw), 0.0f);
            tx.dirty = true;

            if (activePlayCameraInputBasis.entity.IsValid()
                && !activePlayCameraInputBasis.orbitControlled
                && IsEntityAttachedTo(*registry, activePlayCameraInputBasis.entity, entity))
            {
                const f32 activeCameraWorldYaw = ComputeYawFromPlanarForward(activePlayCameraInputBasis.planarForward);
                PreserveCameraWorldYaw(*registry, activePlayCameraInputBasis.entity, activeCameraWorldYaw);

#if defined(_DEBUG)
                const u64 cameraKey = CameraMemoryKey(activePlayCameraInputBasis.entity);
                const auto prevCamIt = s_lastLoggedCameraYaw.find(cameraKey);
                const f32 prevLoggedCamYaw =
                    (prevCamIt != s_lastLoggedCameraYaw.end()) ? prevCamIt->second : activeCameraWorldYaw;
                const bool logCameraPreserve =
                    std::fabs(NormalizeYawRadians(activeCameraWorldYaw - prevLoggedCamYaw)) >= kRotationDebugLogYawThreshold;
                if (kEnableCharacterControllerTraceLogs && logCameraPreserve)
                {
                    GEN_LOG_INFO(
                        kLogCategory,
                        "[RotationTrace][CameraPreserve] cam=%u:%u srcChar=%u:%u preservedWorldYaw=%.6f",
                        activePlayCameraInputBasis.entity.index,
                        activePlayCameraInputBasis.entity.generation,
                        entity.index,
                        entity.generation,
                        activeCameraWorldYaw);
                    s_lastLoggedCameraYaw[cameraKey] = activeCameraWorldYaw;
                }
#endif
            }
        }

        // Use previous frame grounding only for jump takeoff intent.
        if (controller.grounded && jumpPressed)
        {
            jumpImpulseRemaining = std::max(jumpImpulseRemaining, controller.jumpVelocity);
        }

        if (jumpImpulseRemaining > 0.0f)
        {
            const f32 rampTime = std::max(kJumpImpulseRampTime, 0.001f);
            const f32 jumpAccel = controller.jumpVelocity / rampTime;
            const f32 appliedJump = std::min(jumpImpulseRemaining, jumpAccel * fixedDt);
            controller.velocity.y += appliedJump;
            jumpImpulseRemaining -= appliedJump;
        }

        // STEP 2: Build desired displacement using current velocity state.
        Vec3 displacement = controller.velocity * fixedDt;

        auto recoverStartOverlaps = [&]()
        {
            for (i32 iteration = 0; iteration < kOverlapRecoveryIterations; ++iteration)
            {
                PhysicsQueryFilter recoverFilter = collisionFilter;
                bool resolvedAny = false;

                for (i32 skip = 0; skip < kGroundProbeMaxDynamicSkips; ++skip)
                {
                    SweepHit overlapHit{};
                    const bool hasOverlap = SweepCapsule(
                        *registry,
                        center,
                        capsuleBodyHalfHeight,
                        capsuleRadius,
                        Vec3::Up(),
                        kOverlapRecoverySweepDistance,
                        recoverFilter,
                        overlapHit);

                    if (!hasOverlap || IsAttachedToRoot(*registry, overlapHit.entity, entity))
                    {
                        break;
                    }

                    if (!overlapHit.startOverlap ||
                        overlapHit.penetration <= kStartOverlapResolvePenetrationEpsilon)
                    {
                        break;
                    }

                    const bool walkable = IsWalkableSurfaceEntity(*registry, overlapHit.entity);
                    const bool dynamicRigid = IsDynamicRigidBodyEntity(*registry, overlapHit.entity);
                    const f32 slopeDotAbs = ComputeSlopeDotAbs(overlapHit.normal);

                    // Dynamic rigidbodies are push-only in character movement and
                    // should not anchor idle overlap recovery.
                    if (dynamicRigid)
                    {
                        recoverFilter.excludeEntitySecondary = overlapHit.entity;
                        continue;
                    }

                    const f32 depenetrationDepth =
                        (overlapHit.penetration + kSkinWidth) * kStartOverlapDepenetrationScale;

                    Vec3 depenetrationDelta = Vec3::Zero();
                    if (walkable && slopeDotAbs >= kMinWalkableSlopeDot)
                    {
                        // Keep support recovery axis-vertical on walkable contacts so
                        // overlap correction cannot inject lateral downslope drift.
                        depenetrationDelta = Vec3::Up() * depenetrationDepth;
                    }
                    else
                    {
                        depenetrationDelta = overlapHit.normal * (-depenetrationDepth);
                    }

                    if (depenetrationDelta.LengthSquared() <= kEpsilon)
                    {
                        recoverFilter.excludeEntitySecondary = overlapHit.entity;
                        continue;
                    }

                    position = Vec3(position + depenetrationDelta);
                    center = CenterFromFeet(position, feetToCenter);
                    resolvedAny = true;
                    break;
                }

                if (!resolvedAny)
                {
                    break;
                }
            }
        };

        // Resolve overlap drift even on near-zero movement frames.
        recoverStartOverlaps();

        // STEP 3: Sweep + slide movement.
        // Resolve horizontal and vertical movement separately so tiny downward
        // stabilization sweeps cannot mask horizontal input intent.
        f32 sweepHitDistance = -1.0f;
        Vec3 lastHitNormal = Vec3::Zero();
        bool hasWalkableVerticalContactHint = false;
        f32 walkableVerticalContactDistance = std::numeric_limits<f32>::max();
        Vec3 walkableVerticalContactNormal = Vec3::Up();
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
                    capsuleBodyHalfHeight,
                    capsuleRadius,
                    center,
                    remaining,
                    moveFilter,
                    hit,
                    hitDistance);

                if (!hasHit || IsAttachedToRoot(*registry, hit.entity, entity))
                {
                    position = Vec3(position + remaining);
                    center = CenterFromFeet(position, feetToCenter);
                    break;
                }

                const bool hitDynamic = IsDynamicRigidBodyEntity(*registry, hit.entity);
                const bool hitWalkableSurface = IsWalkableSurfaceEntity(*registry, hit.entity);
                const f32 normalDotUp = ComputeSlopeDot(hit.normal);
                const f32 normalDotUpAbs = std::fabs(normalDotUp);
                if (!horizontalPass && hitWalkableSurface && normalDotUpAbs >= kMinWalkableSlopeDot)
                {
                    hasWalkableVerticalContactHint = true;
                    const f32 clampedHitDistance = std::max(hitDistance, 0.0f);
                    if (clampedHitDistance < walkableVerticalContactDistance)
                    {
                        walkableVerticalContactDistance = clampedHitDistance;
                        walkableVerticalContactNormal = hit.normal;
                    }
                }

                // Recover from meaningful start-overlap before relying on the hit for
                // slide or grounding. The extra skin width keeps the controller from
                // re-entering the same contact on the next sweep.
                if (hit.startOverlap && hit.penetration > kStartOverlapResolvePenetrationEpsilon)
                {
                    const Vec3 depenetrationDelta =
                        hit.normal * (-(hit.penetration + kSkinWidth) * kStartOverlapDepenetrationScale);
                    position = Vec3(position + depenetrationDelta);
                    center = CenterFromFeet(position, feetToCenter);
                    lastHitNormal = hit.normal;
                    if (updateSweepDistance)
                    {
                        sweepHitDistance = 0.0f;
                    }

                    if (hitDynamic)
                    {
                        const u64 pushedKey = GroundMemoryKey(hit.entity);
                        if (pushedBodiesThisFrame.insert(pushedKey).second)
                        {
                            TryPushDynamicBody(*registry, hit.entity, hit.normal, controller.velocity);
                        }
                    }

                    continue;
                }

                if (hitDynamic)
                {
                    const f32 hitT = std::clamp(hit.fraction, 0.0f, 1.0f);
                    const Vec3 toContact = remaining * hitT;
                    position = Vec3(position + toContact);
                    center = CenterFromFeet(position, feetToCenter);
                    lastHitNormal = hit.normal;
                    if (updateSweepDistance)
                    {
                        sweepHitDistance = hitDistance;
                    }

                    const u64 pushedKey = GroundMemoryKey(hit.entity);
                    if (pushedBodiesThisFrame.insert(pushedKey).second)
                    {
                        TryPushDynamicBody(*registry, hit.entity, hit.normal, controller.velocity);
                    }

                    // Dynamic bodies can be pushed, but they must not redirect the
                    // character's movement direction. Stop at contact and let the next
                    // frame continue once the body has moved.
                    break;
                }

                // Only allow fraction-0 tangential bypass on walkable support
                // contacts. Side-wall contacts from static/kinematic rigidbodies
                // must still block/slide instead of being treated like floor support.
                if (hit.fraction <= kStartOverlapFractionEpsilon
                    && hitWalkableSurface
                    && normalDotUpAbs >= kMinWalkableSlopeDot)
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

                    // Preserve climb component only on walkable slopes.
                    if (!hitWalkableSurface || normalDotUpAbs <= kMinWalkableSlopeDot)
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

        // Resolve residual overlap generated during movement before grounding.
        const bool movedThisStep = displacement.LengthSquared() > (kMinSweepDistance * kMinSweepDistance);
        if (movedThisStep || sweepHitDistance >= 0.0f)
        {
            recoverStartOverlaps();
        }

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
                        capsuleBodyHalfHeight,
                        capsuleRadius,
                        probeDir,
                        kGroundProbeDistance,
                        groundFilter,
                        hit);

                    if (!hasHit || IsAttachedToRoot(*registry, hit.entity, entity))
                    {
                        return false;
                    }

                    const bool isWalkableSurface = IsWalkableSurfaceEntity(*registry, hit.entity);
                    const bool isRigidBody = IsRigidBodyEntity(*registry, hit.entity);
                    const f32 slopeDotAbsForLog = ComputeSlopeDotAbs(hit.normal);
                    const u64 groundHitSignature =
                        GroundMemoryKey(hit.entity) ^ (isWalkableSurface ? (1ull << 63u) : 0ull);
                    u64& lastGroundHitSignature = s_lastGroundHitLogSignature[controllerMemoryKey];
                    if (kEnableCharacterControllerTraceLogs && lastGroundHitSignature != groundHitSignature)
                    {
                        GEN_LOG_INFO(
                            kLogCategory,
                            "[CharacterController] ground-hit entity=%u:%u walkable=%d startOverlap=%d fraction=%.4f penetration=%.4f slope=%.4f",
                            hit.entity.index,
                            hit.entity.generation,
                            isWalkableSurface ? 1 : 0,
                            hit.startOverlap ? 1 : 0,
                            hit.fraction,
                            hit.penetration,
                            slopeDotAbsForLog);
                        lastGroundHitSignature = groundHitSignature;
                    }

                    if (!isWalkableSurface)
                    {
                        groundFilter.excludeEntitySecondary = hit.entity;
                        continue;
                    }

                    const f32 hitDistance = kGroundProbeDistance * std::clamp(hit.fraction, 0.0f, 1.0f);
                    const f32 normalDotUp = ComputeSlopeDot(hit.normal);
                    const f32 normalDotUpAbs = std::fabs(normalDotUp);

                    if (!out.hasHit || hitDistance < out.hitDistance)
                    {
                        out.hasHit = true;
                        out.hitDistance = hitDistance;
                        out.normal = hit.normal;
                        out.normalDotUp = normalDotUpAbs;
                    }

                    if (normalDotUpAbs >= kMinWalkableSlopeDot)
                    {
                        out.hasWalkableHit = true;
                        if (hitDistance < out.walkableDistance)
                        {
                            out.walkableDistance = hitDistance;
                            out.walkableNormalDotUp = normalDotUpAbs;
                        }

                        if (hitDistance <= kMaxGroundDistance)
                        {
                            out.validGround = true;
                            out.hitDistance = hitDistance;
                            out.normal = hit.normal;
                            out.normalDotUp = normalDotUpAbs;
                            return true;
                        }
                    }

                    // Static/kinematic rigidbody side contacts can occlude the floor
                    // directly beneath the character. Keep searching past those
                    // non-walkable hits instead of terminating the probe early.
                    if (isRigidBody)
                    {
                        groundFilter.excludeEntitySecondary = hit.entity;
                        continue;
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
            const f32 lateral = std::max(capsuleRadius * 0.35f, 0.02f);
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

        const bool jumpTakeoffActive = controller.velocity.y > 0.0f;

        GroundProbeResult postMoveGround{};
        const bool canUseVerticalGroundHint = !jumpTakeoffActive
            && displacement.y <= 0.0f
            && hasWalkableVerticalContactHint
            && walkableVerticalContactDistance <= (kMaxGroundDistance + kSkinWidth);
        if (canUseVerticalGroundHint)
        {
            const f32 hintNormalDotUpAbs = std::fabs(ComputeSlopeDot(walkableVerticalContactNormal));
            postMoveGround.hasHit = true;
            postMoveGround.hasWalkableHit = true;
            postMoveGround.validGround = true;
            postMoveGround.hitDistance = walkableVerticalContactDistance;
            postMoveGround.normalDotUp = hintNormalDotUpAbs;
            postMoveGround.walkableDistance = walkableVerticalContactDistance;
            postMoveGround.walkableNormalDotUp = hintNormalDotUpAbs;
            postMoveGround.normal = walkableVerticalContactNormal;
        }
        else
        {
            postMoveGround = probeGround(center);
        }

        // Preserve jump takeoff: do not reacquire ground while traveling upward.
        bool finalGrounded = !jumpTakeoffActive && postMoveGround.validGround;

        auto itLastGrounded = s_lastGroundedTime.find(controllerMemoryKey);
        if (itLastGrounded == s_lastGroundedTime.end())
        {
            itLastGrounded = s_lastGroundedTime.emplace(controllerMemoryKey, -1000.0f).first;
        }
        f32& lastGroundedTime = itLastGrounded->second;
        if (finalGrounded)
        {
            lastGroundedTime = s_groundedClock;
        }
        else if (!jumpTakeoffActive &&
                 postMoveGround.hasWalkableHit &&
                 postMoveGround.walkableDistance <= (kMaxGroundDistance + kSkinWidth) &&
                 (s_groundedClock - lastGroundedTime) < kGroundGraceTime)
        {
            finalGrounded = true;
        }

        // STEP 5: Apply gravity only from FINAL grounded state.
        if (!finalGrounded)
        {
            controller.velocity.y -= controller.gravity * fixedDt;
            // Preserve upward jump velocity; only bias when already descending.
            if (controller.velocity.y < 0.0f)
            {
                controller.velocity.y = std::min(controller.velocity.y, kAirborneDownwardBias);
            }
        }
        else
        {
            if (controller.velocity.y < 0.0f)
            {
                controller.velocity.y = 0.0f;
            }
            jumpImpulseRemaining = 0.0f;
        }

        // STEP 6: Snap to ground after movement.
        if (finalGrounded && postMoveGround.validGround)
        {
            const f32 snapDistance = std::clamp(postMoveGround.hitDistance, 0.0f, kGroundSnapDistance);
            if (snapDistance > kMinSweepDistance)
            {
                position = Vec3(position + Vec3::Down() * snapDistance);
                center = CenterFromFeet(position, feetToCenter);
            }
        }

        const Vec3 rootWorldDelta = center - initialCenter;
        tx.localPosition = tx.localPosition + TransformWorldDirectionToParentLocal(*registry, tx, rootWorldDelta);
        tx.dirty = true;
        controller.grounded = finalGrounded;

        if (body != nullptr)
        {
            body->velocity = glm::vec3(controller.velocity.x, controller.velocity.y, controller.velocity.z);
            body->angularVelocity = glm::vec3(0.0f);
        }

       // if (finalGrounded)
       // {
           // GEN_LOG_INFO(
           //     kLogCategory,
           //     "[CharacterController] grounded=1 groundDist=%.4f groundDotUp=%.4f lastGroundedTime=%.3f sweepHitNormal=(%.3f,%.3f,%.3f) velocityY=%.4f sweepHitDist=%.4f",
           //     groundDistanceForLog,
           //     groundDotUpForLog,
           //     lastGroundedTime,
           //     lastHitNormal.x,
           //     lastHitNormal.z,
           //     controller.velocity.y,
           //     sweepHitDistance);
       // }
    });

    EndQueryBroadphaseContext();
}

} // namespace Genesis::Physics
