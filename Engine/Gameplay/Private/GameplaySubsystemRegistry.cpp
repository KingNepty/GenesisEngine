#include <Genesis/Gameplay/GameplaySubsystemRegistry.h>

#include <Genesis/Gameplay/GameplayWorld.h>

#include <algorithm>

namespace Genesis::Gameplay
{

void GameplaySubsystemRegistry::Register(GameplaySystem* system)
{
    if (system == nullptr)
    {
        return;
    }

    if (std::find(m_systems.begin(), m_systems.end(), system) == m_systems.end())
    {
        m_systems.push_back(system);
    }
}

void GameplaySubsystemRegistry::Unregister(GameplaySystem* system)
{
    m_systems.erase(std::remove(m_systems.begin(), m_systems.end(), system), m_systems.end());
}

void GameplaySubsystemRegistry::Clear()
{
    m_systems.clear();
}

void GameplaySubsystemRegistry::OnBeginPlay(GameplayWorld& world)
{
    for (GameplaySystem* system : m_systems)
    {
        if (system != nullptr)
        {
            system->OnBeginPlay(world);
        }
    }
}

void GameplaySubsystemRegistry::OnEndPlay(GameplayWorld& world)
{
    for (GameplaySystem* system : m_systems)
    {
        if (system != nullptr)
        {
            system->OnEndPlay(world);
        }
    }
}

void GameplaySubsystemRegistry::OnFixedUpdate(GameplayWorld& world, f32 fixedDt)
{
    for (GameplaySystem* system : m_systems)
    {
        if (system != nullptr)
        {
            system->OnFixedUpdate(world, fixedDt);
        }
    }
}

void GameplaySubsystemRegistry::OnUpdate(GameplayWorld& world, f32 dt)
{
    for (GameplaySystem* system : m_systems)
    {
        if (system != nullptr)
        {
            system->OnUpdate(world, dt);
        }
    }
}

} // namespace Genesis::Gameplay
