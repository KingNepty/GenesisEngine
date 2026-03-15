/// @file SceneManager.cpp
/// @brief Implementation of SceneManager.

#include <Genesis/Scene/SceneManager.h>

#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Memory/Allocator.h>
#include <Genesis/Scene/World.h>

namespace Genesis::Scene
{

SceneManager::SceneManager(Core::Memory::Allocator* allocator)
    : m_allocator(allocator)
    , m_worlds(allocator)
{
    GEN_ASSERT(allocator != nullptr, "SceneManager: allocator must not be null");
}

SceneManager::~SceneManager()
{
    for (usize i = 0; i < m_worlds.Size(); ++i)
    {
        m_allocator->Delete(m_worlds[i]);
    }

    m_worlds.Clear();
    m_activeWorld = nullptr;
    m_pendingWorld = nullptr;
}

Result<World*, SceneManagerError> SceneManager::CreateWorld(StringView name)
{
    World* world = m_allocator->New<World>(m_allocator, name);
    if (world == nullptr)
    {
        return Result<World*, SceneManagerError>::Err(SceneManagerError::OutOfMemory);
    }

    m_worlds.PushBack(world);

    if (m_activeWorld == nullptr)
    {
        m_activeWorld = world;
        m_activeWorld->SetActive(true);
    }

    return Result<World*, SceneManagerError>::Ok(world);
}

Result<void, SceneManagerError> SceneManager::DestroyWorld(World* world)
{
    if (world == nullptr || !Contains(world))
    {
        return Result<void, SceneManagerError>::Err(SceneManagerError::InvalidWorld);
    }

    if (m_pendingWorld == world)
    {
        m_pendingWorld = nullptr;
    }

    if (m_activeWorld == world)
    {
        world->SetActive(false);
        m_activeWorld = nullptr;
    }

    for (usize i = 0; i < m_worlds.Size(); ++i)
    {
        if (m_worlds[i] == world)
        {
            m_allocator->Delete(world);
            m_worlds.RemoveAt(i);
            break;
        }
    }

    if (m_activeWorld == nullptr && !m_worlds.IsEmpty())
    {
        m_activeWorld = m_worlds[0];
        m_activeWorld->SetActive(true);
    }

    return Result<void, SceneManagerError>::Ok();
}

Result<void, SceneManagerError> SceneManager::BeginTransition(World* targetWorld)
{
    if (targetWorld == nullptr || !Contains(targetWorld))
    {
        return Result<void, SceneManagerError>::Err(SceneManagerError::InvalidWorld);
    }

    m_pendingWorld = targetWorld;
    return Result<void, SceneManagerError>::Ok();
}

void SceneManager::CommitTransition()
{
    if (m_pendingWorld == nullptr)
    {
        return;
    }

    if (m_activeWorld != nullptr)
    {
        m_activeWorld->SetActive(false);
    }

    m_activeWorld = m_pendingWorld;
    m_activeWorld->SetActive(true);
    m_pendingWorld = nullptr;
}

bool SceneManager::Contains(const World* world) const
{
    for (usize i = 0; i < m_worlds.Size(); ++i)
    {
        if (m_worlds[i] == world)
        {
            return true;
        }
    }

    return false;
}

} // namespace Genesis::Scene
