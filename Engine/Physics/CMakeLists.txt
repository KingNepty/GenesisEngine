# ============================================================================
# Genesis::Physics — Physics System
# ============================================================================
# Collision detection, rigid body dynamics, raycasting.
# Dependency: Genesis::Core, Genesis::ECS, Genesis::JobSystem
# ============================================================================

genesis_add_module(
    NAME Physics
    # SOURCES and HEADERS listed as files are created
    PUBLIC_DEPS
        Genesis::Core
        Genesis::ECS
    PRIVATE_DEPS
        Genesis::JobSystem
)
