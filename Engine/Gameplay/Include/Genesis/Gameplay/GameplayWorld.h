#pragma once

/// @file GameplayWorld.h
/// @brief Lightweight gameplay world wrapper layered over ECS world state.

#include <Genesis/Core/Types.h>
#include <Genesis/Gameplay/GameplayEventQueue.h>
#include <Genesis/Gameplay/GameplayTag.h>
#include <Genesis/Gameplay/InputActionRuntime.h>
#include <Genesis/Gameplay/GameplaySubsystemRegistry.h>

namespace Genesis::Platform
{
class Input;
}

namespace Genesis::ECS
{
class Registry;
class SystemScheduler;
}

namespace Genesis::Gameplay
{

class GameplayWorld
{
public:
    void Configure(ECS::Registry* registry, ECS::SystemScheduler* scheduler);

    void SetInputActionMap(const InputActionMap* actionMap);
    void SetInputContext(StringId context);
    void SyncInput(const Platform::Input* input);
    void SetMouseLookEnabled(bool enabled) { m_mouseLookEnabled = enabled; }

    void BeginPlay();
    void EndPlay();

    void TickFixed(f32 fixedDt, const Platform::Input* input);
    void TickUpdate(f32 dt);

    [[nodiscard]] ECS::Registry* GetRegistry() const { return m_registry; }
    [[nodiscard]] ECS::SystemScheduler* GetScheduler() const { return m_scheduler; }

    [[nodiscard]] EventQueue& Events() { return m_events; }
    [[nodiscard]] const EventQueue& Events() const { return m_events; }

    [[nodiscard]] GameplayTagRegistry& Tags() { return m_tagRegistry; }
    [[nodiscard]] const GameplayTagRegistry& Tags() const { return m_tagRegistry; }

    [[nodiscard]] InputActionRuntime& InputActions() { return m_inputActions; }
    [[nodiscard]] const InputActionRuntime& InputActions() const { return m_inputActions; }

    [[nodiscard]] GameplaySubsystemRegistry& Subsystems() { return m_subsystems; }
    [[nodiscard]] const GameplaySubsystemRegistry& Subsystems() const { return m_subsystems; }

    [[nodiscard]] const Platform::Input* GetLastInput() const { return m_lastInput; }
    [[nodiscard]] bool IsMouseLookEnabled() const { return m_mouseLookEnabled; }

    [[nodiscard]] bool IsPlaying() const { return m_isPlaying; }

private:
    ECS::Registry* m_registry = nullptr;
    ECS::SystemScheduler* m_scheduler = nullptr;
    EventQueue m_events{};
    GameplayTagRegistry m_tagRegistry{};
    InputActionRuntime m_inputActions{};
    GameplaySubsystemRegistry m_subsystems{};
    const Platform::Input* m_lastInput = nullptr;
    bool m_mouseLookEnabled = true;
    bool m_isPlaying = false;
};

} // namespace Genesis::Gameplay
