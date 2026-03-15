#pragma once

/// @file Query.h
/// @brief Type-safe component queries with Read/Write access declarations.
/// @details Queries match archetypes that contain all required component types,
///          then provide cache-friendly iteration over matched chunks. Access
///          is declared at compile time via Read<T>/Write<T> wrappers, enabling
///          the SystemScheduler to automatically parallelize non-conflicting systems.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/ECS/Entity.h>
#include <Genesis/ECS/ComponentInfo.h>
#include <Genesis/ECS/Archetype.h>
#include <Genesis/ECS/Registry.h>

#include <tuple>
#include <utility>

namespace Genesis::ECS
{

// ── Access Wrappers ─────────────────────────────────────────────────────────

/// @brief Declares read-only access to component T in a query.
template<typename T>
struct Read
{
    using ComponentType = T;
    static constexpr bool kIsReadOnly = true;
};

/// @brief Declares read-write access to component T in a query.
template<typename T>
struct Write
{
    using ComponentType = T;
    static constexpr bool kIsReadOnly = false;
};

// ── Query Internals ─────────────────────────────────────────────────────────

namespace Detail
{

/// @brief Extracts the underlying component type from a Read/Write wrapper.
template<typename AccessT>
struct AccessTraits;

template<typename T>
struct AccessTraits<Read<T>>
{
    using ComponentType = T;
    static constexpr bool kIsReadOnly = true;
};

template<typename T>
struct AccessTraits<Write<T>>
{
    using ComponentType = T;
    static constexpr bool kIsReadOnly = false;
};

/// @brief Compile-time list of TypeIds for a parameter pack.
template<typename... AccessTs>
struct TypeIdCollector
{
    static void Collect(TypeId* outIds, u32* outCount)
    {
        TypeId ids[] = { GetTypeId<typename AccessTraits<AccessTs>::ComponentType>()... };
        *outCount = static_cast<u32>(sizeof...(AccessTs));
        for (u32 i = 0; i < *outCount; ++i)
        {
            outIds[i] = ids[i];
        }
    }

    /// @brief Ensures all ComponentInfos are registered.
    static void EnsureRegistered()
    {
        ((void)GetComponentInfo<typename AccessTraits<AccessTs>::ComponentType>(), ...);
    }
};

/// @brief Helper to get a typed pointer from an archetype chunk for a specific component.
template<typename T>
T* GetColumnPointer(Archetype* archetype, u32 chunkIndex, u32 columnIndex)
{
    void* raw = archetype->GetComponentArray(chunkIndex, columnIndex);
    return static_cast<T*>(raw);
}

template<typename T>
const T* GetColumnPointerConst(const Archetype* archetype, u32 chunkIndex, u32 columnIndex)
{
    const void* raw = archetype->GetComponentArray(chunkIndex, columnIndex);
    return static_cast<const T*>(raw);
}

} // namespace Detail

// ── Query ───────────────────────────────────────────────────────────────────

/// @brief Type-safe component query with compile-time access declarations.
///
/// A Query matches all archetypes in a Registry that contain the required
/// component types. Iteration is chunk-based for cache efficiency.
///
/// Usage:
/// @code
///   Query<Read<Velocity>, Write<Transform>> query(registry);
///   query.ForEach([](const Velocity& vel, Transform& transform) {
///       transform.position += vel.linear * dt;
///   });
/// @endcode
///
/// @tparam AccessTs Read<T> or Write<T> access declarations.
template<typename... AccessTs>
class Query
{
public:
    static constexpr u32 kComponentCount = static_cast<u32>(sizeof...(AccessTs));

    /// @brief Constructs a query bound to the given registry.
    /// @param registry The ECS registry to query against.
    explicit Query(Registry& registry)
        : m_registry(&registry)
    {
        // Ensure all ComponentInfos are registered in the global table.
        Detail::TypeIdCollector<AccessTs...>::EnsureRegistered();

        // Collect required TypeIds.
        Detail::TypeIdCollector<AccessTs...>::Collect(m_requiredTypeIds, &m_requiredCount);
    }

    /// @brief Iterates over all matching entities, invoking the callback per entity.
    ///
    /// The callback receives component references in the same order as the
    /// template parameter pack. Read<T> yields `const T&`, Write<T> yields `T&`.
    ///
    /// @tparam Func Callable with signature compatible with `void(const T&/T&, ...)`.
    /// @param func The callback to invoke per entity.
    template<typename Func>
    void ForEach(Func&& func)
    {
        const auto& archetypes = m_registry->GetArchetypes();

        for (usize ai = 0; ai < archetypes.Size(); ++ai)
        {
            Archetype* archetype = archetypes[ai];
            if (!MatchesArchetype(archetype))
            {
                continue;
            }

            // Resolve column indices for each required component in this archetype.
            u32 columnIndices[kComponentCount];
            ResolveColumns(archetype, columnIndices);

            // Iterate over every chunk in this archetype.
            u32 chunkCount = archetype->GetChunkCount();
            for (u32 ci = 0; ci < chunkCount; ++ci)
            {
                const Archetype::Chunk& chunk = archetype->GetChunk(ci);
                if (chunk.count == 0)
                {
                    continue;
                }

                // Invoke the callback for each row in the chunk.
                InvokePerRow(archetype, ci, chunk.count, columnIndices,
                             static_cast<Func&&>(func),
                             std::index_sequence_for<AccessTs...>{});
            }
        }
    }

    /// @brief Iterates over all matching entities, also passing the Entity to the callback.
    ///
    /// @tparam Func Callable with signature `void(Entity, const T&/T&, ...)`.
    /// @param func The callback to invoke per entity.
    template<typename Func>
    void ForEachWithEntity(Func&& func)
    {
        const auto& archetypes = m_registry->GetArchetypes();

        for (usize ai = 0; ai < archetypes.Size(); ++ai)
        {
            Archetype* archetype = archetypes[ai];
            if (!MatchesArchetype(archetype))
            {
                continue;
            }

            u32 columnIndices[kComponentCount];
            ResolveColumns(archetype, columnIndices);

            u32 chunkCount = archetype->GetChunkCount();
            for (u32 ci = 0; ci < chunkCount; ++ci)
            {
                const Archetype::Chunk& chunk = archetype->GetChunk(ci);
                if (chunk.count == 0)
                {
                    continue;
                }

                InvokePerRowWithEntity(archetype, ci, chunk.count, columnIndices,
                                       static_cast<Func&&>(func),
                                       std::index_sequence_for<AccessTs...>{});
            }
        }
    }

    /// @brief Returns the number of entities matched by this query.
    [[nodiscard]] u32 Count() const
    {
        u32 total = 0;
        const auto& archetypes = m_registry->GetArchetypes();
        for (usize ai = 0; ai < archetypes.Size(); ++ai)
        {
            if (MatchesArchetype(archetypes[ai]))
            {
                total += archetypes[ai]->GetEntityCount();
            }
        }
        return total;
    }

    /// @brief Returns the TypeIds required by this query.
    [[nodiscard]] const TypeId* GetRequiredTypeIds() const { return m_requiredTypeIds; }

    /// @brief Returns the number of required component types.
    [[nodiscard]] u32 GetRequiredTypeCount() const { return m_requiredCount; }

    /// @brief Returns true if the Nth access is read-only.
    template<usize N>
    static constexpr bool IsReadOnly()
    {
        using NthAccess = typename std::tuple_element<N, std::tuple<AccessTs...>>::type;
        return Detail::AccessTraits<NthAccess>::kIsReadOnly;
    }

private:
    /// @brief Checks if an archetype has all required component types.
    [[nodiscard]] bool MatchesArchetype(const Archetype* archetype) const
    {
        for (u32 i = 0; i < m_requiredCount; ++i)
        {
            if (!archetype->HasComponent(m_requiredTypeIds[i]))
            {
                return false;
            }
        }
        return true;
    }

    /// @brief Resolves column indices in the archetype for each required type.
    void ResolveColumns(Archetype* archetype, u32* outColumnsIndices) const
    {
        for (u32 i = 0; i < m_requiredCount; ++i)
        {
            outColumnsIndices[i] = archetype->GetColumnIndex(m_requiredTypeIds[i]);
            GEN_ASSERT(outColumnsIndices[i] != kInvalidIndex, "Query: column not found in matching archetype");
        }
    }

    /// @brief Invokes the callback for each row, expanding component pointers per access.
    template<typename Func, usize... Is>
    void InvokePerRow(
        Archetype* archetype,
        u32 chunkIndex,
        u32 count,
        const u32* columnIndices,
        Func&& func,
        std::index_sequence<Is...>)
    {
        // Get base pointers for each component column.
        auto getBase = [&](auto accessTag, u32 colIdx) -> void*
        {
            return archetype->GetComponentArray(chunkIndex, colIdx);
        };

        // Expand: for each column, get the base pointer.
        // We use a tuple to hold the typed base pointers.
        using BasePtrTuple = std::tuple<
            std::conditional_t<
                Detail::AccessTraits<AccessTs>::kIsReadOnly,
                const typename Detail::AccessTraits<AccessTs>::ComponentType*,
                typename Detail::AccessTraits<AccessTs>::ComponentType*
            >...
        >;

        BasePtrTuple bases{
            reinterpret_cast<
                std::conditional_t<
                    Detail::AccessTraits<AccessTs>::kIsReadOnly,
                    const typename Detail::AccessTraits<AccessTs>::ComponentType*,
                    typename Detail::AccessTraits<AccessTs>::ComponentType*
                >
            >(archetype->GetComponentArray(chunkIndex, columnIndices[Is]))...
        };

        for (u32 row = 0; row < count; ++row)
        {
            func(std::get<Is>(bases)[row]...);
        }
    }

    /// @brief Invokes the callback for each row with Entity parameter.
    template<typename Func, usize... Is>
    void InvokePerRowWithEntity(
        Archetype* archetype,
        u32 chunkIndex,
        u32 count,
        const u32* columnIndices,
        Func&& func,
        std::index_sequence<Is...>)
    {
        const Entity* entities = archetype->GetEntityArray(chunkIndex);

        using BasePtrTuple = std::tuple<
            std::conditional_t<
                Detail::AccessTraits<AccessTs>::kIsReadOnly,
                const typename Detail::AccessTraits<AccessTs>::ComponentType*,
                typename Detail::AccessTraits<AccessTs>::ComponentType*
            >...
        >;

        BasePtrTuple bases{
            reinterpret_cast<
                std::conditional_t<
                    Detail::AccessTraits<AccessTs>::kIsReadOnly,
                    const typename Detail::AccessTraits<AccessTs>::ComponentType*,
                    typename Detail::AccessTraits<AccessTs>::ComponentType*
                >
            >(archetype->GetComponentArray(chunkIndex, columnIndices[Is]))...
        };

        for (u32 row = 0; row < count; ++row)
        {
            func(entities[row], std::get<Is>(bases)[row]...);
        }
    }

    Registry* m_registry = nullptr;
    TypeId    m_requiredTypeIds[kMaxComponentsPerArchetype] = {};
    u32       m_requiredCount = 0;
};

} // namespace Genesis::ECS
