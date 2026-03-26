/// @file Registry.cpp
/// @brief Implementation of the central ECS entity and component registry.

#include <Genesis/ECS/Registry.h>

#include <cstring>

namespace Genesis::ECS
{

namespace
{

[[nodiscard]] bool TypeIdSetsMatch(const Archetype* archetype, const TypeId* typeIds, u32 count)
{
    if (archetype->GetTypeIdCount() != count)
    {
        return false;
    }

    const TypeId* archetypeTypeIds = archetype->GetTypeIds();
    for (u32 i = 0; i < count; ++i)
    {
        if (archetypeTypeIds[i] != typeIds[i])
        {
            return false;
        }
    }

    return true;
}

} // namespace

// ── Construction / Destruction ──────────────────────────────────────────────

Registry::Registry(Core::Memory::Allocator* allocator)
    : m_allocator(allocator)
    , m_entities(allocator)
    , m_freeIndices(allocator)
    , m_archetypes(allocator)
    , m_archetypeMap(allocator)
{
    GEN_ASSERT(allocator != nullptr, "Registry: null allocator");
}

Registry::~Registry()
{
    // Destroy all archetypes (reverse order).
    for (usize i = m_archetypes.Size(); i > 0; --i)
    {
        Archetype* arch = m_archetypes[i - 1];
        if (arch)
        {
            arch->~Archetype();
            m_allocator->Deallocate(arch);
        }
    }
}

// ── Entity Lifecycle ────────────────────────────────────────────────────────

Entity Registry::CreateEntity()
{
    Entity entity;

    if (m_freeIndices.Size() > 0)
    {
        // Recycle an old index.
        u32 index = m_freeIndices.Back();
        m_freeIndices.PopBack();

        EntityRecord& record = m_entities[index];
        entity.index = index;
        entity.generation = record.generation; // Generation was already incremented on destroy.
        record.alive = true;
        record.archetype = nullptr;
        record.location = {};
    }
    else
    {
        // Allocate a new index.
        EntityRecord record;
        record.generation = 0;
        record.alive = true;
        record.archetype = nullptr;
        record.location = {};

        entity.index = static_cast<u32>(m_entities.Size());
        entity.generation = 0;

        m_entities.PushBack(record);
    }

    ++m_aliveCount;
    return entity;
}

void Registry::DestroyEntity(Entity entity)
{
    ValidateEntity(entity);
    EntityRecord& record = m_entities[entity.index];

    // Remove from archetype if present.
    if (record.archetype != nullptr)
    {
        Entity swapped = record.archetype->RemoveEntity(record.location);
        if (swapped.IsValid())
        {
            HandleSwapBack(swapped, record.archetype, record.location);
        }
    }

    record.alive = false;
    record.archetype = nullptr;
    record.location = {};
    ++record.generation; // Increment generation so old handles become stale.
    if (record.generation == kDeferredEntityGeneration)
    {
        ++record.generation;
    }

    m_freeIndices.PushBack(entity.index);
    --m_aliveCount;
}

bool Registry::IsAlive(Entity entity) const
{
    if (entity.index >= m_entities.Size())
    {
        return false;
    }
    const EntityRecord& record = m_entities[entity.index];
    return record.alive && record.generation == entity.generation;
}

// ── Internal Helpers ────────────────────────────────────────────────────────

void Registry::ValidateEntity(Entity entity) const
{
    GEN_ASSERT(entity.index < m_entities.Size(), "Registry: entity index out of range");
    const EntityRecord& record = m_entities[entity.index];
    GEN_ASSERT(record.alive, "Registry: entity is not alive");
    GEN_ASSERT(record.generation == entity.generation, "Registry: stale entity handle");
}

u64 Registry::HashTypeIds(const TypeId* typeIds, u32 count) const
{
    // FNV-1a hash over the sorted TypeId array.
    u64 hash = 0xCBF29CE484222325ULL;
    for (u32 i = 0; i < count; ++i)
    {
        hash ^= static_cast<u64>(typeIds[i]);
        hash *= 0x100000001B3ULL;
    }
    return hash;
}

Archetype* Registry::GetOrCreateArchetype(const TypeId* typeIds, u32 count)
{
    u64 hash = HashTypeIds(typeIds, count);

    // Check if this archetype already exists.
    u32* existing = m_archetypeMap.Find(hash);
    if (existing != nullptr)
    {
        Archetype* candidate = m_archetypes[*existing];
        if (TypeIdSetsMatch(candidate, typeIds, count))
        {
            return candidate;
        }
    }

    for (usize i = 0; i < m_archetypes.Size(); ++i)
    {
        Archetype* archetype = m_archetypes[i];
        if (TypeIdSetsMatch(archetype, typeIds, count))
        {
            return archetype;
        }
    }

    // Collect ComponentInfo pointers for each TypeId.
    // We need a registry of ComponentInfo — use GetComponentInfo<T> is template-based,
    // but here we have runtime TypeIds. We need to store the infos.
    // The caller (AddComponent<T>) always ensures GetComponentInfo<T> is called first.
    // We look up from a stored mapping.

    // Build a temporary array of ComponentInfo pointers.
    // Since GetOrCreateArchetype is only called from template code paths that also
    // call GetComponentInfo<T>, the infos are already registered. We search existing
    // archetypes to find matching ComponentInfo pointers.

    // Strategy: maintain a global array of ComponentInfo* indexed by TypeId.
    // We'll use a small static array that gets populated by GetComponentInfo<T>.
    const ComponentInfo* infos[kMaxComponentsPerArchetype];
    for (u32 i = 0; i < count; ++i)
    {
        infos[i] = FindComponentInfo(typeIds[i]);
        GEN_ASSERT(infos[i] != nullptr, "Registry: unknown component TypeId — was GetComponentInfo<T> called?");
    }

    // Create the new archetype.
    u32 archId = m_nextArchId++;
    void* mem = m_allocator->Allocate(sizeof(Archetype), alignof(Archetype));
    GEN_ASSERT(mem != nullptr, "Registry: failed to allocate Archetype");
    Archetype* archetype = new (mem) Archetype(m_allocator, infos, count, archId);

    u32 archIndex = static_cast<u32>(m_archetypes.Size());
    m_archetypes.PushBack(archetype);
    if (existing == nullptr)
    {
        m_archetypeMap.Insert(hash, archIndex);
    }

    return archetype;
}

u32 Registry::BuildTypeIdSetAdd(const Archetype* current, TypeId addedType, TypeId* outIds) const
{
    u32 srcCount = current->GetTypeIdCount();
    const TypeId* srcIds = current->GetTypeIds();

    u32 outCount = 0;
    for (u32 i = 0; i < srcCount; ++i)
    {
        outIds[outCount++] = srcIds[i];
    }
    outIds[outCount++] = addedType;
    return outCount;
}

u32 Registry::BuildTypeIdSetRemove(const Archetype* current, TypeId removedType, TypeId* outIds) const
{
    u32 srcCount = current->GetTypeIdCount();
    const TypeId* srcIds = current->GetTypeIds();

    u32 outCount = 0;
    for (u32 i = 0; i < srcCount; ++i)
    {
        if (srcIds[i] != removedType)
        {
            outIds[outCount++] = srcIds[i];
        }
    }
    return outCount;
}

void Registry::HandleSwapBack(Entity swapped, Archetype* archetype, Archetype::EntityLocation newLoc)
{
    GEN_ASSERT(swapped.index < m_entities.Size(), "Registry: swapped entity index out of range");
    EntityRecord& swapRecord = m_entities[swapped.index];
    GEN_ASSERT(swapRecord.alive, "Registry: swapped entity is not alive");
    swapRecord.archetype = archetype;
    swapRecord.location = newLoc;
}

// ── Type-Erased Operations ──────────────────────────────────────────────────

void Registry::AddComponentRaw(Entity entity, TypeId typeId, const void* data, usize dataSize)
{
    ValidateEntity(entity);
    EntityRecord& record = m_entities[entity.index];
    const ComponentInfo* info = FindComponentInfo(typeId);
    GEN_ASSERT(info != nullptr, "AddComponentRaw: unknown component TypeId");
    GEN_ASSERT(data == nullptr || dataSize == info->size,
        "AddComponentRaw: payload size must match component size");

    // Build the new type set.
    TypeId newTypeIds[kMaxComponentsPerArchetype];
    u32 newCount = 0;

    if (record.archetype != nullptr)
    {
        GEN_ASSERT(!record.archetype->HasComponent(typeId), "Entity already has this component (raw)");
        newCount = BuildTypeIdSetAdd(record.archetype, typeId, newTypeIds);
    }
    else
    {
        newTypeIds[0] = typeId;
        newCount = 1;
    }

    // Sort.
    for (u32 i = 1; i < newCount; ++i)
    {
        TypeId tmp = newTypeIds[i];
        u32 j = i;
        while (j > 0 && newTypeIds[j - 1] > tmp)
        {
            newTypeIds[j] = newTypeIds[j - 1];
            --j;
        }
        newTypeIds[j] = tmp;
    }

    Archetype* newArchetype = GetOrCreateArchetype(newTypeIds, newCount);

    if (record.archetype != nullptr)
    {
        Archetype* oldArchetype = record.archetype;
        Archetype::EntityLocation oldLoc = record.location;

        Archetype::EntityLocation newLoc = newArchetype->MoveEntityFrom(entity, *oldArchetype, oldLoc);

        Entity swapped = oldArchetype->RemoveEntity(oldLoc);
        if (swapped.IsValid())
        {
            HandleSwapBack(swapped, oldArchetype, oldLoc);
        }

        record.archetype = newArchetype;
        record.location = newLoc;
    }
    else
    {
        Archetype::EntityLocation loc = newArchetype->AllocateEntity(entity);
        record.archetype = newArchetype;
        record.location = loc;
    }

    // Copy the provided data into the component slot.
    if (data != nullptr && dataSize > 0)
    {
        u32 colIdx = newArchetype->GetColumnIndex(typeId);
        GEN_ASSERT(colIdx != kInvalidIndex, "AddComponentRaw: column not found after transition");
        u8* base = static_cast<u8*>(newArchetype->GetComponentArray(record.location.chunkIndex, colIdx));
        u8* dst = base + info->size * record.location.row;
        info->destruct(dst, 1);
        info->copyConstruct(dst, data, 1);
    }
}

void Registry::RemoveComponentRaw(Entity entity, TypeId typeId)
{
    ValidateEntity(entity);
    EntityRecord& record = m_entities[entity.index];
    GEN_ASSERT(record.archetype != nullptr, "RemoveComponentRaw: entity has no components");
    GEN_ASSERT(record.archetype->HasComponent(typeId), "Entity does not have this component (raw)");

    Archetype* oldArchetype = record.archetype;
    Archetype::EntityLocation oldLoc = record.location;

    TypeId newTypeIds[kMaxComponentsPerArchetype];
    u32 newCount = BuildTypeIdSetRemove(oldArchetype, typeId, newTypeIds);

    if (newCount == 0)
    {
        Entity swapped = oldArchetype->RemoveEntity(oldLoc);
        if (swapped.IsValid())
        {
            HandleSwapBack(swapped, oldArchetype, oldLoc);
        }
        record.archetype = nullptr;
        record.location = {};
        return;
    }

    Archetype* newArchetype = GetOrCreateArchetype(newTypeIds, newCount);
    Archetype::EntityLocation newLoc = newArchetype->MoveEntityFrom(entity, *oldArchetype, oldLoc);

    Entity swapped = oldArchetype->RemoveEntity(oldLoc);
    if (swapped.IsValid())
    {
        HandleSwapBack(swapped, oldArchetype, oldLoc);
    }

    record.archetype = newArchetype;
    record.location = newLoc;
}

} // namespace Genesis::ECS
