# ============================================================================
# Genesis::Gameplay — Gameplay Framework Layer
# ============================================================================
# Gameplay-world orchestration, input action mapping runtime, gameplay events,
# gameplay tags, and basic gameplay components.
# Dependency: Genesis::Core, Genesis::ECS, Genesis::Platform
# ============================================================================

genesis_add_module(
    NAME Gameplay
    SOURCES
        Private/GameplayTag.cpp
        Private/GameplayEventQueue.cpp
        Private/InputActionRuntime.cpp
        Private/AbilitySystem.cpp
        Private/GameplaySubsystemRegistry.cpp
        Private/GameplayWorld.cpp
    HEADERS
        Include/Genesis/Gameplay/GameplayTag.h
        Include/Genesis/Gameplay/GameplayEventQueue.h
        Include/Genesis/Gameplay/InputActionMap.h
        Include/Genesis/Gameplay/InputActionRuntime.h
        Include/Genesis/Gameplay/AbilitySystem.h
        Include/Genesis/Gameplay/GameplayComponents.h
        Include/Genesis/Gameplay/GameplaySystem.h
        Include/Genesis/Gameplay/GameplaySubsystemRegistry.h
        Include/Genesis/Gameplay/GameplayWorld.h
    PUBLIC_DEPS
        Genesis::Core
        Genesis::ECS
        Genesis::Platform
    PRIVATE_DEPS
        # None
)
