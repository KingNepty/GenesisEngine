/// @file TransformSystem.cpp
/// @brief Implementation of TransformSystem.

#include <Genesis/Scene/TransformSystem.h>

#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Log/Log.h>
#include <Genesis/Core/Containers/Array.h>
#include <Genesis/Core/Containers/HashMap.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/Query.h>
#include <Genesis/ECS/CommandBuffer.h>

#include <tuple>
#include <utility>

namespace Genesis::Scene
{

namespace
{
static constexpr auto kLogCategory = Core::Log::Category::Core;

u16 ComputeHierarchyDepth(
    u32 index,
    const Array<TransformComponent*>& transforms,
    const HashMap<ECS::Entity, u32, ECS::EntityHash>& entityToIndex)
{
    u16 depth = 0;
    ECS::Entity parent = transforms[index]->parent;
    u32 guard = 0;

    while (parent.IsValid())
    {
        const u32* parentIndex = entityToIndex.Find(parent);
        if (parentIndex == nullptr)
        {
            break;
        }

        ++depth;
        parent = transforms[*parentIndex]->parent;

        ++guard;
        if (guard > 2048)
        {
            break;
        }
    }

    return depth;
}
} // anonymous namespace

TransformSystem::TransformSystem()
{
    SetName("TransformSystem");
    DeclareWrite<TransformComponent>();
}

void TransformSystem::Initialize()
{
    GEN_LOG_INFO(kLogCategory, "[TransformSystem] Initialized");
}

void TransformSystem::Shutdown()
{
    GEN_LOG_INFO(kLogCategory, "[TransformSystem] Shutdown");
}

void EvaluateTransformHierarchyImmediate(ECS::Registry& registry)
{
    Core::Memory::Allocator* allocator = registry.GetAllocator();

    Array<ECS::Entity> entities(allocator);
    Array<TransformComponent*> transforms(allocator);
    Array<u8> worldChanged(allocator);
    HashMap<ECS::Entity, u32, ECS::EntityHash> entityToIndex(allocator);

    ECS::Query<ECS::Write<TransformComponent>> query(registry);
    query.ForEachWithEntity([&](ECS::Entity entity, TransformComponent& transform)
    {
        const u32 idx = static_cast<u32>(entities.Size());
        entities.PushBack(entity);
        transforms.PushBack(&transform);
        worldChanged.PushBack(0);
        entityToIndex.Insert(entity, idx);
    });

    if (transforms.IsEmpty())
    {
        return;
    }

    u16 maxDepth = 0;
    for (u32 i = 0; i < static_cast<u32>(transforms.Size()); ++i)
    {
        TransformComponent& transform = *transforms[i];
        transform.hierarchyDepth = ComputeHierarchyDepth(i, transforms, entityToIndex);
        if (transform.hierarchyDepth > maxDepth)
        {
            maxDepth = transform.hierarchyDepth;
        }
    }

    for (u16 depth = 0; depth <= maxDepth; ++depth)
    {
        for (u32 i = 0; i < static_cast<u32>(transforms.Size()); ++i)
        {
            TransformComponent& transform = *transforms[i];
            if (transform.hierarchyDepth != depth)
            {
                continue;
            }

            const u32* parentIndex = transform.parent.IsValid() ? entityToIndex.Find(transform.parent) : nullptr;
            const bool parentChanged = (parentIndex != nullptr) && (worldChanged[*parentIndex] != 0u);
            if (!transform.dirty && !parentChanged)
            {
                continue;
            }

            const Mat4x4 newLocalMatrix = Mat4x4::TRS(transform.localPosition, transform.localRotation, transform.localScale);
            Mat4x4 newWorldMatrix = Mat4x4::Identity();

            if (parentIndex != nullptr)
            {
                newWorldMatrix = transforms[*parentIndex]->worldMatrix * newLocalMatrix;
            }
            else
            {
                newWorldMatrix = newLocalMatrix;
            }

            const bool localChanged = !transform.localMatrix.ApproxEqual(newLocalMatrix);
            const bool worldChangedNow = !transform.worldMatrix.ApproxEqual(newWorldMatrix);

            if (localChanged)
            {
                transform.localMatrix = newLocalMatrix;
            }
            if (worldChangedNow)
            {
                transform.worldMatrix = newWorldMatrix;
            }

            transform.dirty = false;
            if (localChanged || worldChangedNow)
            {
                ++transform.version;
                worldChanged[i] = 1u;
            }
        }
    }
}

void TransformSystem::Update(
    [[maybe_unused]] f32 deltaTime,
    ECS::Registry& registry,
    [[maybe_unused]] ECS::CommandBuffer& commandBuffer)
{
    EvaluateTransformHierarchyImmediate(registry);
}

} // namespace Genesis::Scene
