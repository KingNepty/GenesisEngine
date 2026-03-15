#pragma once

/// @file Registry.h
/// @brief Central entity and component management for the Genesis ECS.
/// @details The Registry owns all entities and their component data. It manages
///          entity creation/destruction, component addition/removal, and archetype
///          transitions. Archetype selection is automatic based on the set of
///          components attached to an entity.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Memory/Allocator.h>
#include <Genesis/Core/Containers/Array.h>
#include <Genesis/Core/Containers/HashMap.h>
#include <Genesis/ECS/Entity.h>
#include <Genesis/ECS/ComponentInfo.h>
#include <Genesis/ECS/Archetype.h>

namespace Genesis::ECS
{

/// @brief Central entity and component management.
///
/// The Registry is the primary interface for ECS operations:
/// - Create/destroy entities.
/// - Add/remove/get components (triggers archetype transitions).
/// - Iterate entities by component signature (via Query).
///
/// Archetype assignment is transparent: adding/removing components automatically
/// moves the entity to the correct archetype. Component data is stored in SoA
/// chunks within archetypes for cache efficiency.
///
/// @note Not thread-safe. Use CommandBuffer for deferred multi-threaded access.
class Registry
{
public:
    /// @brief Per-entity record mapping entity index to archetype + location.
    struct EntityRecord
    {
        Archetype*                archetype = nullptr;
        Archetype::EntityLocation location  = {};
        u32                       generation = 0;
        bool                      alive      = false;
    };

    // ── Construction / Destruction ──────────────────────────────────────────

    /// @brief Constructs a Registry backed by the given allocator.
    /// @param allocator Allocator for all internal storage. Must outlive the Registry.
    explicit Registry(Core::Memory::Allocator* allocator);

    /// @brief Destructs the Registry, freeing all archetypes and entity storage.
    ~Registry();

    // Non-copyable, non-movable
    Registry(const Registry&) = delete;
    Registry& operator=(const Registry&) = delete;
    Registry(Registry&&) = delete;
    Registry& operator=(Registry&&) = delete;

    // ── Entity Lifecycle ────────────────────────────────────────────────────

    /// @brief Creates a new entity with no components.
    /// @return The newly created entity.
    [[nodiscard]] Entity CreateEntity();

    /// @brief Destroys an entity and removes it from its archetype.
    /// @param entity The entity to destroy. Must be alive.
    void DestroyEntity(Entity entity);

    /// @brief Returns true if the entity is alive (valid generation, not destroyed).
    [[nodiscard]] bool IsAlive(Entity entity) const;

    /// @brief Returns the number of currently alive entities.
    [[nodiscard]] u32 GetEntityCount() const { return m_aliveCount; }

    // ── Component Management ────────────────────────────────────────────────

    /// @brief Adds a component of type T to the entity.
    ///        Triggers an archetype transition. Returns a reference to the new component.
    /// @tparam T The component type. Must not already be present on this entity.
    /// @param entity The target entity. Must be alive.
    /// @return Reference to the newly added, default-constructed component.
    template<typename T>
    T& AddComponent(Entity entity);

    /// @brief Adds a component of type T to the entity with an initial value.
    /// @tparam T The component type.
    /// @param entity The target entity. Must be alive.
    /// @param value Initial component value (copy-constructed).
    /// @return Reference to the stored component.
    template<typename T>
    T& AddComponent(Entity entity, const T& value);

    /// @brief Removes a component of type T from the entity.
    ///        Triggers an archetype transition.
    /// @tparam T The component type. Must be present on this entity.
    /// @param entity The target entity. Must be alive.
    template<typename T>
    void RemoveComponent(Entity entity);

    /// @brief Returns true if the entity has a component of type T.
    /// @tparam T The component type.
    /// @param entity The target entity. Must be alive.
    template<typename T>
    [[nodiscard]] bool HasComponent(Entity entity) const;

    /// @brief Returns a reference to the entity's component of type T.
    /// @tparam T The component type. Must be present.
    /// @param entity The target entity. Must be alive.
    template<typename T>
    [[nodiscard]] T& GetComponent(Entity entity);

    /// @brief Returns a const reference to the entity's component of type T.
    template<typename T>
    [[nodiscard]] const T& GetComponent(Entity entity) const;

    /// @brief Returns a pointer to the entity's component of type T, or nullptr.
    template<typename T>
    [[nodiscard]] T* TryGetComponent(Entity entity);

    /// @brief Returns a const pointer to the entity's component of type T, or nullptr.
    template<typename T>
    [[nodiscard]] const T* TryGetComponent(Entity entity) const;

    // ── Type-Erased Operations (for CommandBuffer playback) ─────────────────

    /// @brief Adds a component by TypeId with raw data (type-erased).
    /// @param entity The target entity.
    /// @param typeId Component TypeId.
    /// @param data Pointer to component data to copy (may be nullptr for default-construct).
    /// @param dataSize Size of the component data.
    void AddComponentRaw(Entity entity, TypeId typeId, const void* data, usize dataSize);

    /// @brief Removes a component by TypeId (type-erased).
    /// @param entity The target entity.
    /// @param typeId Component TypeId.
    void RemoveComponentRaw(Entity entity, TypeId typeId);

    // ── Archetype Queries (used by Query) ───────────────────────────────────

    /// @brief Returns the array of all archetypes.
    [[nodiscard]] const Array<Archetype*>& GetArchetypes() const { return m_archetypes; }

    /// @brief Returns the allocator used by this registry.
    [[nodiscard]] Core::Memory::Allocator* GetAllocator() const { return m_allocator; }

private:
    // ── Internal Helpers ────────────────────────────────────────────────────

    /// @brief Validates that an entity is alive. Asserts on failure.
    void ValidateEntity(Entity entity) const;

    /// @brief Gets or creates the archetype for the given sorted set of TypeIds.
    /// @param typeIds Sorted array of component TypeIds.
    /// @param count Number of TypeIds.
    /// @return Pointer to the (possibly new) archetype.
    Archetype* GetOrCreateArchetype(const TypeId* typeIds, u32 count);

    /// @brief Computes the archetype hash for a sorted TypeId array.
    [[nodiscard]] u64 HashTypeIds(const TypeId* typeIds, u32 count) const;

    /// @brief Builds a new TypeId set from an existing archetype + an added type.
    /// @return The new count.
    u32 BuildTypeIdSetAdd(const Archetype* current, TypeId addedType, TypeId* outIds) const;

    /// @brief Builds a new TypeId set from an existing archetype - a removed type.
    /// @return The new count.
    u32 BuildTypeIdSetRemove(const Archetype* current, TypeId removedType, TypeId* outIds) const;

    /// @brief Updates the EntityRecord for a swapped entity after a swap-back removal.
    void HandleSwapBack(Entity swapped, Archetype* archetype, Archetype::EntityLocation newLoc);

    Core::Memory::Allocator* m_allocator   = nullptr;
    Array<EntityRecord>      m_entities;          ///< Indexed by Entity::index.
    Array<u32>               m_freeIndices;        ///< Recycled entity indices.
    Array<Archetype*>        m_archetypes;         ///< All archetypes.
    HashMap<u64, u32>        m_archetypeMap;        ///< Hash(TypeIds) → archetype index.
    u32                      m_aliveCount  = 0;
    u32                      m_nextArchId  = 0;
};

// ══════════════════════════════════════════════════════════════════════════════
// Template implementations (must be in header for template instantiation)
// ══════════════════════════════════════════════════════════════════════════════

template<typename T>
T& Registry::AddComponent(Entity entity)
{
    ValidateEntity(entity);
    EntityRecord& record = m_entities[entity.index];

    // Ensure ComponentInfo<T> is registered in the global table.
    (void)GetComponentInfo<T>();

    TypeId tid = GetTypeId<T>();

    // Build the new type set (current types + T).
    TypeId newTypeIds[kMaxComponentsPerArchetype];
    u32 newCount = 0;

    if (record.archetype != nullptr)
    {
        GEN_ASSERT(!record.archetype->HasComponent(tid), "Entity already has this component");
        newCount = BuildTypeIdSetAdd(record.archetype, tid, newTypeIds);
    }
    else
    {
        newTypeIds[0] = tid;
        newCount = 1;
    }

    // Sort the TypeId array.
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
        // Move entity from old archetype to new one.
        Archetype* oldArchetype = record.archetype;
        Archetype::EntityLocation oldLoc = record.location;

        Archetype::EntityLocation newLoc = newArchetype->MoveEntityFrom(entity, *oldArchetype, oldLoc);

        // Remove from old archetype (swap-back).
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
        // Entity has no archetype yet — just allocate.
        Archetype::EntityLocation loc = newArchetype->AllocateEntity(entity);
        record.archetype = newArchetype;
        record.location = loc;
    }

    // Return a reference to the newly added component.
    u32 colIdx = newArchetype->GetColumnIndex(tid);
    GEN_ASSERT(colIdx != kInvalidIndex, "AddComponent: column not found after transition");
    u8* base = static_cast<u8*>(newArchetype->GetComponentArray(record.location.chunkIndex, colIdx));
    return *reinterpret_cast<T*>(base + sizeof(T) * record.location.row);
}

template<typename T>
T& Registry::AddComponent(Entity entity, const T& value)
{
    T& comp = AddComponent<T>(entity);
    comp = value;
    return comp;
}

template<typename T>
void Registry::RemoveComponent(Entity entity)
{
    ValidateEntity(entity);
    EntityRecord& record = m_entities[entity.index];
    GEN_ASSERT(record.archetype != nullptr, "RemoveComponent: entity has no components");

    TypeId tid = GetTypeId<T>();
    GEN_ASSERT(record.archetype->HasComponent(tid), "Entity does not have this component");

    Archetype* oldArchetype = record.archetype;
    Archetype::EntityLocation oldLoc = record.location;

    // Build the new type set (current types - T).
    TypeId newTypeIds[kMaxComponentsPerArchetype];
    u32 newCount = BuildTypeIdSetRemove(oldArchetype, tid, newTypeIds);

    if (newCount == 0)
    {
        // Entity will have no components — remove from archetype entirely.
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

    // Move entity to new archetype.
    Archetype::EntityLocation newLoc = newArchetype->MoveEntityFrom(entity, *oldArchetype, oldLoc);

    // Remove from old archetype.
    Entity swapped = oldArchetype->RemoveEntity(oldLoc);
    if (swapped.IsValid())
    {
        HandleSwapBack(swapped, oldArchetype, oldLoc);
    }

    record.archetype = newArchetype;
    record.location = newLoc;
}

template<typename T>
bool Registry::HasComponent(Entity entity) const
{
    GEN_ASSERT(entity.index < m_entities.Size(), "HasComponent: invalid entity index");
    const EntityRecord& record = m_entities[entity.index];
    if (!record.alive || record.generation != entity.generation)
    {
        return false;
    }
    if (record.archetype == nullptr)
    {
        return false;
    }
    return record.archetype->HasComponent(GetTypeId<T>());
}

template<typename T>
T& Registry::GetComponent(Entity entity)
{
    ValidateEntity(entity);
    const EntityRecord& record = m_entities[entity.index];
    GEN_ASSERT(record.archetype != nullptr, "GetComponent: entity has no components");

    TypeId tid = GetTypeId<T>();
    u32 colIdx = record.archetype->GetColumnIndex(tid);
    GEN_ASSERT(colIdx != kInvalidIndex, "GetComponent: entity does not have this component");

    u8* base = static_cast<u8*>(record.archetype->GetComponentArray(record.location.chunkIndex, colIdx));
    return *reinterpret_cast<T*>(base + sizeof(T) * record.location.row);
}

template<typename T>
const T& Registry::GetComponent(Entity entity) const
{
    GEN_ASSERT(entity.index < m_entities.Size(), "GetComponent: invalid entity index");
    const EntityRecord& record = m_entities[entity.index];
    GEN_ASSERT(record.alive && record.generation == entity.generation, "GetComponent: stale entity");
    GEN_ASSERT(record.archetype != nullptr, "GetComponent: entity has no components");

    TypeId tid = GetTypeId<T>();
    u32 colIdx = record.archetype->GetColumnIndex(tid);
    GEN_ASSERT(colIdx != kInvalidIndex, "GetComponent: entity does not have this component");

    const u8* base = static_cast<const u8*>(record.archetype->GetComponentArray(record.location.chunkIndex, colIdx));
    return *reinterpret_cast<const T*>(base + sizeof(T) * record.location.row);
}

template<typename T>
T* Registry::TryGetComponent(Entity entity)
{
    if (entity.index >= m_entities.Size())
    {
        return nullptr;
    }
    const EntityRecord& record = m_entities[entity.index];
    if (!record.alive || record.generation != entity.generation || record.archetype == nullptr)
    {
        return nullptr;
    }

    TypeId tid = GetTypeId<T>();
    u32 colIdx = record.archetype->GetColumnIndex(tid);
    if (colIdx == kInvalidIndex)
    {
        return nullptr;
    }

    u8* base = static_cast<u8*>(record.archetype->GetComponentArray(record.location.chunkIndex, colIdx));
    return reinterpret_cast<T*>(base + sizeof(T) * record.location.row);
}

template<typename T>
const T* Registry::TryGetComponent(Entity entity) const
{
    if (entity.index >= m_entities.Size())
    {
        return nullptr;
    }
    const EntityRecord& record = m_entities[entity.index];
    if (!record.alive || record.generation != entity.generation || record.archetype == nullptr)
    {
        return nullptr;
    }

    TypeId tid = GetTypeId<T>();
    u32 colIdx = record.archetype->GetColumnIndex(tid);
    if (colIdx == kInvalidIndex)
    {
        return nullptr;
    }

    const u8* base = static_cast<const u8*>(record.archetype->GetComponentArray(record.location.chunkIndex, colIdx));
    return reinterpret_cast<const T*>(base + sizeof(T) * record.location.row);
}

} // namespace Genesis::ECS
