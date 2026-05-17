#pragma once

/// @file VulkanPipeline.h
/// @brief Pipeline state object creation and caching.
/// @details Auto-generates pipeline layouts from shader reflection data.
///          Caches pipelines by hashed PipelineStateDesc for zero per-frame
///          allocation. Uses Vulkan 1.3 dynamic rendering (no VkRenderPass).

#include <Genesis/Core/Types.h>
#include <Genesis/Renderer/RHI.h>
#include <vulkan/vulkan.h>

namespace Genesis::Render
{

class VulkanDevice;
class VulkanShader;
struct ShaderModule;
struct ShaderReflectionData;

/// @brief Descriptor for graphics pipeline creation.
///
/// All fields needed to fully define a graphics pipeline. The struct is
/// hashable for pipeline caching.
struct GraphicsPipelineDesc
{
    ShaderModule*        vertexShader   = nullptr;
    ShaderModule*        fragmentShader = nullptr;

    PrimitiveTopology    topology       = PrimitiveTopology::TriangleList;
    RasterizationState   raster;
    DepthStencilState    depthStencil;
    BlendAttachment      blend;

    static constexpr u32 kMaxColorAttachments = 8;
    VkFormat             colorFormat    = VK_FORMAT_B8G8R8A8_SRGB;
    VkFormat             colorFormats[kMaxColorAttachments]{};
    u32                  colorAttachmentCount = 0;
    VkFormat             depthFormat    = VK_FORMAT_UNDEFINED;
    VkSampleCountFlagBits sampleCount   = VK_SAMPLE_COUNT_1_BIT;

    /// @brief Optional explicit vertex binding stride in bytes.
    /// @details When zero, stride is inferred from reflected vertex attributes.
    u32                  vertexBindingStride = 0;

    /// @brief Non-zero: add a second per-instance vertex binding (binding 1).
    /// @details Vertex attributes at locations >= instanceVertexFirstLocation are
    ///          assigned to binding 1 with VK_VERTEX_INPUT_RATE_INSTANCE and their
    ///          offsets are recomputed starting from zero.
    u32                  instanceVertexBindingStride = 0;

    /// @brief First vertex attribute location that belongs to the instance binding.
    u32                  instanceVertexFirstLocation = 4;

    /// @brief If non-null, skip auto-generated layout and use this instead.
    /// @details The caller retains ownership — VulkanPipeline will NOT destroy
    ///          this layout when DestroyPipeline() is called.
    VkPipelineLayout     overridePipelineLayout = VK_NULL_HANDLE;
};

/// @brief A cached pipeline — VkPipeline + its layout.
struct CachedPipeline
{
    VkPipeline       pipeline = VK_NULL_HANDLE;
    VkPipelineLayout layout   = VK_NULL_HANDLE;
};

/// @brief Graphics pipeline manager — creates and caches PSOs.
///
/// Pipeline layouts are auto-generated from merged shader reflection data.
/// Created pipelines use Vulkan 1.3 dynamic rendering (no VkRenderPass).
///
/// For Phase 7, this provides a simple API:
///   - CreateGraphicsPipeline() from a desc + shader pair
///   - BindPipeline() sets the pipeline as active for the current command buffer
///   - DestroyPipeline() releases resources
class VulkanPipeline
{
public:
    VulkanPipeline() = default;
    ~VulkanPipeline();

    VulkanPipeline(const VulkanPipeline&) = delete;
    VulkanPipeline& operator=(const VulkanPipeline&) = delete;

    /// @brief Initializes the pipeline system.
    [[nodiscard]] bool Initialize(VulkanDevice* device, VulkanShader* shader);

    /// @brief Destroys all cached pipelines and layouts.
    void Shutdown();

    /// @brief Creates a graphics pipeline from a descriptor.
    /// @return A valid CachedPipeline or empty on failure.
    [[nodiscard]] CachedPipeline CreateGraphicsPipeline(const GraphicsPipelineDesc& desc);

    /// @brief Destroys a previously created pipeline.
    void DestroyPipeline(CachedPipeline& pipeline);

    /// @brief Binds a pipeline to the given command buffer.
    static void BindPipeline(VkCommandBuffer cmd, const CachedPipeline& pipeline);

private:
    /// @brief Auto-generates a VkPipelineLayout from merged reflection data.
    [[nodiscard]] VkPipelineLayout CreatePipelineLayout(const ShaderReflectionData& reflection);

    VulkanDevice*  m_device  = nullptr;
    VulkanShader*  m_shader  = nullptr;

    // Simple inline storage for cached layouts (max 8 for Phase 7)
    static constexpr u32 kMaxCachedLayouts = 12;
    VkPipelineLayout     m_cachedLayouts[kMaxCachedLayouts]{};
    u32                  m_layoutCount = 0;

    static constexpr u32 kMaxCachedPipelines = 24;
    VkPipeline           m_cachedPipelines[kMaxCachedPipelines]{};
    u32                  m_pipelineCount = 0;
};

} // namespace Genesis::Render
