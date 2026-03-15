#pragma once

/// @file System.h
/// @brief System base class with compile-time component access declarations.
/// @details Systems declare which component types they Read or Write. The
///          SystemScheduler uses these declarations to build a dependency graph
///          and parallelize non-conflicting systems automatically.
///
///          Systems are lightweight: they store no component data and hold no
///          state beyond injected dependencies. Per-frame work is done in Update().

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/ECS/ComponentInfo.h>

namespace Genesis::ECS
{

// Forward declarations
class Registry;
class CommandBuffer;

/// @brief Describes a system's access to a single component type.
struct ComponentAccess
{
    TypeId typeId    = kInvalidTypeId;
    bool   readOnly = true;
};

/// @brief Maximum number of component accesses a system can declare.
constexpr u32 kMaxSystemAccesses = 16;

/// @brief Base class for all ECS systems.
///
/// Systems implement game logic by iterating over entities with specific
/// component signatures. They declare their data access pattern at registration
/// time, enabling the scheduler to run non-conflicting systems in parallel.
///
/// Lifecycle:
/// 1. Construction (injected deps stored, no work).
/// 2. Initialize() — optional setup.
/// 3. Update(dt, registry, commandBuffer) — called every frame.
/// 4. Shutdown() — optional cleanup.
///
/// @note Systems MUST NOT perform structural changes directly during Update().
///       Use the provided CommandBuffer for all create/destroy/add/remove ops.
class System
{
public:
    virtual ~System() = default;

    /// @brief Called once after construction. Override for setup.
    virtual void Initialize() {}

    /// @brief Called once before destruction. Override for cleanup.
    virtual void Shutdown() {}

    /// @brief Called every frame to perform system logic.
    /// @param deltaTime Frame delta time in seconds.
    /// @param registry The ECS registry (read/iterate components).
    /// @param commandBuffer Deferred structural changes.
    virtual void Update(f32 deltaTime, Registry& registry, CommandBuffer& commandBuffer) = 0;

    // ── Access Declarations ─────────────────────────────────────────────────

    /// @brief Returns the array of component accesses declared by this system.
    [[nodiscard]] const ComponentAccess* GetAccesses() const { return m_accesses; }

    /// @brief Returns the number of declared component accesses.
    [[nodiscard]] u32 GetAccessCount() const { return m_accessCount; }

    /// @brief Returns the system's name (for debug/profiling).
    [[nodiscard]] const char* GetName() const { return m_name; }

protected:
    /// @brief Sets the system name (call in constructor).
    void SetName(const char* name) { m_name = name; }

    /// @brief Declares read-only access to component type T.
    template<typename T>
    void DeclareRead()
    {
        GEN_ASSERT(m_accessCount < kMaxSystemAccesses, "System: too many access declarations");
        (void)GetComponentInfo<T>(); // Ensure registered.
        m_accesses[m_accessCount].typeId = GetTypeId<T>();
        m_accesses[m_accessCount].readOnly = true;
        ++m_accessCount;
    }

    /// @brief Declares read-write access to component type T.
    template<typename T>
    void DeclareWrite()
    {
        GEN_ASSERT(m_accessCount < kMaxSystemAccesses, "System: too many access declarations");
        (void)GetComponentInfo<T>(); // Ensure registered.
        m_accesses[m_accessCount].typeId = GetTypeId<T>();
        m_accesses[m_accessCount].readOnly = false;
        ++m_accessCount;
    }

private:
    ComponentAccess m_accesses[kMaxSystemAccesses] = {};
    u32             m_accessCount = 0;
    const char*     m_name        = "UnnamedSystem";
};

} // namespace Genesis::ECS
