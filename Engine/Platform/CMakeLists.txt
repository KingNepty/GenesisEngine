# ============================================================================
# Genesis::Platform — Platform Abstraction Layer
# ============================================================================
# Window, input, file I/O, timer, threading primitives.
# Dependency: Genesis::Core, GLFW (private)
# ============================================================================

genesis_add_module(
    NAME Platform
    SOURCES
        Private/Timer.cpp
        Private/Threading.cpp
        Private/FileSystem.cpp
        Private/FileWatcher.cpp
        Private/Window.cpp
        Private/Input.cpp
        Private/Platform.cpp
    HEADERS
        Include/Genesis/Platform/Timer.h
        Include/Genesis/Platform/Threading.h
        Include/Genesis/Platform/FileSystem.h
        Include/Genesis/Platform/FileWatcher.h
        Include/Genesis/Platform/Window.h
        Include/Genesis/Platform/Input.h
        Include/Genesis/Platform/Platform.h
    PUBLIC_DEPS
        Genesis::Core
    PRIVATE_DEPS
        glfw
)
