# ============================================================================
# Genesis::ECS — Entity-Component-System
# ============================================================================
# Archetype-based SoA storage, generational entities, system scheduler.
# Dependency: Genesis::Core, Genesis::JobSystem (for SystemScheduler)
# ============================================================================

genesis_add_module(
    NAME ECS
    SOURCES
        Private/Archetype.cpp
        Private/Registry.cpp
        Private/CommandBuffer.cpp
        Private/SystemScheduler.cpp
    HEADERS
        Include/Genesis/ECS/Entity.h
        Include/Genesis/ECS/ComponentInfo.h
        Include/Genesis/ECS/Archetype.h
        Include/Genesis/ECS/Registry.h
        Include/Genesis/ECS/Query.h
        Include/Genesis/ECS/CommandBuffer.h
        Include/Genesis/ECS/System.h
        Include/Genesis/ECS/SystemScheduler.h
    PUBLIC_DEPS
        Genesis::Core
    PRIVATE_DEPS
        Genesis::JobSystem
)
