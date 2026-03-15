#pragma once

/// @file World.h
/// @brief Scene world container owning an ECS registry.
/// @details World is the top-level scene container in Phase 13. It owns a
///          dedicated ECS::Registry, a world identifier, and active state.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/String/StringId.h>
#include <Genesis/Core/String/StringView.h>
#include <Genesis/ECS/Registry.h>

namespace Genesis::Core::Memory
{
class Allocator;
}

namespace Genesis::Scene
{

/// @brief Top-level scene container owning ECS state.
class World
{
public:
    /// @brief Constructs a world with its own ECS registry.
    /// @param allocator Allocator used by the registry and world-owned structures.
    /// @param name Human-readable world name (hashed to StringId).
    explicit World(Core::Memory::Allocator* allocator, StringView name = "World");

    ~World();

    World(const World&) = delete;
    World& operator=(const World&) = delete;
    World(World&&) = delete;
    World& operator=(World&&) = delete;

    /// @brief Resets world state by recreating the registry.
    void Reset();

    /// @brief Returns the world registry.
    [[nodiscard]] ECS::Registry& GetRegistry() { return m_registry; }

    /// @brief Returns the world registry.
    [[nodiscard]] const ECS::Registry& GetRegistry() const { return m_registry; }

    /// @brief Returns the allocator used by this world.
    [[nodiscard]] Core::Memory::Allocator* GetAllocator() const { return m_allocator; }

    /// @brief Returns the world name id.
    [[nodiscard]] StringId GetName() const { return m_name; }

    /// @brief Sets the world name from StringId.
    void SetName(StringId name) { m_name = name; }

    /// @brief Sets the world name from text.
    void SetName(StringView name) { m_name = StringId(name); }

    /// @brief Returns whether this world is active.
    [[nodiscard]] bool IsActive() const { return m_isActive; }

    /// @brief Sets world active state.
    void SetActive(bool active) { m_isActive = active; }

private:
    Core::Memory::Allocator* m_allocator = nullptr;
    ECS::Registry            m_registry;
    StringId                 m_name;
    bool                     m_isActive = false;
};

} // namespace Genesis::Scene
