/// @file SystemScheduler.cpp
/// @brief Implementation of dependency-graph system scheduler.

#include <Genesis/ECS/SystemScheduler.h>
#include <Genesis/ECS/Registry.h>
#include <Genesis/ECS/CommandBuffer.h>
#include <Genesis/JobSystem/JobSystem.h>
#include <Genesis/JobSystem/Counter.h>

#include <tracy/Tracy.hpp>

#include <cstring>

namespace Genesis::ECS
{

// ── Job data for parallel system execution ──────────────────────────────────

struct SystemJobData
{
    System*        system;
    f32            deltaTime;
    Registry*      registry;
    CommandBuffer* commandBuffer;
};

static void SystemJobFunction(void* data)
{
    SystemJobData* jobData = static_cast<SystemJobData*>(data);
    jobData->system->Update(jobData->deltaTime, *jobData->registry, *jobData->commandBuffer);
}

// ── Construction / Destruction ──────────────────────────────────────────────

SystemScheduler::SystemScheduler(Core::Memory::Allocator* allocator, Jobs::JobSystem* jobSystem)
    : m_allocator(allocator)
    , m_jobSystem(jobSystem)
{
    GEN_ASSERT(allocator != nullptr, "SystemScheduler: null allocator");
    GEN_ASSERT(jobSystem != nullptr, "SystemScheduler: null jobSystem");
}

SystemScheduler::~SystemScheduler()
{
    // Systems are not owned — nothing to free.
}

// ── Registration ────────────────────────────────────────────────────────────

void SystemScheduler::RegisterSystem(System* system)
{
    GEN_ASSERT(system != nullptr, "SystemScheduler: null system");
    GEN_ASSERT(m_systemCount < kMaxSystems, "SystemScheduler: too many systems");
    GEN_ASSERT(!m_isBuilt, "SystemScheduler: cannot register after Build()");

    m_systems[m_systemCount++] = system;
}

// ── Build ───────────────────────────────────────────────────────────────────

void SystemScheduler::Build()
{
    GEN_ASSERT(!m_isBuilt, "SystemScheduler: already built");

    if (m_systemCount == 0)
    {
        m_isBuilt = true;
        return;
    }

    // Build adjacency matrix: depends[i][j] = true if system i must run before system j.
    // Using a flat array: depends[i * m_systemCount + j]
    constexpr u32 kMaxSq = kMaxSystems * kMaxSystems;
    bool depends[kMaxSq];
    std::memset(depends, 0, sizeof(bool) * m_systemCount * m_systemCount);

    for (u32 i = 0; i < m_systemCount; ++i)
    {
        for (u32 j = i + 1; j < m_systemCount; ++j)
        {
            if (HasConflict(m_systems[i], m_systems[j]))
            {
                // System i must run before system j (registration order determines priority).
                depends[j * m_systemCount + i] = true;
            }
            else if (HasConflict(m_systems[j], m_systems[i]))
            {
                depends[i * m_systemCount + j] = true;
            }
        }
    }

    // Topological sort using Kahn's algorithm, grouping into stages.
    u32 inDegree[kMaxSystems];
    std::memset(inDegree, 0, sizeof(u32) * m_systemCount);

    for (u32 j = 0; j < m_systemCount; ++j)
    {
        for (u32 i = 0; i < m_systemCount; ++i)
        {
            if (depends[j * m_systemCount + i])
            {
                ++inDegree[j];
            }
        }
    }

    bool processed[kMaxSystems];
    std::memset(processed, 0, sizeof(bool) * m_systemCount);

    u32 totalOrdered = 0;
    m_stageCount = 0;

    while (totalOrdered < m_systemCount)
    {
        // Collect all systems with in-degree 0 (not yet processed).
        u32 stageStart = totalOrdered;
        for (u32 i = 0; i < m_systemCount; ++i)
        {
            if (!processed[i] && inDegree[i] == 0)
            {
                m_executionOrder[totalOrdered++] = i;
                processed[i] = true;
            }
        }

        // If no progress was made, there's a cycle (should not happen with correct conflict detection).
        GEN_ASSERT(totalOrdered > stageStart, "SystemScheduler: dependency cycle detected");

        // Reduce in-degrees for the systems that were just scheduled.
        for (u32 k = stageStart; k < totalOrdered; ++k)
        {
            u32 si = m_executionOrder[k];
            for (u32 j = 0; j < m_systemCount; ++j)
            {
                if (depends[j * m_systemCount + si])
                {
                    --inDegree[j];
                }
            }
        }

        m_stageBoundaries[m_stageCount++] = totalOrdered;
    }

    m_isBuilt = true;
}

// ── Execution ───────────────────────────────────────────────────────────────

void SystemScheduler::Execute(f32 deltaTime, Registry& registry)
{
    ZoneScopedN("Scene update");

    GEN_ASSERT(m_isBuilt, "SystemScheduler: must call Build() before Execute()");

    if (m_systemCount == 0)
    {
        return;
    }

    // Per-system command buffers (one per system to avoid contention).
    // Stack-allocate pointers; actual buffers are small.
    CommandBuffer* commandBuffers[kMaxSystems] = {};
    for (u32 i = 0; i < m_systemCount; ++i)
    {
        void* mem = m_allocator->Allocate(sizeof(CommandBuffer), alignof(CommandBuffer));
        commandBuffers[i] = new (mem) CommandBuffer(m_allocator, 4096);
    }

    // Execute stage by stage.
    u32 stageStart = 0;
    for (u32 stage = 0; stage < m_stageCount; ++stage)
    {
        u32 stageEnd = m_stageBoundaries[stage];
        u32 systemsInStage = stageEnd - stageStart;

        if (systemsInStage == 1)
        {
            // Single system — execute directly, no job overhead.
            u32 sysIdx = m_executionOrder[stageStart];
            m_systems[sysIdx]->Update(deltaTime, registry, *commandBuffers[sysIdx]);
        }
        else
        {
            // Multiple independent systems — execute in parallel via JobSystem.
            Jobs::JobCounter counter(static_cast<i32>(systemsInStage));

            for (u32 k = stageStart; k < stageEnd; ++k)
            {
                u32 sysIdx = m_executionOrder[k];
                SystemJobData jobData{};
                jobData.system        = m_systems[sysIdx];
                jobData.deltaTime     = deltaTime;
                jobData.registry      = &registry;
                jobData.commandBuffer = commandBuffers[sysIdx];

                m_jobSystem->SubmitInline(
                    &SystemJobFunction,
                    &jobData,
                    sizeof(SystemJobData),
                    &counter
                );
            }

            m_jobSystem->WaitForCounter(&counter);
        }

        // Playback all command buffers from this stage before next stage.
        for (u32 k = stageStart; k < stageEnd; ++k)
        {
            u32 sysIdx = m_executionOrder[k];
            if (!commandBuffers[sysIdx]->IsEmpty())
            {
                commandBuffers[sysIdx]->Playback(registry);
            }
        }

        stageStart = stageEnd;
    }

    // Clean up command buffers.
    for (u32 i = 0; i < m_systemCount; ++i)
    {
        commandBuffers[i]->~CommandBuffer();
        m_allocator->Deallocate(commandBuffers[i]);
    }
}

// ── Conflict Detection ──────────────────────────────────────────────────────

bool SystemScheduler::HasConflict(const System* a, const System* b) const
{
    // System A conflicts with system B if:
    // - A writes a TypeId that B reads or writes, OR
    // - A reads a TypeId that B writes.
    // In either case, A should run before B (since A was registered first).

    const ComponentAccess* accessA = a->GetAccesses();
    u32 countA = a->GetAccessCount();
    const ComponentAccess* accessB = b->GetAccesses();
    u32 countB = b->GetAccessCount();

    for (u32 i = 0; i < countA; ++i)
    {
        for (u32 j = 0; j < countB; ++j)
        {
            if (accessA[i].typeId == accessB[j].typeId)
            {
                // Same TypeId accessed by both systems.
                if (!accessA[i].readOnly || !accessB[j].readOnly)
                {
                    // At least one is a writer → conflict.
                    return true;
                }
            }
        }
    }

    return false;
}

} // namespace Genesis::ECS
