#include <Genesis/Runtime/AnimatorEventSystem.h>

#include <Genesis/Gameplay/GameplayWorld.h>
#include <Genesis/Gameplay/GameplayEventQueue.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/Scene/SkeletalAnimationComponent.h>

#include <unordered_set>

namespace Genesis::Runtime
{

namespace
{
[[nodiscard]] static Gameplay::GameplayEvent MakeAnimatorEvent(
    StringId type,
    ECS::Entity entity,
    i32 stateIndex,
    i32 relatedStateIndex)
{
    Gameplay::GameplayEvent evt{};
    evt.type = type;
    evt.source = entity;
    evt.target = entity;
    evt.payload = Vec4(
        static_cast<f32>(stateIndex),
        static_cast<f32>(relatedStateIndex),
        0.0f,
        0.0f);
    return evt;
}

static const StringId kAnimatorStateEnterEvent("Animator.StateEnter");
static const StringId kAnimatorStateExitEvent("Animator.StateExit");

[[nodiscard]] static bool TryResolveAnimatorStateIndex(
    const Scene::AnimatorComponent& animator,
    i32& outStateIndex)
{
    outStateIndex = -1;

    if (!animator.initialized)
    {
        return false;
    }

    const i32 stateCount = static_cast<i32>(animator.stateMachine.states.size());
    if (stateCount <= 0)
    {
        return false;
    }

    if (animator.currentStateIndex < 0 || animator.currentStateIndex >= stateCount)
    {
        return false;
    }

    outStateIndex = animator.currentStateIndex;
    return true;
}

} // namespace

void AnimatorEventSystem::OnBeginPlay(Gameplay::GameplayWorld& world)
{
    (void)world;
    m_trackedStates.clear();
}

void AnimatorEventSystem::OnEndPlay(Gameplay::GameplayWorld& world)
{
    (void)world;
    m_trackedStates.clear();
}

void AnimatorEventSystem::OnFixedUpdate(Gameplay::GameplayWorld& world, f32 fixedDt)
{
    (void)fixedDt;

    ECS::Registry* registry = world.GetRegistry();
    if (registry == nullptr)
    {
        m_trackedStates.clear();
        return;
    }

    std::unordered_set<u64> seenAnimators{};

    ECS::Query<ECS::Read<Scene::AnimatorComponent>> query(*registry);
    query.ForEachWithEntity([&](ECS::Entity entity, const Scene::AnimatorComponent& animator)
    {
        const u64 key = PackEntity(entity);
        seenAnimators.insert(key);

        i32 currentStateIndex = -1;
        const bool hasCurrentState = TryResolveAnimatorStateIndex(animator, currentStateIndex);

        const auto trackedIt = m_trackedStates.find(key);
        if (trackedIt == m_trackedStates.end())
        {
            if (hasCurrentState)
            {
                world.Events().PublishFixed(MakeAnimatorEvent(
                    kAnimatorStateEnterEvent,
                    entity,
                    currentStateIndex,
                    -1));
                m_trackedStates.emplace(key, TrackedAnimatorState{currentStateIndex});
            }
            return;
        }

        TrackedAnimatorState& tracked = trackedIt->second;
        if (!hasCurrentState)
        {
            world.Events().PublishFixed(MakeAnimatorEvent(
                kAnimatorStateExitEvent,
                entity,
                tracked.stateIndex,
                -1));
            m_trackedStates.erase(trackedIt);
            return;
        }

        if (tracked.stateIndex == currentStateIndex)
        {
            return;
        }

        world.Events().PublishFixed(MakeAnimatorEvent(
            kAnimatorStateExitEvent,
            entity,
            tracked.stateIndex,
            currentStateIndex));

        world.Events().PublishFixed(MakeAnimatorEvent(
            kAnimatorStateEnterEvent,
            entity,
            currentStateIndex,
            tracked.stateIndex));

        tracked.stateIndex = currentStateIndex;
    });

    for (auto it = m_trackedStates.begin(); it != m_trackedStates.end();)
    {
        if (seenAnimators.find(it->first) != seenAnimators.end())
        {
            ++it;
            continue;
        }

        const ECS::Entity entity = UnpackEntity(it->first);
        if (entity.IsValid() && registry->IsAlive(entity))
        {
            world.Events().PublishFixed(MakeAnimatorEvent(
                kAnimatorStateExitEvent,
                entity,
                it->second.stateIndex,
                -1));
        }

        it = m_trackedStates.erase(it);
    }
}

u64 AnimatorEventSystem::PackEntity(ECS::Entity entity)
{
    return (static_cast<u64>(entity.generation) << 32u) | static_cast<u64>(entity.index);
}

ECS::Entity AnimatorEventSystem::UnpackEntity(u64 encoded)
{
    return ECS::Entity{
        static_cast<u32>(encoded & 0xFFFFFFFFull),
        static_cast<u32>((encoded >> 32u) & 0xFFFFFFFFull),
    };
}

} // namespace Genesis::Runtime
