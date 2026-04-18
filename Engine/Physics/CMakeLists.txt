# ============================================================================
# Genesis::Physics — Physics System
# ============================================================================
# Collision detection, rigid body dynamics, raycasting.
# Dependency: Genesis::Core, Genesis::ECS, Genesis::JobSystem
# ============================================================================

genesis_add_module(
    NAME Physics
    SOURCES
        Private/PhysicsBroadphase.cpp
        Private/PhysicsNarrowphase.cpp
        Private/PhysicsQueries.cpp
        Private/PhysicsSystem.cpp
        Private/CharacterControllerSystem.cpp
        Private/OrbitCameraSystem.cpp
    HEADERS
        Include/Genesis/Physics/PhysicsComponents.h
        Include/Genesis/Physics/PhysicsBroadphase.h
        Include/Genesis/Physics/PhysicsNarrowphase.h
        Include/Genesis/Physics/PhysicsQueries.h
        Include/Genesis/Physics/PhysicsSystem.h
        Include/Genesis/Physics/CharacterControllerSystem.h
        Include/Genesis/Physics/OrbitCameraSystem.h
    PUBLIC_DEPS
        Genesis::Core
        Genesis::ECS
        Genesis::Scene
        Genesis::Gameplay
    PRIVATE_DEPS
        Genesis::JobSystem
        Genesis::Asset
)
