# ============================================================================
# Genesis Engine — Engine Modules Umbrella
# ============================================================================
# Adds all engine modules in dependency order (leaves first, composites last).
# ============================================================================

message(STATUS "Configuring Genesis Engine modules:")

# Layer 1: Foundation
add_subdirectory(Core)

# Layer 2: Core Systems (no inter-dependencies)
add_subdirectory(Platform)
add_subdirectory(JobSystem)
add_subdirectory(ECS)
add_subdirectory(Renderer)
add_subdirectory(Asset)

# Layer 3: High-Level Systems
add_subdirectory(Scene)
add_subdirectory(Physics)
add_subdirectory(Gameplay)

# Layer 2: Orchestrator (depends on all above)
add_subdirectory(Runtime)
