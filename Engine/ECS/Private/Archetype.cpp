/// @file Archetype.cpp
/// @brief Implementation of archetype-based SoA chunk storage.

#include <Genesis/ECS/Archetype.h>

#include <Genesis/Core/Math/MathCommon.h>

#include <algorithm>
#include <cstring>

namespace Genesis::ECS
{

// ── Construction / Destruction ──────────────────────────────────────────────

Archetype::Archetype(
    Core::Memory::Allocator* allocator,
    const ComponentInfo* const* infos,
    usize infoCount,
    u32 archetypeId)
    : m_allocator(allocator)
    , m_archetypeId(archetypeId)
    , m_columnCount(static_cast<u32>(infoCount))
    , m_chunks(allocator)
{
    GEN_ASSERT(allocator != nullptr, "Archetype: null allocator");
    GEN_ASSERT(infoCount <= kMaxComponentsPerArchetype, "Archetype: too many components");
    GEN_ASSERT(infoCount > 0, "Archetype: must have at least one component type");

    // Fill column descriptors from the provided ComponentInfo pointers.
    for (usize i = 0; i < infoCount; ++i)
    {
        GEN_ASSERT(infos[i] != nullptr, "Archetype: null ComponentInfo");
        m_columns[i].typeId    = infos[i]->typeId;
        m_columns[i].size      = infos[i]->size;
        m_columns[i].alignment = infos[i]->alignment;
        m_columns[i].info      = infos[i];
        m_typeIds[i]           = infos[i]->typeId;
    }

    // Sort columns by TypeId for deterministic layout and fast binary search.
    for (u32 i = 1; i < m_columnCount; ++i)
    {
        ComponentColumn tmpCol = m_columns[i];
        TypeId tmpId = m_typeIds[i];
        u32 j = i;
        while (j > 0 && m_typeIds[j - 1] > tmpId)
        {
            m_columns[j] = m_columns[j - 1];
            m_typeIds[j] = m_typeIds[j - 1];
            --j;
        }
        m_columns[j] = tmpCol;
        m_typeIds[j] = tmpId;
    }

    ComputeLayout();
}

Archetype::~Archetype()
{
    // Destruct all active entities in all chunks.
    for (usize ci = 0; ci < m_chunks.Size(); ++ci)
    {
        Chunk& chunk = m_chunks[ci];
        for (u32 row = 0; row < chunk.count; ++row)
        {
            DestructRow(static_cast<u32>(ci), row);
        }
        if (chunk.data)
        {
            m_allocator->Deallocate(chunk.data);
            chunk.data = nullptr;
        }
    }
}

// ── Layout Computation ──────────────────────────────────────────────────────

void Archetype::ComputeLayout()
{
    // Chunk layout:
    //   [Entity array] [Component0 array] [Component1 array] ...
    // We need to figure out how many entities fit per chunk given the component sizes.

    // Calculate bytes per entity: sizeof(Entity) + sum of component sizes + alignment padding.
    usize bytesPerEntity = sizeof(Entity); // Entity array at the start.
    for (u32 i = 0; i < m_columnCount; ++i)
    {
        bytesPerEntity += m_columns[i].size;
    }

    // Rough entity count (without alignment padding between arrays).
    if (bytesPerEntity == 0)
    {
        m_entitiesPerChunk = static_cast<u32>(kChunkSize / sizeof(Entity));
    }
    else
    {
        m_entitiesPerChunk = static_cast<u32>(kChunkSize / bytesPerEntity);
    }

    // Ensure at least 1 entity per chunk.
    if (m_entitiesPerChunk == 0)
    {
        m_entitiesPerChunk = 1;
    }

    // Now compute exact offsets for each column given the entity count.
    // Entity array starts at offset 0.
    usize currentOffset = AlignUp(sizeof(Entity) * m_entitiesPerChunk, alignof(Entity));

    for (u32 i = 0; i < m_columnCount; ++i)
    {
        usize alignment = m_columns[i].alignment;
        currentOffset = AlignUp(currentOffset, alignment);
        m_columns[i].offset = currentOffset;
        currentOffset += m_columns[i].size * m_entitiesPerChunk;
    }

    // If the layout exceeds kChunkSize, reduce entity count and re-compute.
    while (currentOffset > kChunkSize && m_entitiesPerChunk > 1)
    {
        --m_entitiesPerChunk;
        currentOffset = AlignUp(sizeof(Entity) * m_entitiesPerChunk, alignof(Entity));
        for (u32 i = 0; i < m_columnCount; ++i)
        {
            usize alignment = m_columns[i].alignment;
            currentOffset = AlignUp(currentOffset, alignment);
            m_columns[i].offset = currentOffset;
            currentOffset += m_columns[i].size * m_entitiesPerChunk;
        }
    }
}

// ── Component Access ────────────────────────────────────────────────────────

bool Archetype::HasComponent(TypeId typeId) const
{
    return GetColumnIndex(typeId) != kInvalidIndex;
}

u32 Archetype::GetColumnIndex(TypeId typeId) const
{
    // Binary search on sorted m_typeIds.
    u32 lo = 0;
    u32 hi = m_columnCount;
    while (lo < hi)
    {
        u32 mid = lo + (hi - lo) / 2;
        if (m_typeIds[mid] < typeId)
        {
            lo = mid + 1;
        }
        else if (m_typeIds[mid] > typeId)
        {
            hi = mid;
        }
        else
        {
            return mid;
        }
    }
    return kInvalidIndex;
}

void* Archetype::GetComponentArray(u32 chunkIndex, u32 columnIndex)
{
    GEN_ASSERT(chunkIndex < m_chunks.Size(), "Archetype: chunk index out of range");
    GEN_ASSERT(columnIndex < m_columnCount, "Archetype: column index out of range");
    return m_chunks[chunkIndex].data + m_columns[columnIndex].offset;
}

const void* Archetype::GetComponentArray(u32 chunkIndex, u32 columnIndex) const
{
    GEN_ASSERT(chunkIndex < m_chunks.Size(), "Archetype: chunk index out of range");
    GEN_ASSERT(columnIndex < m_columnCount, "Archetype: column index out of range");
    return m_chunks[chunkIndex].data + m_columns[columnIndex].offset;
}

Entity* Archetype::GetEntityArray(u32 chunkIndex)
{
    GEN_ASSERT(chunkIndex < m_chunks.Size(), "Archetype: chunk index out of range");
    return reinterpret_cast<Entity*>(m_chunks[chunkIndex].data + GetEntityArrayOffset());
}

const Entity* Archetype::GetEntityArray(u32 chunkIndex) const
{
    GEN_ASSERT(chunkIndex < m_chunks.Size(), "Archetype: chunk index out of range");
    return reinterpret_cast<const Entity*>(m_chunks[chunkIndex].data + GetEntityArrayOffset());
}

// ── Entity Management ───────────────────────────────────────────────────────

Archetype::EntityLocation Archetype::AllocateEntity(Entity entity)
{
    // Find a chunk with space, or allocate a new one.
    u32 chunkIdx = kInvalidIndex;
    for (usize ci = 0; ci < m_chunks.Size(); ++ci)
    {
        if (m_chunks[ci].count < m_chunks[ci].capacity)
        {
            chunkIdx = static_cast<u32>(ci);
            break;
        }
    }

    if (chunkIdx == kInvalidIndex)
    {
        chunkIdx = AllocateChunk();
    }

    Chunk& chunk = m_chunks[chunkIdx];
    u32 row = chunk.count;

    // Write entity into the entity array.
    Entity* entities = GetEntityArray(chunkIdx);
    entities[row] = entity;

    // Default-construct all component columns for this row.
    ConstructRow(chunkIdx, row);

    ++chunk.count;
    ++m_entityCount;

    return EntityLocation{chunkIdx, row};
}

Entity Archetype::RemoveEntity(EntityLocation location)
{
    GEN_ASSERT(location.chunkIndex < m_chunks.Size(), "Archetype::RemoveEntity: invalid chunk");
    Chunk& chunk = m_chunks[location.chunkIndex];
    GEN_ASSERT(location.row < chunk.count, "Archetype::RemoveEntity: invalid row");

    u32 lastRow = chunk.count - 1;
    Entity swappedEntity = Entity::Invalid();

    if (location.row != lastRow)
    {
        // Swap the last entity into the removed slot.
        Entity* entities = GetEntityArray(location.chunkIndex);
        swappedEntity = entities[lastRow];
        entities[location.row] = swappedEntity;

        // Move component data: last row → removed row.
        for (u32 col = 0; col < m_columnCount; ++col)
        {
            u8* base = static_cast<u8*>(GetComponentArray(location.chunkIndex, col));
            usize compSize = m_columns[col].size;
            u8* dst = base + compSize * location.row;
            u8* src = base + compSize * lastRow;

            // Destruct dst, move-construct from src, destruct src.
            m_columns[col].info->destruct(dst, 1);
            m_columns[col].info->moveConstruct(dst, src, 1);
        }
    }

    // Destruct the last row (now either moved-from or the sole element).
    DestructRow(location.chunkIndex, lastRow);

    --chunk.count;
    --m_entityCount;

    return swappedEntity;
}

Archetype::EntityLocation Archetype::MoveEntityFrom(
    Entity entity,
    Archetype& srcArchetype,
    EntityLocation srcLocation)
{
    // Allocate a new slot in this archetype.
    EntityLocation dstLocation = AllocateEntity(entity);

    // For each column in this archetype, check if the source has the same component.
    // If yes: move-construct from source. If no: it was already default-constructed.
    for (u32 dstCol = 0; dstCol < m_columnCount; ++dstCol)
    {
        TypeId tid = m_typeIds[dstCol];
        u32 srcCol = srcArchetype.GetColumnIndex(tid);
        if (srcCol != kInvalidIndex)
        {
            // Destruct the default-constructed value, then move-construct from source.
            u8* dstBase = static_cast<u8*>(GetComponentArray(dstLocation.chunkIndex, dstCol));
            u8* dstPtr = dstBase + m_columns[dstCol].size * dstLocation.row;

            u8* srcBase = static_cast<u8*>(srcArchetype.GetComponentArray(srcLocation.chunkIndex, srcCol));
            u8* srcPtr = srcBase + srcArchetype.m_columns[srcCol].size * srcLocation.row;

            m_columns[dstCol].info->destruct(dstPtr, 1);
            m_columns[dstCol].info->moveConstruct(dstPtr, srcPtr, 1);
        }
    }

    return dstLocation;
}

// ── Internal Helpers ────────────────────────────────────────────────────────

u32 Archetype::AllocateChunk()
{
    Chunk chunk;
    chunk.data = static_cast<u8*>(m_allocator->Allocate(kChunkSize, 64));
    GEN_ASSERT(chunk.data != nullptr, "Archetype: failed to allocate chunk");
    std::memset(chunk.data, 0, kChunkSize);
    chunk.count = 0;
    chunk.capacity = m_entitiesPerChunk;
    m_chunks.PushBack(chunk);
    return static_cast<u32>(m_chunks.Size() - 1);
}

void Archetype::FreeChunk(u32 chunkIndex)
{
    GEN_ASSERT(chunkIndex < m_chunks.Size(), "Archetype: chunk index out of range");
    Chunk& chunk = m_chunks[chunkIndex];
    for (u32 row = 0; row < chunk.count; ++row)
    {
        DestructRow(chunkIndex, row);
    }
    m_allocator->Deallocate(chunk.data);
    chunk.data = nullptr;
    chunk.count = 0;
    chunk.capacity = 0;
}

void Archetype::ConstructRow(u32 chunkIndex, u32 row)
{
    for (u32 col = 0; col < m_columnCount; ++col)
    {
        u8* base = static_cast<u8*>(GetComponentArray(chunkIndex, col));
        u8* ptr = base + m_columns[col].size * row;
        m_columns[col].info->construct(ptr, 1);
    }
}

void Archetype::DestructRow(u32 chunkIndex, u32 row)
{
    for (u32 col = 0; col < m_columnCount; ++col)
    {
        u8* base = static_cast<u8*>(GetComponentArray(chunkIndex, col));
        u8* ptr = base + m_columns[col].size * row;
        m_columns[col].info->destruct(ptr, 1);
    }
}

void Archetype::MoveConstructRow(u32 dstChunk, u32 dstRow, void* const* srcPtrs)
{
    for (u32 col = 0; col < m_columnCount; ++col)
    {
        u8* base = static_cast<u8*>(GetComponentArray(dstChunk, col));
        u8* dstPtr = base + m_columns[col].size * dstRow;
        m_columns[col].info->moveConstruct(dstPtr, srcPtrs[col], 1);
    }
}

} // namespace Genesis::ECS
