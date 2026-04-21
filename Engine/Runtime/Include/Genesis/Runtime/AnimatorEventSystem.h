#pragma once

/// @file AnimatorEventSystem.h
/// @brief Gameplay event bridge that emits animator state enter/exit events.

#include <Genesis/Gameplay/GameplaySystem.h>
#include <Genesis/Core/Types.h>

#include <unordered_map>

namespace Genesis::ECS
{
struct Entity;
}

namespace Genesis::Gameplay
{
class GameplayWorld;
}

namespace Genesis::Runtime
{

class AnimatorEventSystem final : public Gameplay::GameplaySystem
{
public:
    AnimatorEventSystem() = default;
    ~AnimatorEventSystem() override = default;

    AnimatorEventSystem(const AnimatorEventSystem&) = delete;
    AnimatorEventSystem& operator=(const AnimatorEventSystem&) = delete;

    void OnBeginPlay(Gameplay::GameplayWorld& world) override;
    void OnEndPlay(Gameplay::GameplayWorld& world) override;
    void OnFixedUpdate(Gameplay::GameplayWorld& world, f32 fixedDt) override;

private:
    struct TrackedAnimatorState
    {
        i32 stateIndex = -1;
    };

    static u64 PackEntity(ECS::Entity entity);
    static ECS::Entity UnpackEntity(u64 encoded);

    std::unordered_map<u64, TrackedAnimatorState> m_trackedStates{};
};

} // namespace Genesis::Runtime
