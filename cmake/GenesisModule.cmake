# ============================================================================
# Genesis Engine — Module Helper Functions
# ============================================================================
# Provides genesis_add_module() to standardize module creation.
# ============================================================================

# genesis_add_module(
#   NAME        <module_name>       e.g., "Core", "Renderer", "ECS"
#   PCH         <header_path>       Optional target-local precompiled header relative to module root
#   SOURCES     <src1> <src2> ...   All .cpp files (explicit, no GLOB)
#   HEADERS     <hdr1> <hdr2> ...   All .h files (explicit, no GLOB)
#   PUBLIC_DEPS <dep1> <dep2> ...   PUBLIC target_link_libraries
#   PRIVATE_DEPS <dep1> <dep2> ...  PRIVATE target_link_libraries
# )
#
# Creates:
#   - Library target:  Genesis<NAME>       (e.g., GenesisCore)
#   - Alias target:    Genesis::<NAME>     (e.g., Genesis::Core)
#   - Include dirs:    Include/ as PUBLIC, Private/ as PRIVATE
#
function(genesis_add_module)
    # Parse arguments
    set(oneValueArgs NAME PCH)
    set(multiValueArgs SOURCES HEADERS PUBLIC_DEPS PRIVATE_DEPS)
    cmake_parse_arguments(MOD "" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    if(NOT MOD_NAME)
        message(FATAL_ERROR "genesis_add_module: NAME is required")
    endif()

    set(TARGET_NAME "Genesis${MOD_NAME}")

    # Create static library
    if(MOD_SOURCES)
        add_library(${TARGET_NAME} STATIC ${MOD_SOURCES} ${MOD_HEADERS})
    else()
        # Header-only or empty placeholder module
        add_library(${TARGET_NAME} STATIC)
        # Add a dummy source to avoid CMake error on empty STATIC libs
        file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/genesis_${MOD_NAME}_placeholder.cpp"
            "// Genesis::${MOD_NAME} placeholder — replace with real sources\n"
        )
        target_sources(${TARGET_NAME} PRIVATE
            "${CMAKE_CURRENT_BINARY_DIR}/genesis_${MOD_NAME}_placeholder.cpp"
        )
    endif()

    # Alias for clean dependency syntax: Genesis::Core, Genesis::ECS, etc.
    add_library(Genesis::${MOD_NAME} ALIAS ${TARGET_NAME})

    # Include directories
    # Public:  Include/ (visible to dependents — contains Include/Genesis/<Module>/)
    # Private: Private/ (only visible within this module)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/Include")
        target_include_directories(${TARGET_NAME}
            PUBLIC  "${CMAKE_CURRENT_SOURCE_DIR}/Include"
        )
    endif()

    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/Private")
        target_include_directories(${TARGET_NAME}
            PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Private"
        )
    endif()

    # Link dependencies
    if(MOD_PUBLIC_DEPS)
        target_link_libraries(${TARGET_NAME} PUBLIC ${MOD_PUBLIC_DEPS})
    endif()

    if(MOD_PRIVATE_DEPS)
        target_link_libraries(${TARGET_NAME} PRIVATE ${MOD_PRIVATE_DEPS})
    endif()

    if(MOD_PCH)
        target_precompile_headers(${TARGET_NAME}
            PRIVATE
                "$<$<COMPILE_LANGUAGE:CXX>:${CMAKE_CURRENT_SOURCE_DIR}/${MOD_PCH}>"
        )
    endif()

    # Apply standard properties
    set_target_properties(${TARGET_NAME} PROPERTIES
        CXX_STANDARD 20
        CXX_STANDARD_REQUIRED ON
        CXX_EXTENSIONS OFF
        FOLDER "Engine/${MOD_NAME}"
    )

    message(STATUS "  Module: Genesis::${MOD_NAME}")
endfunction()
