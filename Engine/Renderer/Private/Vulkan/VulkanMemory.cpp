/// @file VulkanMemory.cpp
/// @brief GPU memory management via VMA implementation.

// VMA implementation — must be defined in exactly one .cpp
#define VMA_IMPLEMENTATION
#define VMA_STATIC_VULKAN_FUNCTIONS 1
#define VMA_DYNAMIC_VULKAN_FUNCTIONS 0
#include <vk_mem_alloc.h>

#include "VulkanMemory.h"
#include "VulkanDevice.h"

#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Log/Log.h>

#include <cstring>

namespace Genesis::Render
{

VulkanMemory::~VulkanMemory()
{
    Shutdown();
}

bool VulkanMemory::Initialize(VulkanDevice* device)
{
    GEN_ASSERT(device != nullptr, "Device must be valid");
    m_device = device;

    VmaAllocatorCreateInfo allocatorInfo{};
    allocatorInfo.physicalDevice = device->PhysicalDevice();
    allocatorInfo.device         = device->Device();
    allocatorInfo.instance       = device->Instance();
    allocatorInfo.vulkanApiVersion = VK_API_VERSION_1_3;
    allocatorInfo.flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;

    VkResult result = vmaCreateAllocator(&allocatorInfo, &m_allocator);
    if (result != VK_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create VMA allocator (VkResult=%d)", static_cast<i32>(result));
        return false;
    }

    GEN_LOG_INFO(Core::Log::Category::Renderer, "VMA allocator initialized");
    return true;
}

void VulkanMemory::Shutdown()
{
    FlushDeferredBufferDestroys();

    if (m_allocator != nullptr)
    {
        vmaDestroyAllocator(m_allocator);
        m_allocator = nullptr;
    }
    m_device = nullptr;
}

// ── Buffer Operations ───────────────────────────────────────────────────────

VulkanBuffer VulkanMemory::CreateBuffer(
    VkDeviceSize size,
    VkBufferUsageFlags vkUsage,
    MemoryLocation location)
{
    VulkanBuffer result{};
    result.size = size;

    VkBufferCreateInfo bufferInfo{};
    bufferInfo.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size        = size;
    bufferInfo.usage       = vkUsage;
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VmaAllocationCreateInfo allocInfo{};

    switch (location)
    {
    case MemoryLocation::DeviceLocal:
        allocInfo.usage = VMA_MEMORY_USAGE_GPU_ONLY;
        break;
    case MemoryLocation::HostVisible:
        allocInfo.usage = VMA_MEMORY_USAGE_CPU_TO_GPU;
        allocInfo.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;
        break;
    case MemoryLocation::HostCoherent:
        allocInfo.usage = VMA_MEMORY_USAGE_CPU_TO_GPU;
        allocInfo.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;
        allocInfo.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        break;
    }

    VmaAllocationInfo allocationInfo{};
    VkResult vkResult = vmaCreateBuffer(
        m_allocator, &bufferInfo, &allocInfo,
        &result.buffer, &result.allocation, &allocationInfo);

    if (vkResult != VK_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create buffer (size=%llu, VkResult=%d)",
            static_cast<unsigned long long>(size), static_cast<i32>(vkResult));
        result = {};
        return result;
    }

    // Store mapped pointer if host-visible
    if (location != MemoryLocation::DeviceLocal)
    {
        result.mappedData = allocationInfo.pMappedData;
    }

    return result;
}

VulkanBuffer VulkanMemory::CreateBufferWithData(
    const void* data,
    VkDeviceSize size,
    VkBufferUsageFlags vkUsage,
    VkCommandBuffer cmd)
{
    // Create staging buffer (host-visible)
    VulkanBuffer staging = CreateBuffer(
        size,
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        MemoryLocation::HostVisible);

    if (staging.buffer == VK_NULL_HANDLE) { return {}; }

    // Copy data to staging
    std::memcpy(staging.mappedData, data, static_cast<usize>(size));

    // Create device-local destination buffer
    VulkanBuffer dst = CreateBuffer(
        size,
        vkUsage | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        MemoryLocation::DeviceLocal);

    if (dst.buffer == VK_NULL_HANDLE)
    {
        DestroyBuffer(staging);
        return {};
    }

    // Record copy command
    VkBufferCopy copyRegion{};
    copyRegion.size = size;
    vkCmdCopyBuffer(cmd, staging.buffer, dst.buffer, 1, &copyRegion);

    // Staging buffer must stay alive until the submitted copy command completes.
    if (m_deferredBufferCount < kMaxDeferredBuffers)
    {
        m_deferredBuffers[m_deferredBufferCount++] = staging;
    }
    else
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Deferred staging buffer queue full; upload buffer will leak until shutdown");
    }

    return dst;
}

void VulkanMemory::DestroyBuffer(VulkanBuffer& buffer)
{
    if (buffer.buffer != VK_NULL_HANDLE && m_allocator != nullptr)
    {
        vmaDestroyBuffer(m_allocator, buffer.buffer, buffer.allocation);
    }
    buffer = {};
}

void VulkanMemory::UploadToBuffer(
    VulkanBuffer& dst,
    const void* data,
    VkDeviceSize size,
    VkCommandBuffer cmd)
{
    VulkanBuffer staging = CreateBuffer(
        size,
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        MemoryLocation::HostVisible);

    if (staging.buffer == VK_NULL_HANDLE) { return; }

    std::memcpy(staging.mappedData, data, static_cast<usize>(size));

    VkBufferCopy copyRegion{};
    copyRegion.size = size;
    vkCmdCopyBuffer(cmd, staging.buffer, dst.buffer, 1, &copyRegion);

    if (m_deferredBufferCount < kMaxDeferredBuffers)
    {
        m_deferredBuffers[m_deferredBufferCount++] = staging;
    }
    else
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Deferred staging buffer queue full; upload buffer will leak until shutdown");
    }
}

void VulkanMemory::FlushDeferredBufferDestroys()
{
    for (u32 i = 0; i < m_deferredBufferCount; ++i)
    {
        DestroyBuffer(m_deferredBuffers[i]);
    }
    m_deferredBufferCount = 0;
}

// ── Image Operations ────────────────────────────────────────────────────────

VulkanImage VulkanMemory::CreateImage(
    VkExtent3D extent,
    VkFormat format,
    VkImageUsageFlags usage,
    u32 mipLevels,
    VkSampleCountFlagBits sampleCount)
{
    VulkanImage result{};
    result.extent = extent;
    result.format = format;

    VkImageCreateInfo imageInfo{};
    imageInfo.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.imageType     = VK_IMAGE_TYPE_2D;
    imageInfo.format        = format;
    imageInfo.extent        = extent;
    imageInfo.mipLevels     = (mipLevels > 0) ? mipLevels : 1;
    imageInfo.arrayLayers   = 1;
    imageInfo.samples       = sampleCount;
    imageInfo.tiling        = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage         = usage;
    imageInfo.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VmaAllocationCreateInfo allocInfo{};
    allocInfo.usage = VMA_MEMORY_USAGE_GPU_ONLY;

    VkResult vkResult = vmaCreateImage(
        m_allocator, &imageInfo, &allocInfo,
        &result.image, &result.allocation, nullptr);

    if (vkResult != VK_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create image (VkResult=%d)", static_cast<i32>(vkResult));
        result = {};
    }

    return result;
}

VkImageView VulkanMemory::CreateImageView(
    VkImage image,
    VkFormat format,
    VkImageAspectFlags aspectFlags,
    u32 baseMipLevel,
    u32 mipLevelCount,
    VkComponentMapping components)
{
    VkImageViewCreateInfo viewInfo{};
    viewInfo.sType    = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewInfo.image    = image;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format   = format;
    viewInfo.components = components;
    viewInfo.subresourceRange.aspectMask     = aspectFlags;
    viewInfo.subresourceRange.baseMipLevel   = baseMipLevel;
    viewInfo.subresourceRange.levelCount     = (mipLevelCount > 0) ? mipLevelCount : 1;
    viewInfo.subresourceRange.baseArrayLayer = 0;
    viewInfo.subresourceRange.layerCount     = 1;

    VkImageView view = VK_NULL_HANDLE;
    VkResult result = vkCreateImageView(m_device->Device(), &viewInfo, nullptr, &view);
    if (result != VK_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create image view (VkResult=%d)", static_cast<i32>(result));
    }
    return view;
}

VulkanImage VulkanMemory::CreateImageWithData(
    const void* data,
    VkDeviceSize dataSize,
    VkExtent3D extent,
    VkFormat format,
    VkImageUsageFlags usage,
    VkCommandBuffer cmd)
{
    u32 mipLevels = 1;
    if (extent.width > 0 && extent.height > 0)
    {
        u32 w = extent.width;
        u32 h = extent.height;
        while (w > 1 || h > 1)
        {
            w = (w > 1) ? (w >> 1) : 1;
            h = (h > 1) ? (h >> 1) : 1;
            ++mipLevels;
        }
    }

    VkFormatProperties formatProps{};
    vkGetPhysicalDeviceFormatProperties(m_device->PhysicalDevice(), format, &formatProps);

    const bool supportsBlit =
        (formatProps.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT) != 0 &&
        (formatProps.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_DST_BIT) != 0 &&
        (formatProps.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) != 0;

    const bool canGenerateMips = (mipLevels > 1) && supportsBlit;
    const u32 imageMipLevels = canGenerateMips ? mipLevels : 1;

    // Create the device-local image
    VulkanImage result = CreateImage(
        extent,
        format,
        usage
            | VK_IMAGE_USAGE_TRANSFER_DST_BIT
            | VK_IMAGE_USAGE_SAMPLED_BIT
            | (canGenerateMips ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0),
        imageMipLevels);

    if (result.image == VK_NULL_HANDLE) { return {}; }

    // Create staging buffer
    VulkanBuffer staging = CreateBuffer(
        dataSize,
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        MemoryLocation::HostVisible);

    if (staging.buffer == VK_NULL_HANDLE)
    {
        DestroyImage(result);
        return {};
    }

    std::memcpy(staging.mappedData, data, static_cast<usize>(dataSize));

    // UNDEFINED → TRANSFER_DST_OPTIMAL
    TransitionImageLayout(
        cmd, result.image,
        VK_IMAGE_LAYOUT_UNDEFINED,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        VK_PIPELINE_STAGE_2_NONE,
        0,
        VK_PIPELINE_STAGE_2_COPY_BIT,
        VK_ACCESS_2_TRANSFER_WRITE_BIT,
        VK_IMAGE_ASPECT_COLOR_BIT,
        0,
        imageMipLevels);

    // Copy staging → image
    VkBufferImageCopy region{};
    region.bufferOffset              = 0;
    region.bufferRowLength           = 0;   // tightly packed
    region.bufferImageHeight         = 0;
    region.imageSubresource.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.mipLevel       = 0;
    region.imageSubresource.baseArrayLayer = 0;
    region.imageSubresource.layerCount     = 1;
    region.imageOffset = {0, 0, 0};
    region.imageExtent = extent;

    vkCmdCopyBufferToImage(
        cmd,
        staging.buffer,
        result.image,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        1, &region);

    if (canGenerateMips)
    {
        const VkPipelineStageFlags2 shaderReadStages =
            VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT
            | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT
            | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        i32 mipWidth = static_cast<i32>(extent.width);
        i32 mipHeight = static_cast<i32>(extent.height);

        for (u32 i = 1; i < imageMipLevels; ++i)
        {
            TransitionImageLayout(
                cmd, result.image,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_PIPELINE_STAGE_2_COPY_BIT,
                VK_ACCESS_2_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_2_BLIT_BIT,
                VK_ACCESS_2_TRANSFER_READ_BIT,
                VK_IMAGE_ASPECT_COLOR_BIT,
                i - 1,
                1);

            VkImageBlit blit{};
            blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            blit.srcSubresource.mipLevel = i - 1;
            blit.srcSubresource.baseArrayLayer = 0;
            blit.srcSubresource.layerCount = 1;
            blit.srcOffsets[0] = { 0, 0, 0 };
            blit.srcOffsets[1] = { mipWidth, mipHeight, 1 };

            const i32 nextMipWidth = (mipWidth > 1) ? (mipWidth >> 1) : 1;
            const i32 nextMipHeight = (mipHeight > 1) ? (mipHeight >> 1) : 1;

            blit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            blit.dstSubresource.mipLevel = i;
            blit.dstSubresource.baseArrayLayer = 0;
            blit.dstSubresource.layerCount = 1;
            blit.dstOffsets[0] = { 0, 0, 0 };
            blit.dstOffsets[1] = { nextMipWidth, nextMipHeight, 1 };

            vkCmdBlitImage(
                cmd,
                result.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                result.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                1, &blit,
                VK_FILTER_LINEAR);

            TransitionImageLayout(
                cmd, result.image,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_BLIT_BIT,
                VK_ACCESS_2_TRANSFER_READ_BIT,
                shaderReadStages,
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                VK_IMAGE_ASPECT_COLOR_BIT,
                i - 1,
                1);

            mipWidth = nextMipWidth;
            mipHeight = nextMipHeight;
        }

        TransitionImageLayout(
            cmd, result.image,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_2_COPY_BIT,
            VK_ACCESS_2_TRANSFER_WRITE_BIT,
            shaderReadStages,
            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
            VK_IMAGE_ASPECT_COLOR_BIT,
            imageMipLevels - 1,
            1);
    }
    else
    {
        const VkPipelineStageFlags2 shaderReadStages =
            VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT
            | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT
            | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        // TRANSFER_DST_OPTIMAL → SHADER_READ_ONLY_OPTIMAL
        TransitionImageLayout(
            cmd, result.image,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_2_COPY_BIT,
            VK_ACCESS_2_TRANSFER_WRITE_BIT,
            shaderReadStages,
            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }

    // Defer staging buffer destruction until upload is complete
    if (m_deferredBufferCount < kMaxDeferredBuffers)
    {
        m_deferredBuffers[m_deferredBufferCount++] = staging;
    }

    // Create the image view
    result.view = CreateImageView(result.image, format, VK_IMAGE_ASPECT_COLOR_BIT, 0, imageMipLevels);
    if (result.view == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create image view after upload");
        DestroyImage(result);
        return {};
    }

    return result;
}

void VulkanMemory::TransitionImageLayout(
    VkCommandBuffer cmd,
    VkImage image,
    VkImageLayout oldLayout,
    VkImageLayout newLayout,
    VkPipelineStageFlags2 srcStage,
    VkAccessFlags2 srcAccess,
    VkPipelineStageFlags2 dstStage,
    VkAccessFlags2 dstAccess,
    VkImageAspectFlags aspectMask,
    u32 baseMipLevel,
    u32 mipLevelCount)
{
    VkImageMemoryBarrier2 barrier{};
    barrier.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    barrier.srcStageMask        = srcStage;
    barrier.srcAccessMask       = srcAccess;
    barrier.dstStageMask        = dstStage;
    barrier.dstAccessMask       = dstAccess;
    barrier.oldLayout           = oldLayout;
    barrier.newLayout           = newLayout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image               = image;
    barrier.subresourceRange    = {aspectMask, baseMipLevel, mipLevelCount, 0, 1};

    VkDependencyInfo dep{};
    dep.sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers    = &barrier;

    vkCmdPipelineBarrier2(cmd, &dep);
}

void VulkanMemory::DestroyImage(VulkanImage& image)
{
    if (m_device != nullptr)
    {
        if (image.view != VK_NULL_HANDLE)
        {
            vkDestroyImageView(m_device->Device(), image.view, nullptr);
        }
    }
    if (image.image != VK_NULL_HANDLE && m_allocator != nullptr)
    {
        vmaDestroyImage(m_allocator, image.image, image.allocation);
    }
    image = {};
}

} // namespace Genesis::Render
