#pragma once

/// @file ComponentInfo.h
/// @brief Compile-time component type registration and metadata for the ECS.
/// @details Provides a unique TypeId per component type via template counters,
///          plus a ComponentInfo descriptor that stores size, alignment, and
///          type-erased construct/destruct/move operations. All component types
///          must be POD-like (trivially movable is ideal; non-trivial move supported).

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Assert.h>

#include <atomic>
#include <cstring>
#include <new>
#include <type_traits>

namespace Genesis::ECS
{

/// @brief Unique identifier for a component type (monotonically increasing).
using TypeId = u32;

/// @brief Sentinel value for an invalid / unregistered component type.
constexpr TypeId kInvalidTypeId = ~TypeId(0);

// ── Type-erased operation function pointers ─────────────────────────────────

/// @brief Default-constructs `count` elements at `dst`. dst is uninitialized memory.
using ConstructFn = void(*)(void* dst, usize count);

/// @brief Destructs `count` elements at `dst`.
using DestructFn = void(*)(void* dst, usize count);

/// @brief Move-constructs `count` elements from `src` to `dst` (dst uninitialized).
///        `src` elements are left in a moved-from state.
using MoveConstructFn = void(*)(void* dst, void* src, usize count);

/// @brief Copies `count` elements from `src` to `dst` (dst uninitialized).
using CopyConstructFn = void(*)(void* dst, const void* src, usize count);

// ── ComponentInfo descriptor ────────────────────────────────────────────────

/// @brief Type-erased descriptor for an ECS component type.
///
/// Stores the size, alignment, and function pointers needed to construct,
/// destruct, move, and copy component data without knowing the concrete type.
/// One ComponentInfo is generated per registered component type via GetTypeId<T>().
struct ComponentInfo
{
    TypeId          typeId    = kInvalidTypeId;
    usize           size      = 0;     ///< sizeof(T)
    usize           alignment = 0;     ///< alignof(T)
    ConstructFn     construct = nullptr;
    DestructFn      destruct  = nullptr;
    MoveConstructFn moveConstruct = nullptr;
    CopyConstructFn copyConstruct = nullptr;
    const char*     name      = nullptr; ///< Debug-only type name string.
    bool            isTrivial = false;   ///< True if trivially copyable + destructible.
    bool            isZeroSize = false;  ///< True for tag components (sizeof == 0... stored as 1 for alignment).
};

// ── TypeId generation (thread-safe, monotonically increasing) ───────────────

namespace Detail
{

/// @brief Global atomic counter for TypeId generation.
inline std::atomic<TypeId> g_nextTypeId{0};

/// @brief Returns a unique TypeId for each template instantiation of T.
///        Thread-safe: uses std::atomic to ensure unique IDs across threads.
template<typename T>
[[nodiscard]] TypeId GetTypeIdImpl()
{
    static const TypeId id = g_nextTypeId.fetch_add(1, std::memory_order_relaxed);
    return id;
}

// ── Type-erased operation templates ─────────────────────────────────────────

template<typename T>
void DefaultConstruct(void* dst, usize count)
{
    // Value-initialize every element so default member initializers are honored.
    // This is required for ECS components that rely on non-zero defaults.
    T* ptr = static_cast<T*>(dst);
    for (usize i = 0; i < count; ++i)
    {
        new (ptr + i) T{};
    }
}

template<typename T>
void Destruct(void* dst, usize count)
{
    if constexpr (!std::is_trivially_destructible_v<T>)
    {
        T* ptr = static_cast<T*>(dst);
        for (usize i = 0; i < count; ++i)
        {
            ptr[i].~T();
        }
    }
    // Trivially destructible: no-op.
}

template<typename T>
void MoveConstruct(void* dst, void* src, usize count)
{
    if constexpr (std::is_trivially_copyable_v<T>)
    {
        std::memcpy(dst, src, sizeof(T) * count);
    }
    else
    {
        T* dstPtr = static_cast<T*>(dst);
        T* srcPtr = static_cast<T*>(src);
        for (usize i = 0; i < count; ++i)
        {
            new (dstPtr + i) T(static_cast<T&&>(srcPtr[i]));
        }
    }
}

template<typename T>
void CopyConstruct(void* dst, const void* src, usize count)
{
    if constexpr (std::is_trivially_copyable_v<T>)
    {
        std::memcpy(dst, src, sizeof(T) * count);
    }
    else
    {
        T* dstPtr = static_cast<T*>(dst);
        const T* srcPtr = static_cast<const T*>(src);
        for (usize i = 0; i < count; ++i)
        {
            new (dstPtr + i) T(srcPtr[i]);
        }
    }
}

} // namespace Detail

// ── Public API ──────────────────────────────────────────────────────────────

/// @brief Returns the unique TypeId for component type T.
/// @tparam T The component type. Must be a concrete, non-reference type.
template<typename T>
[[nodiscard]] TypeId GetTypeId()
{
    static_assert(!std::is_reference_v<T>, "Component type must not be a reference");
    static_assert(!std::is_pointer_v<T>, "Component type must not be a pointer");
    return Detail::GetTypeIdImpl<std::remove_cv_t<T>>();
}

/// @brief Returns a fully-populated ComponentInfo for type T.
///        Also registers it in the global ComponentInfo table on first call.
/// @tparam T The component type.
template<typename T>
[[nodiscard]] const ComponentInfo& GetComponentInfo()
{
    using Bare = std::remove_cv_t<T>;
    static const ComponentInfo info = []()
    {
        ComponentInfo ci{};
        ci.typeId        = GetTypeId<Bare>();
        ci.size          = sizeof(Bare) > 0 ? sizeof(Bare) : 1;
        ci.alignment     = alignof(Bare) > 0 ? alignof(Bare) : 1;
        ci.construct     = &Detail::DefaultConstruct<Bare>;
        ci.destruct      = &Detail::Destruct<Bare>;
        ci.moveConstruct = &Detail::MoveConstruct<Bare>;
        ci.copyConstruct = &Detail::CopyConstruct<Bare>;
        ci.name          = "Component";
        ci.isTrivial     = std::is_trivially_copyable_v<Bare> && std::is_trivially_destructible_v<Bare>;
        ci.isZeroSize    = false;
        return ci;
    }();
    // Register in the global table (thread-safe via static init guarantee).
    static const bool registered = [&]()
    {
        RegisterComponentInfo(info);
        return true;
    }();
    (void)registered;
    return info;
}

/// @brief Returns the current number of registered component types.
[[nodiscard]] inline TypeId GetRegisteredTypeCount()
{
    return Detail::g_nextTypeId.load(std::memory_order_relaxed);
}

/// @brief Maximum number of component types supported.
constexpr TypeId kMaxComponentTypes = 256;

// ── Global ComponentInfo Registry (indexed by TypeId) ───────────────────────

namespace Detail
{

/// @brief Global table of ComponentInfo pointers, indexed by TypeId.
///        Populated by GetComponentInfo<T>() on first call.
inline const ComponentInfo* g_componentInfoTable[kMaxComponentTypes] = {};

} // namespace Detail

/// @brief Registers a ComponentInfo in the global table (called automatically).
inline void RegisterComponentInfo(const ComponentInfo& info)
{
    GEN_ASSERT(info.typeId < kMaxComponentTypes, "ComponentInfo: TypeId exceeds max");
    Detail::g_componentInfoTable[info.typeId] = &info;
}

/// @brief Looks up a ComponentInfo by runtime TypeId.
/// @param typeId The component type identifier.
/// @return Pointer to the ComponentInfo, or nullptr if not registered.
[[nodiscard]] inline const ComponentInfo* FindComponentInfo(TypeId typeId)
{
    if (typeId >= kMaxComponentTypes)
    {
        return nullptr;
    }
    return Detail::g_componentInfoTable[typeId];
}

} // namespace Genesis::ECS
