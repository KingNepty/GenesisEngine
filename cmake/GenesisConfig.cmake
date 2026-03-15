# ============================================================================
# Genesis Engine — Compiler Configuration
# ============================================================================
# Included by root CMakeLists.txt. Sets compiler flags for all targets.
# ============================================================================

# ── Build Type (for single-config generators) ────────────────────────────────
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE "Debug" CACHE STRING "Build type" FORCE)
    set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS
        "Debug" "Release" "RelWithDebInfo" "Shipping"
    )
endif()

# ── MSVC Compiler Flags ──────────────────────────────────────────────────────
if(MSVC)
    # Warning level 4, treat warnings as errors in CI
    add_compile_options(
        /W4             # High warning level
        /permissive-    # Strict conformance mode
        /Zc:__cplusplus # Correct __cplusplus macro value
        /Zc:preprocessor # Standard-conforming preprocessor
        /utf-8          # Source and execution charset UTF-8
        /MP             # Multi-process compilation
    )

    # Disable RTTI and exceptions (engine-wide)
    # add_compile_options(/GR- /EHs-c-)  # Uncomment when Result<T,E> is implemented

    # Debug-specific
    add_compile_options("$<$<CONFIG:Debug>:/Od;/Zi;/RTC1>")

    # Release-specific
    add_compile_options("$<$<CONFIG:Release>:/O2;/Ob2;/DNDEBUG>")
    add_compile_options("$<$<CONFIG:RelWithDebInfo>:/O2;/Ob2;/Zi>")

    # Link-time optimization for Release
    add_compile_options("$<$<CONFIG:Release>:/GL>")
    add_link_options("$<$<CONFIG:Release>:/LTCG>")

    # Disable specific warnings
    add_compile_options(
        /wd4324   # structure was padded due to alignment specifier (expected)
    )

    # Define engine build configurations
    add_compile_definitions(
        "$<$<CONFIG:Debug>:GEN_DEBUG=1>"
        "$<$<CONFIG:Release>:GEN_RELEASE=1>"
        "$<$<CONFIG:RelWithDebInfo>:GEN_RELEASE=1;GEN_PROFILING=1>"
    )

    # Windows-specific defines
    add_compile_definitions(
        GEN_PLATFORM_WINDOWS=1
        WIN32_LEAN_AND_MEAN
        NOMINMAX        # Prevent Windows.h min/max macros
        _CRT_SECURE_NO_WARNINGS
    )

# ── Clang/GCC Compiler Flags ────────────────────────────────────────────────
elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    add_compile_options(
        -Wall -Wextra -Wpedantic
        -Wconversion -Wshadow -Wdouble-promotion
        -Wnon-virtual-dtor -Woverloaded-virtual
        -Wnull-dereference -Wformat=2
        -fno-exceptions -fno-rtti
    )

    add_compile_options("$<$<CONFIG:Debug>:-O0;-g3>")
    add_compile_options("$<$<CONFIG:Release>:-O3;-DNDEBUG>")
    add_compile_options("$<$<CONFIG:Release>:-flto>")
    add_link_options("$<$<CONFIG:Release>:-flto>")

    add_compile_definitions(
        "$<$<CONFIG:Debug>:GEN_DEBUG=1>"
        "$<$<CONFIG:Release>:GEN_RELEASE=1>"
    )
endif()

# ── Platform Detection ───────────────────────────────────────────────────────
if(WIN32)
    add_compile_definitions(GEN_PLATFORM_WINDOWS=1)
elseif(UNIX AND NOT APPLE)
    add_compile_definitions(GEN_PLATFORM_LINUX=1)
elseif(APPLE)
    add_compile_definitions(GEN_PLATFORM_MACOS=1)
endif()

# ── Architecture Detection ───────────────────────────────────────────────────
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    add_compile_definitions(GEN_ARCH_X64=1)
elseif(CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR "Genesis requires 64-bit architecture")
endif()

message(STATUS "Genesis Engine v${PROJECT_VERSION}")
message(STATUS "  Compiler: ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
message(STATUS "  Standard: C++${CMAKE_CXX_STANDARD}")
message(STATUS "  Platform: ${CMAKE_SYSTEM_NAME}")
message(STATUS "  Arch:     ${CMAKE_SYSTEM_PROCESSOR}")
