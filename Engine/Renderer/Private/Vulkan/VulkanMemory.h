#pragma once

/// @file VulkanMemory.h
/// @brief GPU memory management via Vulkan Memory Allocator (VMA).
/// @details Wraps VMA for buffer and image allocation. Provides typed
///          buffer creation helpers and persistent mapped staging buffers.

#include <Genesis/Core/Types.h>
#include <Genesis/Renderer/RHI.h>
#include <vulkan/vulkan.h>

// Forward-declare VMA types to avoid exposing the full header
struct VmaAllocator_T;
using VmaAllocator = VmaAllocator_T*;
struct VmaAllocation_T;
using VmaAllocation = VmaAllocation_T*;

namespace Genesis::Render
{

class VulkanDevice;

/// @brief Allocated GPU buffer with its VMA allocation.
struct VulkanBuffer
{
    VkBuffer       buffer     = VK_NULL_HANDLE;
    VmaAllocation  allocation = nullptr;
    VkDeviceSize   size       = 0;
    void*          mappedData = nullptr;  ///< Non-null if persistently mapped.
};

/// @brief Allocated GPU image with its VMA allocation.
struct VulkanImage
{
    VkImage        image      = VK_NULL_HANDLE;
    VmaAllocation  allocation = nullptr;
    VkImageView    view       = VK_NULL_HANDLE;
    VkExtent3D     extent     = {0, 0, 0};
    VkFormat       format     = VK_FORMAT_UNDEFINED;
};

/// @brief GPU memory allocator backed by VMA.
///
/// Owns the VmaAllocator and provides buffer/image creation/destruction.
/// All GPU memory goes through this class — no raw vkAllocateMemory.
class VulkanMemory
{
public:
    VulkanMemory() = default;
    ~VulkanMemory();

    VulkanMemory(const VulkanMemory&) = delete;
    VulkanMemory& operator=(const VulkanMemory&) = delete;

    /// @brief Initializes VMA allocator.
    [[nodiscard]] bool Initialize(VulkanDevice* device);

    /// @brief Destroys the VMA allocator and all outstanding allocations.
    void Shutdown();

    // ── Buffer Operations ───────────────────────────────────────────────────

    /// @brief Creates a GPU buffer with VMA allocation.
    /// @param size Buffer size in bytes.
    /// @param vkUsage Vulkan buffer usage flags.
    /// @param location Memory location preference.
    /// @return Allocated buffer, or empty buffer on failure.
    [[nodiscard]] VulkanBuffer CreateBuffer(
        VkDeviceSize size,
        VkBufferUsageFlags vkUsage,
        MemoryLocation location);

    /// @brief Creates a buffer and immediately uploads data.
    /// @param data Source data pointer.
    /// @param size Data size in bytes.
    /// @param vkUsage Vulkan buffer usage flags (VK_BUFFER_USAGE_TRANSFER_DST_BIT added automatically).
    /// @param cmd Command buffer for the transfer commands.
    /// @return Device-local buffer with data uploaded via staging.
    [[nodiscard]] VulkanBuffer CreateBufferWithData(
        const void* data,
        VkDeviceSize size,
        VkBufferUsageFlags vkUsage,
        VkCommandBuffer cmd);

    /// @brief Destroys a buffer and frees its VMA allocation.
    void DestroyBuffer(VulkanBuffer& buffer);

    /// @brief Destroys buffers deferred during staging uploads.
    /// @details Call only after GPU completion for submitted upload work.
    void FlushDeferredBufferDestroys();

    // ── Image Operations ────────────────────────────────────────────────────

    /// @brief Creates a GPU image with VMA allocation.
    [[nodiscard]] VulkanImage CreateImage(
        VkExtent3D extent,
        VkFormat format,
        VkImageUsageFlags usage,
        u32 mipLevels = 1,
        VkSampleCountFlagBits sampleCount = VK_SAMPLE_COUNT_1_BIT);

    /// @brief Creates a VkImageView for an existing image.
    [[nodiscard]] VkImageView CreateImageView(
        VkImage image,
        VkFormat format,
        VkImageAspectFlags aspectFlags,
        u32 baseMipLevel = 0,
        u32 mipLevelCount = 1,
        VkComponentMapping components =
        {
            VK_COMPONENT_SWIZZLE_IDENTITY,
            VK_COMPONENT_SWIZZLE_IDENTITY,
            VK_COMPONENT_SWIZZLE_IDENTITY,
            VK_COMPONENT_SWIZZLE_IDENTITY
        });

    /// @brief Creates a GPU image and immediately uploads pixel data via a staging buffer.
    /// @param data        Source pixel data pointer.
    /// @param dataSize    Size of pixel data in bytes.
    /// @param extent      Width/Height/Depth of the image (depth=1 for 2D).
    /// @param format      Pixel format (e.g., VK_FORMAT_R8G8B8A8_SRGB).
    /// @param usage       Image usage flags (VK_IMAGE_USAGE_SAMPLED_BIT added automatically).
    /// @param cmd         One-time command buffer for the upload.
    /// @return Uploaded image in SHADER_READ_ONLY_OPTIMAL layout, or empty on failure.
    [[nodiscard]] VulkanImage CreateImageWithData(
        const void* data,
        VkDeviceSize dataSize,
        VkExtent3D extent,
        VkFormat format,
        VkImageUsageFlags usage,
        VkCommandBuffer cmd);

    /// @brief Destroys an image and its view.
    void DestroyImage(VulkanImage& image);

    // ── Utility ─────────────────────────────────────────────────────────────

    /// @brief Uploads data to an existing device-local buffer using a staging buffer.
    void UploadToBuffer(VulkanBuffer& dst, const void* data, VkDeviceSize size, VkCommandBuffer cmd);

    /// @brief Inserts a pipeline barrier that transitions an image layout.
    static void TransitionImageLayout(
        VkCommandBuffer cmd,
        VkImage image,
        VkImageLayout oldLayout,
        VkImageLayout newLayout,
        VkPipelineStageFlags2 srcStage,
        VkAccessFlags2 srcAccess,
        VkPipelineStageFlags2 dstStage,
        VkAccessFlags2 dstAccess,
        VkImageAspectFlags aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
        u32 baseMipLevel = 0,
        u32 mipLevelCount = 1);

    [[nodiscard]] VmaAllocator Allocator() const { return m_allocator; }

private:
    static constexpr u32 kMaxDeferredBuffers = 32;

    VulkanBuffer  m_deferredBuffers[kMaxDeferredBuffers]{};
    u32           m_deferredBufferCount = 0;

    VulkanDevice* m_device    = nullptr;
    VmaAllocator  m_allocator = nullptr;
};

} // namespace Genesis::Render
