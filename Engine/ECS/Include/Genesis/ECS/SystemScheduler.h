#pragma once

/// @file SystemScheduler.h
/// @brief Dependency-graph system scheduler with parallel execution.
/// @details Builds a DAG from system access declarations (Read/Write on component
///          types). Topologically sorts systems, identifies independent groups,
///          and executes them in parallel via the JobSystem. Systems that write
///          to the same component type are serialized; systems with non-overlapping
///          access graphs run concurrently.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Memory/Allocator.h>
#include <Genesis/Core/Containers/Array.h>
#include <Genesis/ECS/System.h>

namespace Genesis::Jobs
{
class JobSystem;
} // namespace Genesis::Jobs

namespace Genesis::ECS
{

// Forward declarations
class Registry;
class CommandBuffer;

/// @brief Maximum number of systems the scheduler can manage.
constexpr u32 kMaxSystems = 64;

/// @brief Schedules and executes ECS systems with automatic parallelism.
///
/// Systems are registered with the scheduler. On Build(), the scheduler
/// analyzes component access declarations and constructs a dependency graph.
/// On Execute(), independent systems run in parallel via the JobSystem,
/// while conflicting systems are serialized.
///
/// Conflict rules:
/// - Write-Write on same TypeId → dependency (serialized).
/// - Write-Read on same TypeId → dependency (writer before reader).
/// - Read-Read on same TypeId → no conflict (parallel).
///
/// @note Not thread-safe. Call RegisterSystem/Build/Execute from main thread only.
class SystemScheduler
{
public:
    /// @brief Constructs a scheduler with required dependencies.
    /// @param allocator Allocator for internal storage.
    /// @param jobSystem Job system for parallel execution.
    explicit SystemScheduler(Core::Memory::Allocator* allocator, Jobs::JobSystem* jobSystem);

    /// @brief Destructs the scheduler.
    ~SystemScheduler();

    // Non-copyable, non-movable
    SystemScheduler(const SystemScheduler&) = delete;
    SystemScheduler& operator=(const SystemScheduler&) = delete;
    SystemScheduler(SystemScheduler&&) = delete;
    SystemScheduler& operator=(SystemScheduler&&) = delete;

    // ── Registration ────────────────────────────────────────────────────────

    /// @brief Registers a system with the scheduler. Does NOT take ownership — caller owns.
    /// @param system Pointer to the system. Must outlive the scheduler.
    void RegisterSystem(System* system);

    /// @brief Builds the dependency graph and execution order.
    ///        Must be called after all systems are registered, before Execute().
    void Build();

    // ── Execution ───────────────────────────────────────────────────────────

    /// @brief Executes all registered systems in dependency order.
    ///        Independent systems run in parallel via the JobSystem.
    /// @param deltaTime Frame delta time.
    /// @param registry The ECS registry.
    void Execute(f32 deltaTime, Registry& registry);

    // ── Queries ─────────────────────────────────────────────────────────────

    /// @brief Returns the number of registered systems.
    [[nodiscard]] u32 GetSystemCount() const { return m_systemCount; }

    /// @brief Returns the number of execution stages (groups of parallel systems).
    [[nodiscard]] u32 GetStageCount() const { return m_stageCount; }

    /// @brief Returns true if the dependency graph has been built.
    [[nodiscard]] bool IsBuilt() const { return m_isBuilt; }

private:
    /// @brief Determines if system A must execute before system B.
    [[nodiscard]] bool HasConflict(const System* a, const System* b) const;

    Core::Memory::Allocator* m_allocator  = nullptr;
    Jobs::JobSystem*         m_jobSystem  = nullptr;

    System* m_systems[kMaxSystems]        = {};
    u32     m_systemCount                 = 0;

    /// @brief Execution order: indices into m_systems, sorted by stage.
    u32     m_executionOrder[kMaxSystems]  = {};

    /// @brief Stage boundaries: m_stageBoundaries[i] = first system index of stage i+1.
    ///        Stage i contains systems from m_stageBoundaries[i-1] to m_stageBoundaries[i]-1.
    u32     m_stageBoundaries[kMaxSystems] = {};
    u32     m_stageCount                   = 0;

    bool    m_isBuilt                      = false;
};

} // namespace Genesis::ECS
