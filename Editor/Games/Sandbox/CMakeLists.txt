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

# ── Compile GLSL → SPIR-V and copy to working directory ──────────────────────
find_program(GLSLC glslc HINTS "$ENV{VULKAN_SDK}/Bin")

set(SHADER_SRC_DIR "${CMAKE_SOURCE_DIR}/Engine/Renderer/Shaders")
set(SHADER_DST_DIR "${CMAKE_SOURCE_DIR}/Shaders")

file(GLOB_RECURSE SHADER_INCLUDE_SOURCES CONFIGURE_DEPENDS
    "${SHADER_SRC_DIR}/*.glslinc"
)

set(SHADER_SOURCES
    Triangle.vert.glsl
    Triangle.frag.glsl
    Bindless.vert.glsl
    BindlessSkinned.vert.glsl
    Bindless.frag.glsl
    GBuffer.frag.glsl
    LightingPass.frag.glsl
    DeferredLighting.frag.glsl
    DeferredMsaaResolve.frag.glsl
    TransparentRefraction.frag.glsl
    Skybox.frag.glsl
    DepthDebug.frag.glsl
    SSAO.frag.glsl
    SSAOBlur.frag.glsl
    SSAOComposite.frag.glsl
    BloomExtract.frag.glsl
    BloomComposite.frag.glsl
    TonemapDisplay.frag.glsl
    FXAA.frag.glsl
    TAA.frag.glsl
    SMAAEdge.frag.glsl
    SMAABlend.frag.glsl
    SMAA.frag.glsl
    Shadow.vert.glsl
    ShadowSkinned.vert.glsl
    EditorSelectionMask.vert.glsl
    Shadow.frag.glsl
    EditorSelectionId.frag.glsl
    EditorSelectionMask.frag.glsl
    EditorSelectionEdge.frag.glsl
    EditorSelectionComposite.frag.glsl
    RTShadow.comp.glsl
    ShadowTemporalAccum.comp.glsl
    ShadowSpatialDenoise.comp.glsl
)

set(SHADER_SPV_OUTPUTS "")
foreach(SHADER IN LISTS SHADER_SOURCES)
    string(REPLACE ".glsl" ".spv" SPV_NAME "${SHADER}")
    set(SPV_INPUT  "${SHADER_SRC_DIR}/${SHADER}")
    set(SPV_OUTPUT "${SHADER_DST_DIR}/${SPV_NAME}")

    # Extract shader stage from filename (e.g. "Shadow.vert.glsl" -> "vert")
    string(REGEX MATCH "\\.(vert|frag|comp|geom|tesc|tese)\\." _stage_match "${SHADER}")
    string(REGEX REPLACE "\\." "" SHADER_STAGE "${_stage_match}")

    add_custom_command(
        OUTPUT  "${SPV_OUTPUT}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${SHADER_DST_DIR}"
        COMMAND ${GLSLC} -I "${SHADER_SRC_DIR}" -fshader-stage=${SHADER_STAGE} "${SPV_INPUT}" -o "${SPV_OUTPUT}"
        DEPENDS "${SPV_INPUT}" ${SHADER_INCLUDE_SOURCES}
        COMMENT "Compiling ${SHADER} -> ${SPV_NAME}"
        VERBATIM
    )
    list(APPEND SHADER_SPV_OUTPUTS "${SPV_OUTPUT}")
endforeach()

add_custom_target(CompileShaders DEPENDS ${SHADER_SPV_OUTPUTS})
add_dependencies(Sandbox CompileShaders)
