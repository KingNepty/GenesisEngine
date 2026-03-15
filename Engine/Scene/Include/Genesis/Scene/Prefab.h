#pragma once

/// @file Prefab.h
/// @brief Entity template container for world instantiation.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Result.h>
#include <Genesis/Core/Containers/Array.h>
#include <Genesis/Core/String/StringId.h>
#include <Genesis/Core/String/StringView.h>
#include <Genesis/ECS/Entity.h>
#include <Genesis/Scene/TransformSystem.h>
#include <Genesis/Scene/CameraComponent.h>
#include <Genesis/Scene/MeshComponent.h>
#include <Genesis/Scene/LightComponent.h>

namespace Genesis::Core::Memory
{
class Allocator;
}

namespace Genesis::Scene
{

class World;

/// @brief Prefab operation error codes.
enum class PrefabError : u8
{
    InvalidTemplateParent,
};

/// @brief One entity template entry inside a prefab.
struct PrefabEntityTemplate
{
    bool               hasTransform = false;
    TransformComponent transform{};
    bool               hasCamera = false;
    CameraComponent    camera{};
    bool                        hasMesh = false;
    MeshComponent               mesh{};
    bool                        hasDirectionalLight = false;
    DirectionalLightComponent   directionalLight{};
    bool                        hasSkylight = false;
    SkylightComponent           skylight{};
    bool                        hasSkybox = false;
    SkyboxComponent             skybox{};
    u32                parentTemplateIndex = kInvalidIndex;
};

/// @brief Entity template definition for repeatable scene instantiation.
class Prefab
{
public:
    explicit Prefab(Core::Memory::Allocator* allocator, StringView name = "Prefab");

    Prefab(const Prefab&) = delete;
    Prefab& operator=(const Prefab&) = delete;
    Prefab(Prefab&&) = delete;
    Prefab& operator=(Prefab&&) = delete;

    /// @brief Adds a template entity entry.
    [[nodiscard]] PrefabEntityTemplate& AddEntityTemplate();

    /// @brief Returns all template entities.
    [[nodiscard]] const Array<PrefabEntityTemplate>& GetTemplates() const { return m_templates; }

    /// @brief Instantiates this prefab into the given world.
    [[nodiscard]] Result<Array<ECS::Entity>, PrefabError> Instantiate(World& world) const;

    /// @brief Clears all template entities.
    void Clear();

    /// @brief Returns prefab name id.
    [[nodiscard]] StringId GetName() const { return m_name; }

private:
    Core::Memory::Allocator*  m_allocator = nullptr;
    StringId                  m_name;
    Array<PrefabEntityTemplate> m_templates;
};

} // namespace Genesis::Scene
