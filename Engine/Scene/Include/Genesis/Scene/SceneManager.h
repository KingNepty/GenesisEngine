#pragma once

/// @file SceneManager.h
/// @brief Multi-world management and world transitions.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Result.h>
#include <Genesis/Core/Containers/Array.h>
#include <Genesis/Core/String/StringView.h>

namespace Genesis::Core::Memory
{
class Allocator;
}

namespace Genesis::Scene
{

class World;

/// @brief Scene manager operation errors.
enum class SceneManagerError : u8
{
    InvalidWorld,
    OutOfMemory,
};

/// @brief Owns multiple worlds and coordinates active scene transitions.
class SceneManager
{
public:
    explicit SceneManager(Core::Memory::Allocator* allocator);
    ~SceneManager();

    SceneManager(const SceneManager&) = delete;
    SceneManager& operator=(const SceneManager&) = delete;
    SceneManager(SceneManager&&) = delete;
    SceneManager& operator=(SceneManager&&) = delete;

    /// @brief Creates a new world owned by the manager.
    [[nodiscard]] Result<World*, SceneManagerError> CreateWorld(StringView name);

    /// @brief Destroys a managed world.
    [[nodiscard]] Result<void, SceneManagerError> DestroyWorld(World* world);

    /// @brief Begins a transition to a target world.
    [[nodiscard]] Result<void, SceneManagerError> BeginTransition(World* targetWorld);

    /// @brief Commits any pending transition and updates world active flags.
    void CommitTransition();

    /// @brief Returns number of managed worlds.
    [[nodiscard]] usize GetWorldCount() const { return m_worlds.Size(); }

    /// @brief Returns active world or nullptr.
    [[nodiscard]] World* GetActiveWorld() const { return m_activeWorld; }

    /// @brief Returns world at index.
    [[nodiscard]] World* GetWorld(usize index) const { return m_worlds[index]; }

private:
    [[nodiscard]] bool Contains(const World* world) const;

    Core::Memory::Allocator* m_allocator = nullptr;
    Array<World*>            m_worlds;
    World*                   m_activeWorld = nullptr;
    World*                   m_pendingWorld = nullptr;
};

} // namespace Genesis::Scene
