# ============================================================================
# Genesis Engine — Root CMakeLists.txt
# ============================================================================
# Build: cmake -B build -G "Visual Studio 18 2026" -A x64
#        cmake --build build --config Debug
# ============================================================================

cmake_minimum_required(VERSION 3.28)

project(Genesis
    VERSION 0.1.0
    LANGUAGES CXX C
    DESCRIPTION "Genesis Game Engine"
)

# ── Global Settings ──────────────────────────────────────────────────────────

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

string(REPLACE "\\" "/" GENESIS_SOURCE_DIR_NORMALIZED "${CMAKE_SOURCE_DIR}")
add_compile_definitions(GENESIS_SOURCE_DIR="${GENESIS_SOURCE_DIR_NORMALIZED}")

# Export compile_commands.json for Cursor/clangd
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Output directories
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

# ── CMake Modules ────────────────────────────────────────────────────────────

list(APPEND CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/cmake")
include(cmake/GenesisConfig.cmake)
include(cmake/GenesisModule.cmake)

# ── External Dependencies ────────────────────────────────────────────────────

add_subdirectory(External/glm)

# GLFW — Windowing and input library (fetched at configure time)
include(FetchContent)
set(FETCHCONTENT_UPDATES_DISCONNECTED ON CACHE BOOL "Disable FetchContent update steps during configure" FORCE)
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
    glfw
    GIT_REPOSITORY https://github.com/glfw/glfw.git
    GIT_TAG        3.4
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(glfw)

# Vulkan SDK — required for rendering
find_package(Vulkan REQUIRED)
message(STATUS "  Vulkan SDK: ${Vulkan_LIBRARY}")
message(STATUS "  Vulkan Include: ${Vulkan_INCLUDE_DIR}")

# VMA — Vulkan Memory Allocator (header-only)
FetchContent_Declare(
    vma
    GIT_REPOSITORY https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator.git
    GIT_TAG        v3.1.0
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(vma)

# SPIRV-Reflect — shader reflection library
FetchContent_Declare(
    spirv-reflect
    GIT_REPOSITORY https://github.com/KhronosGroup/SPIRV-Reflect.git
    GIT_TAG        vulkan-sdk-1.3.296.0
    GIT_SHALLOW    TRUE
)
set(SPIRV_REFLECT_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SPIRV_REFLECT_EXECUTABLE OFF CACHE BOOL "" FORCE)
set(SPIRV_REFLECT_STATIC_LIB ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(spirv-reflect)

# Dear ImGui — Immediate-mode GUI (docking branch)
FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG        v1.91.8-docking
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(imgui)

# Tracy profiler
FetchContent_Declare(
    tracy
    GIT_REPOSITORY https://github.com/wolfpld/tracy.git
    GIT_TAG        v0.13.1
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(tracy)

# Global profiling enablement
add_compile_definitions(TRACY_ENABLE)
include_directories("${tracy_SOURCE_DIR}/public")

# Build ImGui as a static library with Vulkan + GLFW backends
set(IMGUI_SRC_DIR "${imgui_SOURCE_DIR}")
add_library(imgui_impl STATIC
    "${IMGUI_SRC_DIR}/imgui.cpp"
    "${IMGUI_SRC_DIR}/imgui_demo.cpp"
    "${IMGUI_SRC_DIR}/imgui_draw.cpp"
    "${IMGUI_SRC_DIR}/imgui_tables.cpp"
    "${IMGUI_SRC_DIR}/imgui_widgets.cpp"
    "${IMGUI_SRC_DIR}/backends/imgui_impl_glfw.cpp"
    "${IMGUI_SRC_DIR}/backends/imgui_impl_vulkan.cpp"
)
target_include_directories(imgui_impl PUBLIC
    "${IMGUI_SRC_DIR}"
    "${IMGUI_SRC_DIR}/backends"
)
target_link_libraries(imgui_impl PUBLIC
    Vulkan::Vulkan
    glfw
)
set_target_properties(imgui_impl PROPERTIES
    FOLDER "External/ImGui"
)

# ImGuizmo — gizmo manipulation library for ImGui
FetchContent_Declare(
    imguizmo
    GIT_REPOSITORY https://github.com/CedricGuillemet/ImGuizmo.git
    GIT_TAG        master
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(imguizmo)

if(TARGET imguizmo)
    target_include_directories(imguizmo PRIVATE "${IMGUI_SRC_DIR}")
endif()

# Add ImGuizmo source into imgui_impl (it depends on imgui internals)
target_sources(imgui_impl PRIVATE "${imguizmo_SOURCE_DIR}/src/ImGuizmo.cpp")
target_include_directories(imgui_impl PUBLIC "${imguizmo_SOURCE_DIR}/src")

# stb — header-only image loading library
FetchContent_Declare(
    stb
    GIT_REPOSITORY https://github.com/nothings/stb.git
    GIT_TAG        master
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(stb)

# Create a header-only interface target for stb
add_library(stb_headers INTERFACE)
target_include_directories(stb_headers INTERFACE "${stb_SOURCE_DIR}")

# Lua — embeddable scripting runtime
FetchContent_Declare(
    lua
    GIT_REPOSITORY https://github.com/lua/lua.git
    GIT_TAG        v5.4.8
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(lua)

add_library(genesis_lua STATIC
    "${lua_SOURCE_DIR}/lapi.c"
    "${lua_SOURCE_DIR}/lauxlib.c"
    "${lua_SOURCE_DIR}/lbaselib.c"
    "${lua_SOURCE_DIR}/lcode.c"
    "${lua_SOURCE_DIR}/lcorolib.c"
    "${lua_SOURCE_DIR}/lctype.c"
    "${lua_SOURCE_DIR}/ldblib.c"
    "${lua_SOURCE_DIR}/ldebug.c"
    "${lua_SOURCE_DIR}/ldo.c"
    "${lua_SOURCE_DIR}/ldump.c"
    "${lua_SOURCE_DIR}/lfunc.c"
    "${lua_SOURCE_DIR}/lgc.c"
    "${lua_SOURCE_DIR}/linit.c"
    "${lua_SOURCE_DIR}/liolib.c"
    "${lua_SOURCE_DIR}/llex.c"
    "${lua_SOURCE_DIR}/lmathlib.c"
    "${lua_SOURCE_DIR}/lmem.c"
    "${lua_SOURCE_DIR}/loadlib.c"
    "${lua_SOURCE_DIR}/lobject.c"
    "${lua_SOURCE_DIR}/lopcodes.c"
    "${lua_SOURCE_DIR}/loslib.c"
    "${lua_SOURCE_DIR}/lparser.c"
    "${lua_SOURCE_DIR}/lstate.c"
    "${lua_SOURCE_DIR}/lstring.c"
    "${lua_SOURCE_DIR}/lstrlib.c"
    "${lua_SOURCE_DIR}/ltable.c"
    "${lua_SOURCE_DIR}/ltablib.c"
    "${lua_SOURCE_DIR}/ltm.c"
    "${lua_SOURCE_DIR}/lundump.c"
    "${lua_SOURCE_DIR}/lutf8lib.c"
    "${lua_SOURCE_DIR}/lvm.c"
    "${lua_SOURCE_DIR}/lzio.c"
)
target_include_directories(genesis_lua PUBLIC "${lua_SOURCE_DIR}")
if(MSVC)
    target_compile_definitions(genesis_lua PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
set_target_properties(genesis_lua PROPERTIES FOLDER "External/Lua")
add_library(Genesis::Lua ALIAS genesis_lua)

# Assimp — model import library (tools-only; not linked into runtime engine)
set(ASSIMP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(ASSIMP_BUILD_ASSIMP_TOOLS OFF CACHE BOOL "" FORCE)
set(ASSIMP_INSTALL OFF CACHE BOOL "" FORCE)
set(ASSIMP_WARNINGS_AS_ERRORS OFF CACHE BOOL "" FORCE)
if(POLICY CMP0175)
    set(CMAKE_POLICY_DEFAULT_CMP0175 OLD)
endif()
FetchContent_Declare(
    assimp
    GIT_REPOSITORY https://github.com/assimp/assimp.git
    GIT_TAG        v5.4.3
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(assimp)

if(MSVC)
    foreach(_assimp_target IN ITEMS zlibstatic assimp)
        if(TARGET ${_assimp_target})
            get_target_property(_assimp_opts ${_assimp_target} COMPILE_OPTIONS)
            if(_assimp_opts)
                list(FILTER _assimp_opts EXCLUDE REGEX "^/source-charset:.*")
                list(FILTER _assimp_opts EXCLUDE REGEX "^/execution-charset:.*")
                set_target_properties(${_assimp_target} PROPERTIES COMPILE_OPTIONS "${_assimp_opts}")
            endif()
        endif()
    endforeach()
endif()

# ── Engine Modules ───────────────────────────────────────────────────────────

add_subdirectory(Engine)

# ── Editor ───────────────────────────────────────────────────────────────────

add_subdirectory(Editor)

# ── Game Projects ────────────────────────────────────────────────────────────

add_subdirectory(Editor/Games/Sandbox)

# ── Tools ────────────────────────────────────────────────────────────────────

add_subdirectory(Tools)
