# ============================================================================
# Sandbox — Test Game Project
# ============================================================================
# Minimal game executable that links against the Genesis engine.
# This is the primary development testbed.
# ============================================================================

add_executable(Sandbox
    Private/Main.cpp
)

target_link_libraries(Sandbox
    PRIVATE Genesis::Runtime
)

set_target_properties(Sandbox PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    FOLDER "Games/Sandbox"
    VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
)

# Avoid LNK1168 when a previous Sandbox instance is still running.
if(WIN32)
    add_custom_command(TARGET Sandbox PRE_LINK
        COMMAND powershell -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command "if (Get-Process -Name Sandbox -ErrorAction SilentlyContinue) { Stop-Process -Name Sandbox -Force }"
        VERBATIM
    )
endif()

add_dependencies(Sandbox CompileShaders)
