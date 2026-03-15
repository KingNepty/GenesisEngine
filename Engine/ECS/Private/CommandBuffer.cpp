/// @file CommandBuffer.cpp
/// @brief Implementation of deferred ECS structural changes.

#include <Genesis/ECS/CommandBuffer.h>
#include <Genesis/ECS/Registry.h>

#include <Genesis/Core/Math/MathCommon.h>

#include <cstring>

namespace Genesis::ECS
{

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
    placeholder.generation = 0;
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
    // Map deferred entity indices to real entities.
    // Use a simple inline array — deferred creates are typically small.
    // Max 4096 deferred creates per buffer (should be plenty).
    constexpr u32 kMaxDeferredEntities = 4096;
    Entity deferredEntities[kMaxDeferredEntities];
    u32 deferredCount = 0;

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
                Entity newEntity = registry.CreateEntity();
                GEN_ASSERT(deferredCount < kMaxDeferredEntities, "CommandBuffer: too many deferred creates");
                deferredEntities[deferredCount++] = newEntity;
                break;
            }
            case CommandType::DestroyEntity:
            {
                Entity target{header.entityIndex, header.entityGeneration};
                if (registry.IsAlive(target))
                {
                    registry.DestroyEntity(target);
                }
                break;
            }
            case CommandType::AddComponent:
            {
                Entity target{header.entityIndex, header.entityGeneration};
                GEN_ASSERT(readOffset + header.dataSize <= m_offset, "CommandBuffer: truncated data");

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
                Entity target{header.entityIndex, header.entityGeneration};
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
    m_offset = 0;
    m_commandCount = 0;
    m_deferredEntityCounter = 0;
}

// ── Internal Helpers ────────────────────────────────────────────────────────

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

    if (m_buffer && m_offset > 0)
    {
        std::memcpy(newBuffer, m_buffer, m_offset);
    }
    if (m_buffer)
    {
        m_allocator->Deallocate(m_buffer);
    }

    m_buffer = newBuffer;
    m_capacity = newCapacity;
}

void CommandBuffer::WriteBytes(const void* data, usize size)
{
    GEN_ASSERT(m_offset + size <= m_capacity, "CommandBuffer: buffer overflow");
    std::memcpy(m_buffer + m_offset, data, size);
    m_offset += size;
}

} // namespace Genesis::ECS
