# ============================================================================
# Genesis::Runtime — Engine Orchestrator
# ============================================================================
# Main loop, module lifecycle, engine context, render preparation.
# Dependency: Genesis::Core, Genesis::Platform, Genesis::JobSystem,
#             Genesis::ECS, Genesis::Renderer, Genesis::Scene, Genesis::Asset
# NOTE: Runtime is the sole composition point (R-ARCH-10). It is the only
#       module allowed to depend on multiple Layer 2/3 modules.
# ============================================================================

genesis_add_module(
    NAME Runtime
    PCH Private/RuntimePch.h
    SOURCES
        Private/AssetManager.cpp
        Private/EngineConfig.cpp
        Private/EngineContext.cpp
        Private/MaterialResolver.cpp
        Private/MainLoop.cpp
        Private/ModuleManager.cpp
        Private/RenderPrepSystem.cpp
        Private/LuaScriptSystem.cpp
        Private/AnimatorEventSystem.cpp
        Private/VisualScriptSystem.cpp
        Private/FlyCamera.cpp
        Private/DebugOverlay.cpp
        Private/Profiling/ProfilerManager.cpp
        ${tracy_SOURCE_DIR}/public/TracyClient.cpp
    HEADERS
        Include/Genesis/Runtime/AssetManager.h
        Include/Genesis/Runtime/EngineConfig.h
        Include/Genesis/Runtime/EngineContext.h
        Include/Genesis/Runtime/MaterialResolver.h
        Include/Genesis/Runtime/MainLoop.h
        Include/Genesis/Runtime/ModuleManager.h
        Include/Genesis/Runtime/RenderPrepSystem.h
        Include/Genesis/Runtime/LuaScriptSystem.h
        Include/Genesis/Runtime/AnimatorEventSystem.h
        Include/Genesis/Runtime/VisualScriptSystem.h
        Include/Genesis/Runtime/FlyCamera.h
        Include/Genesis/Runtime/DebugOverlay.h
        Include/Genesis/Runtime/Profiling/CPUTimer.h
        Include/Genesis/Runtime/Profiling/GPUTimer.h
        Include/Genesis/Runtime/Profiling/ProfilerManager.h
        Private/RuntimePch.h
    PUBLIC_DEPS
        Genesis::Core
        Genesis::Platform
        Genesis::JobSystem
        Genesis::ECS
        Genesis::Renderer
        Genesis::Asset
        Genesis::Scene
        Genesis::Gameplay
        Genesis::Physics
    PRIVATE_DEPS
        imgui_impl
        Genesis::Lua
)

set_source_files_properties(
    ${tracy_SOURCE_DIR}/public/TracyClient.cpp
    PROPERTIES SKIP_PRECOMPILE_HEADERS ON
)
