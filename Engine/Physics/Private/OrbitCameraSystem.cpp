#include <Genesis/Physics/OrbitCameraSystem.h>

#include <Genesis/Gameplay/GameplayWorld.h>
#include <Genesis/Gameplay/GameplayComponents.h>
#include <Genesis/Platform/Input.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/Scene/TransformSystem.h>
#include <Genesis/Scene/CameraComponent.h>
#include <Genesis/Physics/PhysicsQueries.h>
#include <Genesis/Core/Math/MathCommon.h>
#include <Genesis/Core/Log/Log.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_map>

namespace Genesis::Physics
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Physics;
static constexpr f32 kOrbitLookSensitivity = 0.15f;
static constexpr f32 kOrbitCollisionOffset = 0.1f;
static constexpr f32 kOrbitZoomStep = 0.75f;
static constexpr i32 kOrbitCollisionMaxIgnoredHits = 8;
static constexpr f32 kRotationDebugLogYawThreshold = 0.01f;

struct OrbitLookSmoothingState
{
    f32 smoothedLookDeltaX = 0.0f;
    f32 smoothedLookDeltaY = 0.0f;
};

[[nodiscard]] static u64 EntityKey(ECS::Entity entity)
{
    return (static_cast<u64>(entity.generation) << 32u) | static_cast<u64>(entity.index);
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

[[nodiscard]] static bool ShouldIgnoreOrbitCollisionEntity(ECS::Registry& registry,
                                                           ECS::Entity hitEntity,
                                                           ECS::Entity orbitEntity,
                                                           ECS::Entity childCameraEntity,
                                                           ECS::Entity targetEntity)
{
    if (!hitEntity.IsValid())
    {
        return false;
    }

    if (hitEntity == orbitEntity || hitEntity == childCameraEntity)
    {
        return true;
    }

    if (targetEntity.IsValid() && hitEntity == targetEntity)
    {
        return true;
    }

    if (IsEntityAttachedTo(registry, orbitEntity, hitEntity)
        || IsEntityAttachedTo(registry, childCameraEntity, hitEntity))
    {
        return true;
    }

    if (targetEntity.IsValid() && IsEntityAttachedTo(registry, targetEntity, hitEntity))
    {
        return true;
    }

    if (IsEntityAttachedTo(registry, hitEntity, orbitEntity)
        || IsEntityAttachedTo(registry, hitEntity, childCameraEntity))
    {
        return true;
    }

    if (targetEntity.IsValid() && IsEntityAttachedTo(registry, hitEntity, targetEntity))
    {
        return true;
    }

    return false;
}

[[nodiscard]] static bool ResolveOrbitCollision(ECS::Registry& registry,
                                                ECS::Entity orbitEntity,
                                                ECS::Entity childCameraEntity,
                                                ECS::Entity targetEntity,
                                                const Vec3& pivotPosition,
                                                const Vec3& desiredPosition,
                                                Vec3& outResolvedPosition)
{
    const Vec3 pivotToDesired = desiredPosition - pivotPosition;
    const f32 rayLength = pivotToDesired.Length();
    if (rayLength <= kEpsilon)
    {
        return false;
    }

    const Vec3 rayDirection = pivotToDesired / rayLength;
    Vec3 rayOrigin = pivotPosition;
    f32 remainingDistance = rayLength;

    for (i32 ignoredHits = 0;
         ignoredHits < kOrbitCollisionMaxIgnoredHits && remainingDistance > kEpsilon;
         ++ignoredHits)
    {
        RaycastHit hit{};
        const PhysicsQueryFilter filter{
            .mask = 0xFFFFFFFFu,
            .includeTriggers = false,
            .excludeEntity = childCameraEntity,
            .excludeEntitySecondary = orbitEntity,
        };
        const Ray ray(rayOrigin, rayDirection);
        if (!Raycast(registry, ray, remainingDistance, filter, hit))
        {
            return false;
        }

        if (ShouldIgnoreOrbitCollisionEntity(
                registry,
                hit.entity,
                orbitEntity,
                childCameraEntity,
                targetEntity))
        {
            const f32 advanceDistance = std::max(hit.distance + kOrbitCollisionOffset, kOrbitCollisionOffset);
            if (advanceDistance >= remainingDistance)
            {
                return false;
            }

            rayOrigin += rayDirection * advanceDistance;
            remainingDistance = std::max(remainingDistance - advanceDistance, 0.0f);
            continue;
        }

        outResolvedPosition = hit.point + hit.normal * kOrbitCollisionOffset;
        return true;
    }

    return false;
}

[[nodiscard]] static Mat4x4 ResolveWorldMatrixFromLocalHierarchy(ECS::Registry& registry, ECS::Entity entity)
{
    if (!entity.IsValid())
    {
        return Mat4x4::Identity();
    }

    std::array<const Scene::TransformComponent*, 256> hierarchy{};
    u32 count = 0;

    ECS::Entity current = entity;
    for (u32 depth = 0; depth < hierarchy.size() && current.IsValid(); ++depth)
    {
        const Scene::TransformComponent* transform = registry.TryGetComponent<Scene::TransformComponent>(current);
        if (transform == nullptr)
        {
            break;
        }

        hierarchy[count++] = transform;
        if (!transform->parent.IsValid() || transform->parent == current)
        {
            break;
        }

        current = transform->parent;
    }

    Mat4x4 world = Mat4x4::Identity();
    for (u32 i = count; i > 0; --i)
    {
        const Scene::TransformComponent* transform = hierarchy[i - 1];
        if (transform == nullptr)
        {
            continue;
        }

        world = world * Mat4x4::TRS(transform->localPosition, transform->localRotation, transform->localScale);
    }

    return world;
}

[[nodiscard]] static Quat ComputeWorldOrientationFromMatrix(const Mat4x4& worldMatrix)
{
    Vec3 forward = worldMatrix.TransformDirection(Vec3::Forward()).NormalizedSafe();
    Vec3 up = worldMatrix.TransformDirection(Vec3::Up()).NormalizedSafe();

    if (forward.LengthSquared() <= kEpsilon)
    {
        forward = Vec3::Forward();
    }
    if (up.LengthSquared() <= kEpsilon)
    {
        up = Vec3::Up();
    }

    Scene::Camera orientationCamera{};
    orientationCamera.position = Vec3::Zero();
    orientationCamera.LookAt(forward, up);
    return orientationCamera.orientation;
}

static void ApplyWorldPoseToTransform(ECS::Registry& registry,
                                      ECS::Entity entity,
                                      Scene::TransformComponent& transform,
                                      const Vec3& worldPosition,
                                      const Quat& worldOrientation)
{
    transform.localPosition = worldPosition;
    transform.localRotation = worldOrientation;

    if (transform.parent.IsValid())
    {
        const Mat4x4 parentWorldMatrix = ResolveWorldMatrixFromLocalHierarchy(registry, transform.parent);
        const Mat4x4 parentInverse = parentWorldMatrix.Inverse();
        transform.localPosition = parentInverse.TransformPoint(worldPosition);

        const Quat parentWorldOrientation = ComputeWorldOrientationFromMatrix(parentWorldMatrix);
        transform.localRotation = Quat(parentWorldOrientation.Inverse().Glm() * worldOrientation.Glm());
    }

    (void)entity;

    transform.dirty = true;
}

[[nodiscard]] static Vec3 ComputeDesiredPosition(const Vec3& targetPosition,
                                                 f32 distance,
                                                 f32 pitchDeg,
                                                 f32 yawDeg)
{
    const Quat rotation = Quat::FromEuler(DegToRad(pitchDeg), DegToRad(yawDeg), 0.0f);
    return targetPosition + rotation.RotateVector(Vec3(0.0f, 0.0f, distance));
}

static void SanitizeOrbitSettings(Gameplay::OrbitCameraComponent& orbit)
{
    orbit.distance = std::max(orbit.distance, 0.0f);

    orbit.minPitch = std::clamp(orbit.minPitch, -89.0f, 89.0f);
    orbit.maxPitch = std::clamp(orbit.maxPitch, orbit.minPitch, 89.0f);
    orbit.pitch = std::clamp(orbit.pitch, orbit.minPitch, orbit.maxPitch);

    orbit.lagSpeed = std::max(orbit.lagSpeed, 0.0f);
    orbit.lookSmoothingSharpness = std::max(orbit.lookSmoothingSharpness, 0.0f);
}

static void BuildOrbitChildCameraLookup(ECS::Registry& registry,
                                        std::unordered_map<u64, ECS::Entity>& outByParent)
{
    outByParent.clear();

    ECS::Query<ECS::Read<Scene::TransformComponent>, ECS::Read<Scene::CameraComponent>> query(registry);
    query.ForEachWithEntity([&](ECS::Entity childEntity,
                                const Scene::TransformComponent& childTransform,
                                const Scene::CameraComponent& childCamera)
    {
        if (!childTransform.parent.IsValid() || !registry.IsAlive(childTransform.parent))
        {
            return;
        }

        const u64 key = EntityKey(childTransform.parent);
        auto existing = outByParent.find(key);
        if (existing == outByParent.end())
        {
            outByParent.emplace(key, childEntity);
            return;
        }

        const Scene::CameraComponent* existingCamera =
            registry.TryGetComponent<Scene::CameraComponent>(existing->second);
        if (existingCamera == nullptr || (!existingCamera->isActive && childCamera.isActive))
        {
            existing->second = childEntity;
        }
    });
}

[[nodiscard]] static ECS::Entity ResolveOrbitChildCameraEntity(
    const std::unordered_map<u64, ECS::Entity>& orbitChildCameraByParent,
    ECS::Entity orbitEntity)
{
    auto it = orbitChildCameraByParent.find(EntityKey(orbitEntity));
    return (it != orbitChildCameraByParent.end()) ? it->second : ECS::Entity::Invalid();
}

static void ApplyWorldPoseToDirectOrbitChild(Scene::TransformComponent& childTransform,
                                             const Vec3& parentWorldPosition,
                                             const Quat& parentWorldOrientation,
                                             const Vec3& childWorldPosition,
                                             const Quat& childWorldOrientation)
{
    const Mat4x4 parentWorld = Mat4x4::TRS(parentWorldPosition, parentWorldOrientation, Vec3::One());
    const Mat4x4 parentInverse = parentWorld.Inverse();

    childTransform.localPosition = parentInverse.TransformPoint(childWorldPosition);
    childTransform.localRotation = Quat(parentWorldOrientation.Inverse().Glm() * childWorldOrientation.Glm());
    childTransform.dirty = true;
}

} // namespace

void OrbitCameraSystem::OnBeginPlay(Gameplay::GameplayWorld& world)
{
    ECS::Registry* registry = world.GetRegistry();
    if (registry == nullptr)
    {
        return;
    }

    std::unordered_map<u64, ECS::Entity> orbitChildCameraByParent;
    BuildOrbitChildCameraLookup(*registry, orbitChildCameraByParent);

    ECS::Query<ECS::Write<Scene::TransformComponent>, ECS::Write<Gameplay::OrbitCameraComponent>> query(*registry);
    query.ForEachWithEntity([&](ECS::Entity orbitEntity,
                                Scene::TransformComponent& transform,
                                Gameplay::OrbitCameraComponent& orbit)
    {
        SanitizeOrbitSettings(orbit);

        const Mat4x4 orbitWorldMatrix = ResolveWorldMatrixFromLocalHierarchy(*registry, orbitEntity);
        const Vec3 pivotPosition = orbitWorldMatrix.GetTranslation();

        // Keep authored orbit yaw/pitch as the single source of truth.
        orbit.currentPosition = ComputeDesiredPosition(pivotPosition, orbit.distance, orbit.pitch, orbit.yaw);

        (void)transform;
    });
}

void OrbitCameraSystem::OnUpdate(Gameplay::GameplayWorld& world, f32 dt)
{
    ECS::Registry* registry = world.GetRegistry();
    if (registry == nullptr)
    {
        return;
    }

    const Platform::Input* input = world.GetLastInput();
    static std::unordered_map<u64, OrbitLookSmoothingState> s_lookSmoothingByOrbit;

    std::unordered_map<u64, ECS::Entity> orbitChildCameraByParent;
    BuildOrbitChildCameraLookup(*registry, orbitChildCameraByParent);

    ECS::Query<ECS::Write<Scene::TransformComponent>,
               ECS::Write<Gameplay::OrbitCameraComponent>> query(*registry);
    query.ForEachWithEntity([&](ECS::Entity orbitEntity,
                                Scene::TransformComponent& orbitTransform,
                                Gameplay::OrbitCameraComponent& orbit)
    {
        const ECS::Entity childCameraEntity = ResolveOrbitChildCameraEntity(orbitChildCameraByParent, orbitEntity);
        if (!childCameraEntity.IsValid())
        {
            return;
        }

        Scene::TransformComponent* childTransform =
            registry->TryGetComponent<Scene::TransformComponent>(childCameraEntity);
        Scene::CameraComponent* childCamera =
            registry->TryGetComponent<Scene::CameraComponent>(childCameraEntity);
        if (childTransform == nullptr || childCamera == nullptr)
        {
            return;
        }

        SanitizeOrbitSettings(orbit);

        const u64 orbitKey = EntityKey(orbitEntity);
        OrbitLookSmoothingState& lookSmoothing = s_lookSmoothingByOrbit[orbitKey];

        if (input != nullptr && childCamera->isActive && world.IsMouseLookEnabled())
        {
            const f32 previousYaw = orbit.yaw;
            const f32 previousPitch = orbit.pitch;
            const f32 rawLookDeltaX = static_cast<f32>(input->MouseDeltaX());
            const f32 rawLookDeltaY = static_cast<f32>(input->MouseDeltaY());
            const bool hasRawLookInput = (std::fabs(rawLookDeltaX) > kEpsilon)
                || (std::fabs(rawLookDeltaY) > kEpsilon);
            if (!hasRawLookInput)
            {
                lookSmoothing.smoothedLookDeltaX = 0.0f;
                lookSmoothing.smoothedLookDeltaY = 0.0f;
            }
            else
            {
                if (orbit.lookSmoothingSharpness <= kEpsilon)
                {
                    lookSmoothing.smoothedLookDeltaX = rawLookDeltaX;
                    lookSmoothing.smoothedLookDeltaY = rawLookDeltaY;
                }
                else
                {
                    const f32 smoothingAlpha =
                        1.0f - std::exp(-orbit.lookSmoothingSharpness * std::max(dt, 0.0f));

                    lookSmoothing.smoothedLookDeltaX +=
                        (rawLookDeltaX - lookSmoothing.smoothedLookDeltaX) * smoothingAlpha;
                    lookSmoothing.smoothedLookDeltaY +=
                        (rawLookDeltaY - lookSmoothing.smoothedLookDeltaY) * smoothingAlpha;
                }

                orbit.yaw += lookSmoothing.smoothedLookDeltaX * kOrbitLookSensitivity;
                orbit.pitch += lookSmoothing.smoothedLookDeltaY * kOrbitLookSensitivity;
                orbit.pitch = std::clamp(orbit.pitch, orbit.minPitch, orbit.maxPitch);
            }

#if defined(_DEBUG)
            const f32 yawDelta = orbit.yaw - previousYaw;
            const f32 pitchDelta = orbit.pitch - previousPitch;
            if (std::fabs(yawDelta) >= kRotationDebugLogYawThreshold
                || std::fabs(pitchDelta) >= kRotationDebugLogYawThreshold
                || std::fabs(rawLookDeltaX) > kEpsilon
                || std::fabs(rawLookDeltaY) > kEpsilon)
            {
                GEN_LOG_INFO(
                    kLogCategory,
                    "[RotationTrace][OrbitCamera] orbit=%u:%u camera=%u:%u rawDelta=(%.4f,%.4f) smoothDelta=(%.4f,%.4f) yaw(prev=%.6f curr=%.6f d=%.6f) pitch(prev=%.6f curr=%.6f d=%.6f)",
                    orbitEntity.index,
                    orbitEntity.generation,
                    childCameraEntity.index,
                    childCameraEntity.generation,
                    rawLookDeltaX,
                    rawLookDeltaY,
                    lookSmoothing.smoothedLookDeltaX,
                    lookSmoothing.smoothedLookDeltaY,
                    previousYaw,
                    orbit.yaw,
                    yawDelta,
                    previousPitch,
                    orbit.pitch,
                    pitchDelta);
            }
#endif

            orbit.distance -= static_cast<f32>(input->ScrollDeltaY()) * kOrbitZoomStep;
            orbit.distance = std::max(orbit.distance, 0.0f);
        }
        else
        {
            lookSmoothing.smoothedLookDeltaX = 0.0f;
            lookSmoothing.smoothedLookDeltaY = 0.0f;
        }

        const Mat4x4 orbitWorldMatrix = ResolveWorldMatrixFromLocalHierarchy(*registry, orbitEntity);
        const Vec3 pivotPosition = orbitWorldMatrix.GetTranslation();
        const Quat orbitRotation = Quat::FromEuler(DegToRad(orbit.pitch), DegToRad(orbit.yaw), 0.0f);
        Vec3 desiredPosition = ComputeDesiredPosition(pivotPosition, orbit.distance, orbit.pitch, orbit.yaw);

        if (orbit.enableCollision)
        {
            Vec3 resolvedCollisionPosition = desiredPosition;
            if (ResolveOrbitCollision(
                    *registry,
                    orbitEntity,
                    childCameraEntity,
                    orbit.target,
                    pivotPosition,
                    desiredPosition,
                    resolvedCollisionPosition))
            {
                desiredPosition = resolvedCollisionPosition;
            }
        }

        if (orbit.enableLag)
        {
            const f32 alpha = std::clamp(dt * orbit.lagSpeed, 0.0f, 1.0f);
            orbit.currentPosition = Vec3::Lerp(orbit.currentPosition, desiredPosition, alpha);
        }
        else
        {
            orbit.currentPosition = desiredPosition;
        }

        ApplyWorldPoseToTransform(*registry, orbitEntity, orbitTransform, pivotPosition, orbitRotation);

        Scene::Camera cameraPose = childCamera->camera;
        cameraPose.position = orbit.currentPosition;
        cameraPose.orientation = orbitRotation;

        if (childTransform->parent == orbitEntity)
        {
            ApplyWorldPoseToDirectOrbitChild(
                *childTransform,
                pivotPosition,
                orbitRotation,
                orbit.currentPosition,
                cameraPose.orientation);
        }
        else
        {
            ApplyWorldPoseToTransform(
                *registry,
                childCameraEntity,
                *childTransform,
                orbit.currentPosition,
                cameraPose.orientation);
        }

        childCamera->camera.position = orbit.currentPosition;
        childCamera->camera.orientation = cameraPose.orientation;
    });
}

} // namespace Genesis::Physics
