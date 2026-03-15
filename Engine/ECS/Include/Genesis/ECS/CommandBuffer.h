#pragma once

/// @file CommandBuffer.h
/// @brief Deferred ECS structural changes for thread-safe mutation.
/// @details Systems running in parallel cannot directly modify the Registry
///          (create/destroy entities, add/remove components) because structural
///          changes invalidate iteration state. Instead, systems enqueue commands
///          into a CommandBuffer, and the commands are applied sequentially after
///          the parallel phase completes.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Memory/Allocator.h>
#include <Genesis/ECS/Entity.h>
#include <Genesis/ECS/ComponentInfo.h>

#include <cstring>
#include <new>

namespace Genesis::ECS
{

// Forward declarations
class Registry;

/// @brief Deferred structural change buffer for thread-safe ECS mutations.
///
/// Commands are recorded during parallel system execution and played back
/// sequentially when all systems in a phase have completed. This eliminates
/// data races without requiring locks during iteration.
///
/// Supported commands:
/// - CreateEntity
/// - DestroyEntity
/// - AddComponent<T>
/// - RemoveComponent<T>
///
/// @note Each thread should have its own CommandBuffer (no internal locking).
///       Call Playback() on the main thread after all systems finish.
class CommandBuffer
{
public:
    /// @brief Command types.
    enum class CommandType : u8
    {
        CreateEntity,
        DestroyEntity,
        AddComponent,
        RemoveComponent,
    };

    /// @brief Header for each command in the buffer.
    struct CommandHeader
    {
        CommandType type;
        u32         entityIndex;     ///< Entity index (for destroy/add/remove).
        u32         entityGeneration;///< Entity generation.
        TypeId      componentTypeId; ///< Component TypeId (for add/remove).
        usize       dataSize;        ///< Size of component data payload (for add).
        usize       dataAlignment;   ///< Alignment of component data (for add).
    };

    // ── Construction / Destruction ──────────────────────────────────────────

    /// @brief Constructs a CommandBuffer backed by the given allocator.
    /// @param allocator Allocator for the internal command storage.
    /// @param initialCapacity Initial buffer capacity in bytes (default 16KB).
    explicit CommandBuffer(Core::Memory::Allocator* allocator, usize initialCapacity = 16 * 1024);

    /// @brief Destructs the command buffer and frees storage.
    ~CommandBuffer();

    // Non-copyable, non-movable
    CommandBuffer(const CommandBuffer&) = delete;
    CommandBuffer& operator=(const CommandBuffer&) = delete;
    CommandBuffer(CommandBuffer&&) = delete;
    CommandBuffer& operator=(CommandBuffer&&) = delete;

    // ── Command Recording ───────────────────────────────────────────────────

    /// @brief Records a deferred entity creation. Returns a placeholder entity.
    ///
    /// The returned Entity has a temporary index that will be resolved during
    /// Playback(). Do not use the returned entity for component operations
    /// within the same CommandBuffer — instead use the deferred Add overload.
    /// @return A placeholder entity (index = m_deferredEntityCounter).
    [[nodiscard]] Entity CreateEntity();

    /// @brief Records a deferred entity destruction.
    /// @param entity The entity to destroy.
    void DestroyEntity(Entity entity);

    /// @brief Records a deferred AddComponent<T> with a value.
    /// @tparam T The component type.
    /// @param entity The target entity.
    /// @param value The component value to copy.
    template<typename T>
    void AddComponent(Entity entity, const T& value);

    /// @brief Records a deferred AddComponent<T> (default-constructed).
    /// @tparam T The component type.
    /// @param entity The target entity.
    template<typename T>
    void AddComponent(Entity entity);

    /// @brief Records a deferred RemoveComponent<T>.
    /// @tparam T The component type.
    /// @param entity The target entity.
    template<typename T>
    void RemoveComponent(Entity entity);

    // ── Playback ────────────────────────────────────────────────────────────

    /// @brief Applies all recorded commands to the registry, in order.
    /// @param registry The target registry to mutate.
    void Playback(Registry& registry);

    /// @brief Clears all recorded commands without applying them.
    void Clear();

    /// @brief Returns the number of recorded commands.
    [[nodiscard]] u32 GetCommandCount() const { return m_commandCount; }

    /// @brief Returns true if no commands are recorded.
    [[nodiscard]] bool IsEmpty() const { return m_commandCount == 0; }

private:
    /// @brief Ensures the buffer has at least `needed` bytes of free space.
    void EnsureCapacity(usize needed);

    /// @brief Writes raw bytes to the buffer.
    void WriteBytes(const void* data, usize size);

    Core::Memory::Allocator* m_allocator     = nullptr;
    u8*                      m_buffer        = nullptr;
    usize                    m_capacity      = 0;
    usize                    m_offset        = 0; ///< Current write position.
    u32                      m_commandCount  = 0;
    u32                      m_deferredEntityCounter = 0; ///< Temporary ID for deferred creates.
};

// ══════════════════════════════════════════════════════════════════════════════
// Template Implementations
// ══════════════════════════════════════════════════════════════════════════════

template<typename T>
void CommandBuffer::AddComponent(Entity entity, const T& value)
{
    // Ensure registered.
    (void)GetComponentInfo<T>();

    CommandHeader header{};
    header.type             = CommandType::AddComponent;
    header.entityIndex      = entity.index;
    header.entityGeneration = entity.generation;
    header.componentTypeId  = GetTypeId<T>();
    header.dataSize         = sizeof(T);
    header.dataAlignment    = alignof(T);

    EnsureCapacity(sizeof(CommandHeader) + sizeof(T));
    WriteBytes(&header, sizeof(CommandHeader));
    WriteBytes(&value, sizeof(T));
    ++m_commandCount;
}

template<typename T>
void CommandBuffer::AddComponent(Entity entity)
{
    T defaultVal{};
    AddComponent<T>(entity, defaultVal);
}

template<typename T>
void CommandBuffer::RemoveComponent(Entity entity)
{
    // Ensure registered.
    (void)GetComponentInfo<T>();

    CommandHeader header{};
    header.type             = CommandType::RemoveComponent;
    header.entityIndex      = entity.index;
    header.entityGeneration = entity.generation;
    header.componentTypeId  = GetTypeId<T>();
    header.dataSize         = 0;
    header.dataAlignment    = 0;

    EnsureCapacity(sizeof(CommandHeader));
    WriteBytes(&header, sizeof(CommandHeader));
    ++m_commandCount;
}

} // namespace Genesis::ECS
