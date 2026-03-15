# ============================================================================
# GenesisImporter — Offline .gena asset conversion tool
# ============================================================================

add_executable(GenesisImporter
    Main.cpp
)

target_include_directories(GenesisImporter PRIVATE
    "${CMAKE_SOURCE_DIR}/Engine/Core/Include"
    "${CMAKE_SOURCE_DIR}/Engine/Asset/Include"
)

if(TARGET assimp::assimp)
    set(GENESIS_ASSIMP_TARGET assimp::assimp)
elseif(TARGET assimp)
    set(GENESIS_ASSIMP_TARGET assimp)
else()
    message(FATAL_ERROR "GenesisImporter: Assimp target not found")
endif()

target_link_libraries(GenesisImporter PRIVATE
    ${GENESIS_ASSIMP_TARGET}
    stb_headers
)

set_target_properties(GenesisImporter PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    FOLDER "Tools"
)
