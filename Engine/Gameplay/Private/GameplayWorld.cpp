#include <Genesis/Gameplay/GameplayWorld.h>

#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/SystemScheduler.h>
#include <Genesis/Platform/Input.h>

namespace Genesis::Gameplay
{

void GameplayWorld::Configure(ECS::Registry* registry, ECS::SystemScheduler* scheduler)
{
    m_registry = registry;
    m_scheduler = scheduler;

    GameplayTagRegistry::Get().InitializeDefaults();
}

void GameplayWorld::SetInputActionMap(const InputActionMap* actionMap)
{
    m_inputActions.SetActionMap(actionMap);
}

void GameplayWorld::SetInputContext(StringId context)
{
    m_inputActions.SetActiveContext(context);
}

void GameplayWorld::SyncInput(const Platform::Input* input)
{
    m_lastInput = input;
    if (!m_isPlaying || input == nullptr)
    {
        return;
    }

    m_inputActions.Update(*input);
}

void GameplayWorld::BeginPlay()
{
    m_isPlaying = true;
    m_lastInput = nullptr;
    m_mouseLookEnabled = true;
    m_events.BeginFrame();
    m_events.BeginFixedTick();
    m_subsystems.OnBeginPlay(*this);
}

void GameplayWorld::EndPlay()
{
    if (!m_isPlaying)
    {
        return;
    }

    m_subsystems.OnEndPlay(*this);
    m_lastInput = nullptr;
    m_mouseLookEnabled = true;
    m_isPlaying = false;
}

void GameplayWorld::TickFixed(f32 fixedDt, const Platform::Input* input)
{
    if (!m_isPlaying)
    {
        return;
    }

    if (input != nullptr)
    {
        // Input is a persistent object in editor/runtime loops; refresh
        // action states every fixed tick instead of pointer-change gating.
        SyncInput(input);
    }

    m_events.BeginFixedTick();

    if (m_scheduler != nullptr && m_registry != nullptr)
    {
        m_scheduler->Execute(fixedDt, *m_registry);
    }

    m_subsystems.OnFixedUpdate(*this, fixedDt);
    m_inputActions.ConsumeTransientFlags();
}

void GameplayWorld::TickUpdate(f32 dt)
{
    if (!m_isPlaying)
    {
        return;
    }

    m_events.BeginFrame();
    m_subsystems.OnUpdate(*this, dt);
}

} // namespace Genesis::Gameplay
