#include <Genesis/Editor/EntityNaming.h>

#include <Genesis/ECS/Registry.h>
#include <Genesis/Scene/NameComponent.h>
#include <Genesis/Scene/MeshComponent.h>
#include <Genesis/Scene/LightComponent.h>
#include <Genesis/Scene/CameraComponent.h>

#include <cstring>
#include <cstdio>

namespace Genesis::Editor
{

namespace
{

const char* GetGeometryTypeName(Scene::MeshGeometryType type)
{
    switch (type)
    {
        case Scene::MeshGeometryType::Cube:     return "Cube";
        case Scene::MeshGeometryType::Plane:    return "Plane";
        case Scene::MeshGeometryType::Sphere:   return "Sphere";
        case Scene::MeshGeometryType::Cylinder: return "Cylinder";
        case Scene::MeshGeometryType::Cone:     return "Cone";
        case Scene::MeshGeometryType::Capsule:  return "Capsule";
        case Scene::MeshGeometryType::Grid:     return "Grid";
    }
    return "Mesh";
}

bool IsNameUsedByOtherEntity(ECS::Entity owner,
                             ECS::Registry& registry,
                             const char* candidate)
{
    if (candidate == nullptr || candidate[0] == '\0')
    {
        return false;
    }

    const auto& archetypes = registry.GetArchetypes();
    const ECS::TypeId nameTid = ECS::GetTypeId<Scene::NameComponent>();

    for (usize ai = 0; ai < archetypes.Size(); ++ai)
    {
        ECS::Archetype* archetype = archetypes[ai];
        if (!archetype->HasComponent(nameTid))
        {
            continue;
        }

        const u32 colIdx = archetype->GetColumnIndex(nameTid);
        const u32 chunkCount = archetype->GetChunkCount();
        for (u32 ci = 0; ci < chunkCount; ++ci)
        {
            const ECS::Archetype::Chunk& chunk = archetype->GetChunk(ci);
            const ECS::Entity* entities = archetype->GetEntityArray(ci);
            auto* names = static_cast<Scene::NameComponent*>(
                archetype->GetComponentArray(ci, colIdx));

            for (u32 row = 0; row < chunk.count; ++row)
            {
                const ECS::Entity e = entities[row];
                if (!registry.IsAlive(e) || e == owner)
                {
                    continue;
                }

                if (std::strcmp(names[row].name, candidate) == 0)
                {
                    return true;
                }
            }
        }
    }

    return false;
}

void SafeCopyName(char* outName, usize outNameSize, const char* src)
{
    if (outName == nullptr || outNameSize == 0)
    {
        return;
    }

    if (src == nullptr)
    {
        outName[0] = '\0';
        return;
    }

    const usize len = std::strlen(src);
    const usize copyLen = (len < outNameSize - 1) ? len : outNameSize - 1;
    std::memcpy(outName, src, copyLen);
    outName[copyLen] = '\0';
}

} // anonymous namespace

void BuildDefaultEntityBaseName(ECS::Entity entity,
                                ECS::Registry& registry,
                                char* outName,
                                usize outNameSize)
{
    if (registry.HasComponent<Scene::CameraComponent>(entity))
    {
        std::snprintf(outName, outNameSize, "Camera");
        return;
    }
    if (registry.HasComponent<Scene::DirectionalLightComponent>(entity))
    {
        std::snprintf(outName, outNameSize, "Directional Light");
        return;
    }
    if (registry.HasComponent<Scene::PointLightComponent>(entity))
    {
        std::snprintf(outName, outNameSize, "Point Light");
        return;
    }
    if (registry.HasComponent<Scene::SpotLightComponent>(entity))
    {
        std::snprintf(outName, outNameSize, "Spot Light");
        return;
    }
    if (registry.HasComponent<Scene::SkylightComponent>(entity))
    {
        std::snprintf(outName, outNameSize, "Skylight");
        return;
    }
    if (registry.HasComponent<Scene::SkyboxComponent>(entity))
    {
        std::snprintf(outName, outNameSize, "Skybox");
        return;
    }
    if (registry.HasComponent<Scene::MeshComponent>(entity))
    {
        const auto& mesh = registry.GetComponent<Scene::MeshComponent>(entity);
        if (mesh.meshAssetId.IsValid())
        {
            std::snprintf(outName, outNameSize, "Mesh");
            return;
        }
        std::snprintf(outName, outNameSize, "%s", GetGeometryTypeName(mesh.geometryType));
        return;
    }

    std::snprintf(outName, outNameSize, "Entity");
}

void BuildEntityDisplayName(ECS::Entity entity,
                            ECS::Registry& registry,
                            char* outName,
                            usize outNameSize)
{
    const auto* name = registry.TryGetComponent<Scene::NameComponent>(entity);
    if (name != nullptr && name->name[0] != '\0')
    {
        SafeCopyName(outName, outNameSize, name->name);
        return;
    }

    BuildDefaultEntityBaseName(entity, registry, outName, outNameSize);
}

void AssignUniqueEntityName(ECS::Entity entity,
                            ECS::Registry& registry,
                            const char* desiredBaseName)
{
    char baseName[Scene::NameComponent::kMaxNameLength + 1] = {};
    if (desiredBaseName != nullptr && desiredBaseName[0] != '\0')
    {
        SafeCopyName(baseName, sizeof(baseName), desiredBaseName);
    }
    else
    {
        BuildDefaultEntityBaseName(entity, registry, baseName, sizeof(baseName));
    }

    if (baseName[0] == '\0')
    {
        std::snprintf(baseName, sizeof(baseName), "Entity");
    }

    char uniqueName[Scene::NameComponent::kMaxNameLength + 1] = {};
    SafeCopyName(uniqueName, sizeof(uniqueName), baseName);

    u32 suffix = 1;
    while (IsNameUsedByOtherEntity(entity, registry, uniqueName))
    {
        std::snprintf(uniqueName, sizeof(uniqueName), "%s (%u)", baseName, suffix++);
    }

    auto* name = registry.TryGetComponent<Scene::NameComponent>(entity);
    if (name == nullptr)
    {
        name = &registry.AddComponent<Scene::NameComponent>(entity);
    }

    SafeCopyName(name->name, sizeof(name->name), uniqueName);
}

} // namespace Genesis::Editor
