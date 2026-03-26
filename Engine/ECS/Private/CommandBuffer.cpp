/// @file CommandBuffer.cpp
/// @brief Implementation of deferred ECS structural changes.

#include <Genesis/ECS/CommandBuffer.h>
#include <Genesis/ECS/Registry.h>

#include <Genesis/Core/Containers/Array.h>

#include <Genesis/Core/Math/MathCommon.h>

#include <cstring>

namespace Genesis::ECS
{

namespace
{

[[nodiscard]] bool IsDeferredEntity(Entity entity)
{
    return entity.index != kInvalidIndex && entity.generation == kDeferredEntityGeneration;
}

[[nodiscard]] Entity ResolveRecordedEntity(Entity recorded, const Array<Entity>& deferredEntities)
{
    if (!IsDeferredEntity(recorded))
    {
        return recorded;
    }

    GEN_ASSERT(recorded.index < deferredEntities.Size(), "CommandBuffer: deferred entity index out of range");
    return deferredEntities[recorded.index];
}

} // namespace

// ── Construction / Destruction ──────────────────────────────────────────────

CommandBuffer::CommandBuffer(Core::Memory::Allocator* allocator, usize initialCapacity)
    : m_allocator(allocator)
{
    GEN_ASSERT(allocator != nullptr, "CommandBuffer: null allocator");
    m_capacity = initialCapacity;
    if (m_capacity > 0)
    {
        m_buffer = static_cast<u8*>(m_allocator->Allocate(m_capacity, 16));
        GEN_ASSERT(m_buffer != nullptr, "CommandBuffer: allocation failed");
    }
}

CommandBuffer::~CommandBuffer()
{
    Clear();
    if (m_buffer)
    {
        m_allocator->Deallocate(m_buffer);
    }
}

// ── Command Recording ───────────────────────────────────────────────────────

Entity CommandBuffer::CreateEntity()
{
    CommandHeader header{};
    header.type             = CommandType::CreateEntity;
    header.entityIndex      = m_deferredEntityCounter;
    header.entityGeneration = 0;
    header.componentTypeId  = kInvalidTypeId;
    header.dataSize         = 0;
    header.dataAlignment    = 0;

    EnsureCapacity(sizeof(CommandHeader));
    WriteBytes(&header, sizeof(CommandHeader));
    ++m_commandCount;

    Entity placeholder;
    placeholder.index = m_deferredEntityCounter++;
    placeholder.generation = kDeferredEntityGeneration;
    return placeholder;
}

void CommandBuffer::DestroyEntity(Entity entity)
{
    CommandHeader header{};
    header.type             = CommandType::DestroyEntity;
    header.entityIndex      = entity.index;
    header.entityGeneration = entity.generation;
    header.componentTypeId  = kInvalidTypeId;
    header.dataSize         = 0;
    header.dataAlignment    = 0;

    EnsureCapacity(sizeof(CommandHeader));
    WriteBytes(&header, sizeof(CommandHeader));
    ++m_commandCount;
}

// ── Playback ────────────────────────────────────────────────────────────────

void CommandBuffer::Playback(Registry& registry)
{
    Array<Entity> deferredEntities(m_allocator);
    if (m_deferredEntityCounter > 0)
    {
        deferredEntities.Reserve(m_deferredEntityCounter);
    }

    usize readOffset = 0;
    while (readOffset < m_offset)
    {
        GEN_ASSERT(readOffset + sizeof(CommandHeader) <= m_offset, "CommandBuffer: truncated header");
        CommandHeader header;
        std::memcpy(&header, m_buffer + readOffset, sizeof(CommandHeader));
        readOffset += sizeof(CommandHeader);

        switch (header.type)
        {
            case CommandType::CreateEntity:
            {
                deferredEntities.PushBack(registry.CreateEntity());
                break;
            }
            case CommandType::DestroyEntity:
            {
                Entity target = ResolveRecordedEntity(
                    Entity{header.entityIndex, header.entityGeneration},
                    deferredEntities);
                if (registry.IsAlive(target))
                {
                    registry.DestroyEntity(target);
                }
                break;
            }
            case CommandType::AddComponent:
            {
                readOffset = AlignUp(readOffset, header.dataAlignment);
                GEN_ASSERT(readOffset + header.dataSize <= m_offset, "CommandBuffer: truncated data");

                Entity target = ResolveRecordedEntity(
                    Entity{header.entityIndex, header.entityGeneration},
                    deferredEntities);

                if (registry.IsAlive(target))
                {
                    const void* data = m_buffer + readOffset;
                    registry.AddComponentRaw(target, header.componentTypeId, data, header.dataSize);
                }

                readOffset += header.dataSize;
                break;
            }
            case CommandType::RemoveComponent:
            {
                Entity target = ResolveRecordedEntity(
                    Entity{header.entityIndex, header.entityGeneration},
                    deferredEntities);
                if (registry.IsAlive(target))
                {
                    registry.RemoveComponentRaw(target, header.componentTypeId);
                }
                break;
            }
        }
    }

    Clear();
}

void CommandBuffer::Clear()
{
    usize readOffset = 0;
    while (readOffset < m_offset)
    {
        GEN_ASSERT(readOffset + sizeof(CommandHeader) <= m_offset, "CommandBuffer: truncated header during clear");

        CommandHeader header;
        std::memcpy(&header, m_buffer + readOffset, sizeof(CommandHeader));
        readOffset += sizeof(CommandHeader);

        if (header.type == CommandType::AddComponent)
        {
            readOffset = AlignUp(readOffset, header.dataAlignment);
            GEN_ASSERT(readOffset + header.dataSize <= m_offset, "CommandBuffer: truncated payload during clear");

            const ComponentInfo* info = FindComponentInfo(header.componentTypeId);
            GEN_ASSERT(info != nullptr, "CommandBuffer: unknown component payload type during clear");
            info->destruct(m_buffer + readOffset, 1);
            readOffset += header.dataSize;
        }
    }

    m_offset = 0;
    m_commandCount = 0;
    m_deferredEntityCounter = 0;
}

// ── Internal Helpers ────────────────────────────────────────────────────────

void CommandBuffer::AlignWrite(usize alignment)
{
    if (alignment <= 1)
    {
        return;
    }

    const usize alignedOffset = AlignUp(m_offset, alignment);
    const usize padding = alignedOffset - m_offset;
    if (padding == 0)
    {
        return;
    }

    EnsureCapacity(padding);
    std::memset(m_buffer + m_offset, 0, padding);
    m_offset = alignedOffset;
}

void CommandBuffer::EnsureCapacity(usize needed)
{
    if (m_offset + needed <= m_capacity)
    {
        return;
    }

    usize newCapacity = (m_capacity == 0) ? 4096 : m_capacity * 2;
    while (newCapacity < m_offset + needed)
    {
        newCapacity *= 2;
    }

    u8* newBuffer = static_cast<u8*>(m_allocator->Allocate(newCapacity, 16));
    GEN_ASSERT(newBuffer != nullptr, "CommandBuffer: reallocation failed");

    if (m_buffer == nullptr || m_offset == 0)
    {
        if (m_buffer)
        {
            m_allocator->Deallocate(m_buffer);
        }

        m_buffer = newBuffer;
        m_capacity = newCapacity;
        return;
    }

    u8* oldBuffer = m_buffer;
    const usize oldOffset = m_offset;

    m_buffer = newBuffer;
    m_capacity = newCapacity;
    m_offset = 0;

    usize readOffset = 0;
    while (readOffset < oldOffset)
    {
        GEN_ASSERT(readOffset + sizeof(CommandHeader) <= oldOffset, "CommandBuffer: truncated header during reallocation");

        CommandHeader header;
        std::memcpy(&header, oldBuffer + readOffset, sizeof(CommandHeader));
        readOffset += sizeof(CommandHeader);

        WriteBytes(&header, sizeof(CommandHeader));

        if (header.type == CommandType::AddComponent)
        {
            readOffset = AlignUp(readOffset, header.dataAlignment);
            GEN_ASSERT(readOffset + header.dataSize <= oldOffset, "CommandBuffer: truncated payload during reallocation");

            const ComponentInfo* info = FindComponentInfo(header.componentTypeId);
            GEN_ASSERT(info != nullptr, "CommandBuffer: unknown component payload type during reallocation");

            AlignWrite(header.dataAlignment);
            info->moveConstruct(m_buffer + m_offset, oldBuffer + readOffset, 1);
            info->destruct(oldBuffer + readOffset, 1);
            m_offset += header.dataSize;
            readOffset += header.dataSize;
        }
    }

    m_allocator->Deallocate(oldBuffer);
}

void CommandBuffer::WriteBytes(const void* data, usize size)
{
    GEN_ASSERT(m_offset + size <= m_capacity, "CommandBuffer: buffer overflow");
    std::memcpy(m_buffer + m_offset, data, size);
    m_offset += size;
}

} // namespace Genesis::ECS
