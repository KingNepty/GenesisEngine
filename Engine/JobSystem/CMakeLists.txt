# ============================================================================
# Genesis::JobSystem — Multi-threaded Job System
# ============================================================================
# Worker pool, lock-free work stealing, parallel-for.
# Dependency: Genesis::Core (Layer 2 — no Platform dependency)
# ============================================================================

genesis_add_module(
    NAME JobSystem
    SOURCES
        Private/Counter.cpp
        Private/WorkStealingQueue.cpp
        Private/WorkerThread.cpp
        Private/JobSystem.cpp
        Private/ParallelFor.cpp
    HEADERS
        Include/Genesis/JobSystem/Job.h
        Include/Genesis/JobSystem/Counter.h
        Include/Genesis/JobSystem/WorkStealingQueue.h
        Include/Genesis/JobSystem/WorkerThread.h
        Include/Genesis/JobSystem/JobSystem.h
        Include/Genesis/JobSystem/ParallelFor.h
    PUBLIC_DEPS
        Genesis::Core
    PRIVATE_DEPS
        # None
)
