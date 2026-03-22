#include <Genesis/Gameplay/AbilitySystem.h>

#include <Genesis/Gameplay/GameplayWorld.h>
#include <Genesis/Gameplay/GameplayComponents.h>
#include <Genesis/Gameplay/InputActionRuntime.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/Query.h>

#include <algorithm>

namespace Genesis::Gameplay
{

namespace
{
[[nodiscard]] static GameplayEvent MakeAbilityEvent(
    StringId type,
    ECS::Entity source,
    u32 slotIndex,
    f32 v1,
    f32 v2,
    f32 v3)
{
    GameplayEvent evt{};
    evt.type = type;
    evt.source = source;
    evt.target = source;
    evt.payload = Vec4(static_cast<f32>(slotIndex), v1, v2, v3);
    return evt;
}

[[nodiscard]] static bool HasRequiredAndAllowedTags(
    const GameplayTagRegistry& tagRegistry,
    const GameplayTagSetComponent* tagSet,
    const AbilitySlot& slot)
{
    if (slot.requiredTag.IsValid())
    {
        if (tagSet == nullptr || !tagSet->HasTag(tagRegistry, slot.requiredTag, true))
        {
            return false;
        }
    }

    if (slot.blockedTag.IsValid())
    {
        if (tagSet != nullptr && tagSet->HasTag(tagRegistry, slot.blockedTag, true))
        {
            return false;
        }
    }

    return true;
}
} // namespace

void AbilitySystem::OnFixedUpdate(GameplayWorld& world, f32 fixedDt)
{
    ECS::Registry* registry = world.GetRegistry();
    if (registry == nullptr)
    {
        return;
    }

    const StringId evtActivate("Ability.Activate");
    const StringId evtTick("Ability.Tick");
    const StringId evtEnd("Ability.End");

    ECS::Query<ECS::Write<AbilityComponent>> query(*registry);
    query.ForEachWithEntity([&](ECS::Entity entity, AbilityComponent& abilities)
    {
        if (!abilities.enabled)
        {
            return;
        }

        GameplayTagSetComponent* tagSet = registry->TryGetComponent<GameplayTagSetComponent>(entity);
        const u32 slotCount = std::min(abilities.slotCount, AbilityComponent::kMaxAbilities);

        for (u32 slotIndex = 0; slotIndex < slotCount; ++slotIndex)
        {
            AbilitySlot& slot = abilities.slots[slotIndex];
            AbilityRuntimeState& runtime = abilities.runtime[slotIndex];

            runtime.cooldownRemaining = std::max(0.0f, runtime.cooldownRemaining - fixedDt);

            const InputActionState* input = slot.inputAction.IsValid()
                ? world.InputActions().FindAction(slot.inputAction)
                : nullptr;

            const bool triggerPressed = slot.activateOnPressed && input != nullptr && input->IsPressed();
            const bool triggerHeld = slot.activateOnHeld && input != nullptr && input->IsHeld();
            const bool triggerAuto = slot.autoActivateOnBeginPlay && !runtime.beginPlayTriggered;
            bool activateRequested = triggerPressed || triggerHeld || triggerAuto;

            if (triggerAuto)
            {
                runtime.beginPlayTriggered = true;
            }

            if (!runtime.active && activateRequested)
            {
                const bool canActivate = runtime.cooldownRemaining <= 0.0f
                    && HasRequiredAndAllowedTags(world.Tags(), tagSet, slot);

                if (canActivate)
                {
                    runtime.active = true;
                    runtime.activeElapsed = 0.0f;
                    runtime.cooldownRemaining = std::max(slot.cooldownSeconds, 0.0f);

                    if (slot.grantTagWhileActive.IsValid() && tagSet != nullptr)
                    {
                        static_cast<void>(tagSet->AddTag(slot.grantTagWhileActive));
                    }

                    world.Events().PublishFixed(MakeAbilityEvent(
                        evtActivate,
                        entity,
                        slotIndex,
                        slot.durationSeconds,
                        slot.cooldownSeconds,
                        0.0f));
                }
            }

            if (!runtime.active)
            {
                continue;
            }

            runtime.activeElapsed += fixedDt;
            world.Events().PublishFixed(MakeAbilityEvent(
                evtTick,
                entity,
                slotIndex,
                runtime.activeElapsed,
                slot.durationSeconds,
                fixedDt));

            const bool released = input != nullptr && input->IsReleased();
            const bool expired = slot.durationSeconds > 0.0f && runtime.activeElapsed >= slot.durationSeconds;
            const bool shouldEnd = expired || (slot.endOnRelease && released);
            if (!shouldEnd)
            {
                continue;
            }

            runtime.active = false;

            if (slot.grantTagWhileActive.IsValid() && tagSet != nullptr)
            {
                static_cast<void>(tagSet->RemoveTag(slot.grantTagWhileActive));
            }

            world.Events().PublishFixed(MakeAbilityEvent(
                evtEnd,
                entity,
                slotIndex,
                runtime.activeElapsed,
                slot.durationSeconds,
                runtime.cooldownRemaining));
        }
    });
}

} // namespace Genesis::Gameplay
