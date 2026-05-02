#pragma once

/// @file GameplayComponents.h
/// @brief Core gameplay-oriented ECS components for initial playable loop work.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/String/StringId.h>
#include <Genesis/Core/Math/Vec3.h>
#include <Genesis/ECS/Entity.h>
#include <Genesis/Gameplay/GameplayTag.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Genesis::Gameplay
{

struct CharacterControllerComponent
{
    f32 moveSpeed = 5.0f;
    f32 jumpVelocity = 6.5f;
    f32 gravity = 24.0f;
    f32 lookSensitivity = 0.0005f;
    f32 lookPitchLimitDegrees = 85.0f;

    Vec3 velocity = Vec3::Zero();
    bool grounded = false;
    bool scriptDriven = false;
    f32 scriptMoveForward = 0.0f;
    f32 scriptMoveRight = 0.0f;
    bool scriptMoveInputSubmitted = false;
    bool scriptJumpRequested = false;
};

struct CameraFollowComponent
{
    f32 followDistance = 4.5f;
    f32 followHeight = 2.0f;
    f32 followSharpness = 10.0f;
};

struct OrbitCameraComponent
{
    ECS::Entity target = ECS::Entity::Invalid();

    f32 distance = 5.0f;

    f32 yaw = 0.0f;
    f32 pitch = 20.0f;

    f32 minPitch = -80.0f;
    f32 maxPitch = 80.0f;

    bool enableCollision = true;
    bool enableLag = true;

    f32 lagSpeed = 10.0f;
    f32 lookSmoothingSharpness = 18.0f;

    Vec3 currentPosition = Vec3::Zero();
};

struct HealthComponent
{
    f32 current = 100.0f;
    f32 max = 100.0f;
};

struct TeamComponent
{
    i32 teamId = 0;
};

struct InteractableComponent
{
    StringId interactionTag{};
    f32 interactionRadius = 2.0f;
    bool enabled = true;
};

struct DamageOnContactComponent
{
    f32 damage = 10.0f;
    bool destroyOnContact = false;
};

struct LifetimeComponent
{
    f32 remainingSeconds = 0.0f;
    bool destroyWhenExpired = true;
};

struct GameplayTagSetComponent
{
    static constexpr u32 kMaxTags = 16;

    GameplayTag tags[kMaxTags]{};
    u32 tagCount = 0;

    [[nodiscard]] bool HasTag(const GameplayTagRegistry& registry, GameplayTag tag, bool includeParents = true) const
    {
        if (!tag.IsValid())
        {
            return false;
        }

        const u32 count = std::min(tagCount, kMaxTags);
        for (u32 i = 0; i < count; ++i)
        {
            const GameplayTag candidate = tags[i];
            if (!candidate.IsValid())
            {
                continue;
            }

            if (candidate == tag)
            {
                return true;
            }

            if (includeParents && registry.IsChildOf(candidate, tag, true))
            {
                return true;
            }
        }

        return false;
    }

    [[nodiscard]] bool HasTag(const GameplayTagRegistry& registry,
                              std::string_view name,
                              bool includeParents = true) const
    {
        const GameplayTag tag = registry.Get(name);
        return HasTag(registry, tag, includeParents);
    }

    [[nodiscard]] bool AddTag(GameplayTag tag)
    {
        if (!tag.IsValid())
        {
            return false;
        }

        if (tagCount >= kMaxTags)
        {
            return false;
        }

        for (u32 i = 0; i < tagCount; ++i)
        {
            if (tags[i] == tag)
            {
                return false;
            }
        }

        tags[tagCount++] = tag;
        return true;
    }

    [[nodiscard]] bool AddTag(GameplayTagRegistry& registry, std::string_view name)
    {
        return AddTag(registry.Register(name));
    }

    [[nodiscard]] bool RemoveTag(GameplayTag tag)
    {
        for (u32 i = 0; i < tagCount; ++i)
        {
            if (tags[i] != tag)
            {
                continue;
            }

            const u32 last = tagCount - 1u;
            tags[i] = tags[last];
            tags[last] = GameplayTag{};
            --tagCount;
            return true;
        }

        return false;
    }

    [[nodiscard]] bool RemoveTag(const GameplayTagRegistry& registry, std::string_view name)
    {
        return RemoveTag(registry.Get(name));
    }
};

struct AbilitySlot
{
    StringId abilityTag{};
    StringId inputAction{};
    f32 cooldownSeconds = 0.25f;
    f32 durationSeconds = 0.25f;
    bool activateOnPressed = true;
    bool activateOnHeld = false;
    bool endOnRelease = false;
    bool autoActivateOnBeginPlay = false;
    GameplayTag requiredTag{};
    GameplayTag blockedTag{};
    GameplayTag grantTagWhileActive{};
};

struct AbilityRuntimeState
{
    f32 cooldownRemaining = 0.0f;
    f32 activeElapsed = 0.0f;
    bool active = false;
    bool beginPlayTriggered = false;
};

struct AbilityComponent
{
    static constexpr u32 kMaxAbilities = 4;

    bool enabled = true;
    u32 slotCount = 0;
    AbilitySlot slots[kMaxAbilities]{};
    AbilityRuntimeState runtime[kMaxAbilities]{};
};

struct ScriptComponent
{
    static constexpr i32 kLuaNoRef = -2;

    struct ScriptInstance
    {
        std::string scriptPath{};

        i32 chunkRef = kLuaNoRef;
        i32 onCreateRef = kLuaNoRef;
        i32 onUpdateRef = kLuaNoRef;
        i32 onEventRef = kLuaNoRef;
        i32 stateRef = kLuaNoRef;

        u64 lastWriteTimeToken = 0;
        bool loaded = false;
        bool createdCalled = false;
        bool editorVariablesDiscovered = false;

        std::unordered_map<std::string, f64> numericState{};
        std::unordered_map<std::string, f64> privateNumericState{};
        std::unordered_map<std::string, std::string> publicAnimatorAssets{};
    };

    std::vector<ScriptInstance> scripts{};
};

} // namespace Genesis::Gameplay
