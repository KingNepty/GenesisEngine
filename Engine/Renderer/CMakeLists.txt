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
