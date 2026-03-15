#pragma once

/// @file Archetype.h
/// @brief Archetype-based SoA chunk storage for the Genesis ECS.
/// @details An Archetype represents a unique combination of component types.
///          Components are stored in Structure-of-Arrays layout within fixed-size
///          16KB chunks for L1 cache efficiency. Each chunk holds a fixed number
///          of entities determined by the component sizes. Chunks are allocated
///          from an explicit Allocator*.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Memory/Allocator.h>
#include <Genesis/Core/Containers/Array.h>
#include <Genesis/ECS/Entity.h>
#include <Genesis/ECS/ComponentInfo.h>

#include <cstring>

namespace Genesis::ECS
{

/// @brief Size of each archetype storage chunk in bytes (fits L1 cache).
constexpr usize kChunkSize = 16 * 1024; // 16KB

/// @brief Maximum number of component types per archetype.
constexpr usize kMaxComponentsPerArchetype = 32;

/// @brief A unique combination of component types stored in SoA chunk layout.
///
/// Each Archetype manages a list of fixed-size chunks. Within each chunk,
/// component data is laid out in SoA fashion: all Transform values contiguous,
/// then all Velocity values contiguous, etc. Entities in the chunk are tracked
/// via a parallel Entity array in the chunk header area.
///
/// Chunks have a fixed capacity determined by the set of components. When all
/// chunks are full, a new one is allocated. Removal uses swap-back to keep
/// chunks densely packed.
///
/// @note Not thread-safe. Structural modifications go through CommandBuffer.
class Archetype
{
public:
    /// @brief Describes the layout of one component within a chunk.
    struct ComponentColumn
    {
        TypeId typeId    = kInvalidTypeId; ///< Component type identifier.
        usize  size      = 0;             ///< sizeof(Component).
        usize  alignment = 0;             ///< alignof(Component).
        usize  offset    = 0;             ///< Byte offset within the chunk data region.
        const ComponentInfo* info = nullptr; ///< Full type-erased descriptor.
    };

    /// @brief A fixed-size block of memory holding SoA component data.
    struct Chunk
    {
        u8*   data     = nullptr;  ///< Raw chunk memory (kChunkSize bytes).
        u32   count    = 0;        ///< Number of active entities in this chunk.
        u32   capacity = 0;        ///< Max entities this chunk can hold.
    };

    /// @brief Identifies an entity's location: which chunk and which row.
    struct EntityLocation
    {
        u32 chunkIndex = kInvalidIndex; ///< Index into the chunk array.
        u32 row        = kInvalidIndex; ///< Row within that chunk.
    };

    // ── Construction / Destruction ──────────────────────────────────────────

    /// @brief Constructs an Archetype for the given set of component types.
    /// @param allocator Allocator for chunk memory and internal arrays.
    /// @param infos Array of ComponentInfo descriptors (one per component type).
    /// @param infoCount Number of component types.
    /// @param archetypeId Unique identifier assigned by the Registry.
    Archetype(
        Core::Memory::Allocator* allocator,
        const ComponentInfo* const* infos,
        usize infoCount,
        u32 archetypeId
    );

    /// @brief Destructs all entities/components and frees all chunks.
    ~Archetype();

    // Non-copyable, non-movable
    Archetype(const Archetype&) = delete;
    Archetype& operator=(const Archetype&) = delete;
    Archetype(Archetype&&) = delete;
    Archetype& operator=(Archetype&&) = delete;

    // ── Info ────────────────────────────────────────────────────────────────

    /// @brief Returns the unique archetype identifier.
    [[nodiscard]] u32 GetId() const { return m_archetypeId; }

    /// @brief Returns the number of component columns.
    [[nodiscard]] u32 GetColumnCount() const { return m_columnCount; }

    /// @brief Returns the component columns array.
    [[nodiscard]] const ComponentColumn* GetColumns() const { return m_columns; }

    /// @brief Returns the total number of entities across all chunks.
    [[nodiscard]] u32 GetEntityCount() const { return m_entityCount; }

    /// @brief Returns the number of allocated chunks.
    [[nodiscard]] u32 GetChunkCount() const { return static_cast<u32>(m_chunks.Size()); }

    /// @brief Returns a chunk by index.
    [[nodiscard]] const Chunk& GetChunk(u32 index) const { return m_chunks[index]; }

    /// @brief Returns the entity capacity per chunk.
    [[nodiscard]] u32 GetEntitiesPerChunk() const { return m_entitiesPerChunk; }

    /// @brief Returns the type ID array (sorted).
    [[nodiscard]] const TypeId* GetTypeIds() const { return m_typeIds; }

    /// @brief Returns the number of type IDs.
    [[nodiscard]] u32 GetTypeIdCount() const { return m_columnCount; }

    // ── Component Access ────────────────────────────────────────────────────

    /// @brief Returns true if this archetype contains the given component type.
    [[nodiscard]] bool HasComponent(TypeId typeId) const;

    /// @brief Returns the column index for a given type ID, or kInvalidIndex if absent.
    [[nodiscard]] u32 GetColumnIndex(TypeId typeId) const;

    /// @brief Returns a typed pointer to the component data for a given chunk and column.
    /// @param chunkIndex Index of the chunk.
    /// @param columnIndex Index of the component column.
    /// @return Pointer to the first element of that column in the specified chunk.
    [[nodiscard]] void* GetComponentArray(u32 chunkIndex, u32 columnIndex);
    [[nodiscard]] const void* GetComponentArray(u32 chunkIndex, u32 columnIndex) const;

    /// @brief Returns the Entity array for a given chunk.
    /// @param chunkIndex Index of the chunk.
    [[nodiscard]] Entity* GetEntityArray(u32 chunkIndex);
    [[nodiscard]] const Entity* GetEntityArray(u32 chunkIndex) const;

    // ── Entity Management ───────────────────────────────────────────────────

    /// @brief Allocates a slot for a new entity. Returns its location.
    /// @param entity The entity to insert.
    /// @return Location (chunk + row) of the new slot. Component data is default-constructed.
    [[nodiscard]] EntityLocation AllocateEntity(Entity entity);

    /// @brief Removes an entity at the given location (swap-back). Returns the
    ///        entity that was swapped into this location (or Entity::Invalid if none).
    /// @param location The location of the entity to remove.
    /// @return The entity that was moved into the vacated slot, or Invalid if it was the last.
    Entity RemoveEntity(EntityLocation location);

    /// @brief Moves an entity's component data from another archetype into this one.
    ///        Shared components are move-constructed; new components are default-constructed.
    /// @param entity The entity being moved.
    /// @param srcArchetype The source archetype.
    /// @param srcLocation The source location.
    /// @return The new location in this archetype.
    [[nodiscard]] EntityLocation MoveEntityFrom(
        Entity entity,
        Archetype& srcArchetype,
        EntityLocation srcLocation
    );

private:
    // ── Internal Helpers ────────────────────────────────────────────────────

    /// @brief Computes the SoA layout offsets for each component within a chunk.
    void ComputeLayout();

    /// @brief Allocates a new chunk and appends it to the chunk list.
    /// @return Index of the newly allocated chunk.
    u32 AllocateChunk();

    /// @brief Frees a chunk's memory and destructs its contents.
    void FreeChunk(u32 chunkIndex);

    /// @brief Returns the byte offset of the Entity array within a chunk.
    [[nodiscard]] usize GetEntityArrayOffset() const { return 0; }

    /// @brief Default-constructs all component columns for a given row.
    void ConstructRow(u32 chunkIndex, u32 row);

    /// @brief Destructs all component columns for a given row.
    void DestructRow(u32 chunkIndex, u32 row);

    /// @brief Move-constructs a single row from src to dst (different chunks/archetypes).
    void MoveConstructRow(u32 dstChunk, u32 dstRow, void* const* srcPtrs);

    Core::Memory::Allocator* m_allocator     = nullptr;
    u32                      m_archetypeId   = kInvalidIndex;
    u32                      m_entityCount   = 0;
    u32                      m_entitiesPerChunk = 0;
    u32                      m_columnCount   = 0;

    /// @brief SoA column descriptors (sorted by TypeId).
    ComponentColumn m_columns[kMaxComponentsPerArchetype] = {};

    /// @brief Sorted TypeId array for fast lookup / archetype matching.
    TypeId m_typeIds[kMaxComponentsPerArchetype] = {};

    /// @brief Allocated chunks.
    Array<Chunk> m_chunks;
};

} // namespace Genesis::ECS
