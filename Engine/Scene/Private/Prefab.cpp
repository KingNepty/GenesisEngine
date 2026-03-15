/// @file Prefab.cpp
/// @brief Implementation of Scene::Prefab.

#include <Genesis/Scene/Prefab.h>

#include <Genesis/Core/Assert.h>
#include <Genesis/Scene/World.h>
#include <Genesis/Scene/MeshComponent.h>
#include <Genesis/Scene/LightComponent.h>

namespace Genesis::Scene
{

Prefab::Prefab(Core::Memory::Allocator* allocator, StringView name)
    : m_allocator(allocator)
    , m_name(name)
    , m_templates(allocator)
{
    GEN_ASSERT(allocator != nullptr, "Prefab: allocator must not be null");
}

PrefabEntityTemplate& Prefab::AddEntityTemplate()
{
    return m_templates.EmplaceBack();
}

Result<Array<ECS::Entity>, PrefabError> Prefab::Instantiate(World& world) const
{
    ECS::Registry& registry = world.GetRegistry();

    Array<ECS::Entity> created(world.GetAllocator());
    created.Reserve(m_templates.Size());

    for (usize i = 0; i < m_templates.Size(); ++i)
    {
        const PrefabEntityTemplate& t = m_templates[i];
        ECS::Entity entity = registry.CreateEntity();
        created.PushBack(entity);

        if (t.hasTransform)
        {
            TransformComponent transform = t.transform;
            transform.parent = ECS::Entity::Invalid();
            registry.AddComponent<TransformComponent>(entity, transform);
        }

        if (t.hasCamera)
        {
            registry.AddComponent<CameraComponent>(entity, t.camera);
        }

        if (t.hasMesh)
        {
            registry.AddComponent<MeshComponent>(entity, t.mesh);
        }

        if (t.hasDirectionalLight)
        {
            registry.AddComponent<DirectionalLightComponent>(entity, t.directionalLight);
        }

        if (t.hasSkylight)
        {
            registry.AddComponent<SkylightComponent>(entity, t.skylight);
        }

        if (t.hasSkybox)
        {
            registry.AddComponent<SkyboxComponent>(entity, t.skybox);
        }
    }

    for (usize i = 0; i < m_templates.Size(); ++i)
    {
        const PrefabEntityTemplate& t = m_templates[i];
        if (!t.hasTransform)
        {
            continue;
        }

        if (t.parentTemplateIndex == kInvalidIndex)
        {
            continue;
        }

        if (t.parentTemplateIndex >= created.Size())
        {
            return Result<Array<ECS::Entity>, PrefabError>::Err(PrefabError::InvalidTemplateParent);
        }

        TransformComponent& transform = registry.GetComponent<TransformComponent>(created[i]);
        transform.parent = created[t.parentTemplateIndex];
        transform.dirty = true;
    }

    return Result<Array<ECS::Entity>, PrefabError>::Ok(static_cast<Array<ECS::Entity>&&>(created));
}

void Prefab::Clear()
{
    m_templates.Clear();
}

} // namespace Genesis::Scene
