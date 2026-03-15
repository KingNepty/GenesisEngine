/// @file World.cpp
/// @brief Implementation of Scene::World.

#include <Genesis/Scene/World.h>

#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Memory/Allocator.h>

#include <new>

namespace Genesis::Scene
{

World::World(Core::Memory::Allocator* allocator, StringView name)
    : m_allocator(allocator)
    , m_registry(allocator)
    , m_name(name)
{
    GEN_ASSERT(allocator != nullptr, "World: allocator must not be null");
}

World::~World() = default;

void World::Reset()
{
    m_registry.~Registry();
    new (&m_registry) ECS::Registry(m_allocator);
}

} // namespace Genesis::Scene
