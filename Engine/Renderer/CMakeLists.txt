# ============================================================================
# Genesis::Renderer — Rendering System
# ============================================================================
# RHI abstraction, Vulkan backend, frame graph, shaders, descriptors.
# Dependency: Genesis::Core, Genesis::Platform, Vulkan SDK, VMA, SPIRV-Reflect
# NOTE: Renderer depends on Platform ONLY for WindowHandle (opaque handle).
# ============================================================================

genesis_add_module(
    NAME Renderer
    PCH Private/RendererPch.h
    SOURCES
        Private/Vulkan/VulkanDevice.cpp
        Private/Vulkan/VulkanSwapchain.cpp
        Private/Vulkan/VulkanSync.cpp
        Private/Vulkan/VulkanCommands.cpp
        Private/Vulkan/VulkanMemory.cpp
        Private/Vulkan/VulkanShader.cpp
        Private/Vulkan/VulkanPipeline.cpp
        Private/Vulkan/VulkanDescriptors.cpp
        Private/Vulkan/VulkanBindless.cpp
        Private/Vulkan/VulkanRTCapability.cpp
        Private/Vulkan/VulkanAccelStructure.cpp
        Private/Vulkan/VulkanRTShadows.cpp
        Private/Vulkan/VulkanShadowDenoiser.cpp
        Private/Vulkan/FrameGraph.cpp
        Private/Vulkan/Renderer.cpp
        Private/ImGuiStyle.cpp
    HEADERS
        Include/Genesis/Renderer/Renderer.h
        Include/Genesis/Renderer/RHI.h
        Include/Genesis/Renderer/ShadowTypes.h
        Include/Genesis/Renderer/FrameGraph.h
        Private/RendererPch.h
        Private/Vulkan/VulkanDevice.h
        Private/Vulkan/VulkanSwapchain.h
        Private/Vulkan/VulkanSync.h
        Private/Vulkan/VulkanCommands.h
        Private/Vulkan/VulkanMemory.h
        Private/Vulkan/VulkanShader.h
        Private/Vulkan/VulkanPipeline.h
        Private/Vulkan/VulkanDescriptors.h
        Private/Vulkan/VulkanBindless.h
        Private/Vulkan/VulkanRTCapability.h
        Private/Vulkan/VulkanAccelStructure.h
        Private/Vulkan/VulkanRTShadows.h
        Private/Vulkan/VulkanShadowDenoiser.h
    PUBLIC_DEPS
        Genesis::Core
    PRIVATE_DEPS
        Genesis::Platform
        Vulkan::Vulkan
        GPUOpen::VulkanMemoryAllocator
        spirv-reflect-static
        glfw
        imgui_impl
)

if(MSVC)
    # Renderer.cpp is a very large TU; limiting Debug parallel CL workers avoids
    # intermittent compiler/pagefile exhaustion on constrained machines.
    target_compile_options(GenesisRenderer PRIVATE "$<$<CONFIG:Debug>:/MP1>")
    target_compile_options(GenesisRenderer PRIVATE "$<$<CONFIG:Debug>:/bigobj;/Zm300>")
endif()

# ── Shared GLSL -> SPIR-V compilation for runtime consumers ──────────────────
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
    BindlessGrass.vert.glsl
    BindlessGrassShadow.vert.glsl
    Bindless.frag.glsl
    Terrain.vert.glsl
    Terrain.frag.glsl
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
    ProceduralGrassGenerate.comp.glsl
)

set(SHADER_SPV_OUTPUTS "")
foreach(SHADER IN LISTS SHADER_SOURCES)
    string(REPLACE ".glsl" ".spv" SPV_NAME "${SHADER}")
    set(SPV_INPUT  "${SHADER_SRC_DIR}/${SHADER}")
    set(SPV_OUTPUT "${SHADER_DST_DIR}/${SPV_NAME}")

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
add_dependencies(GenesisRenderer CompileShaders)
