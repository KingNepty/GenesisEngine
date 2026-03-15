/// @file VulkanSwapchain.cpp
/// @brief Vulkan swapchain creation, recreation, and presentation.

#include "VulkanSwapchain.h"
#include "VulkanDevice.h"

#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Log/Log.h>

#include <algorithm>

namespace Genesis::Render
{

VulkanSwapchain::~VulkanSwapchain()
{
    Shutdown();
}

bool VulkanSwapchain::Initialize(VulkanDevice* device, u32 width, u32 height)
{
    GEN_ASSERT(device != nullptr, "Device must be valid");
    m_device = device;

    return CreateSwapchain(width, height);
}

void VulkanSwapchain::Shutdown()
{
    if (m_device != nullptr)
    {
        DestroySwapchain();
        m_device = nullptr;
    }
}

bool VulkanSwapchain::Recreate(u32 width, u32 height)
{
    GEN_ASSERT(m_device != nullptr, "Swapchain must be initialized before recreation");
    m_device->WaitIdle();
    DestroySwapchain();
    return CreateSwapchain(width, height);
}

VkResult VulkanSwapchain::AcquireNextImage(VkSemaphore imageAvailableSemaphore, u32& imageIndex)
{
    return vkAcquireNextImageKHR(
        m_device->Device(), m_swapchain, UINT64_MAX,
        imageAvailableSemaphore, VK_NULL_HANDLE, &imageIndex);
}

VkResult VulkanSwapchain::Present(VkSemaphore waitSemaphore, u32 imageIndex)
{
    VkPresentInfoKHR presentInfo{};
    presentInfo.sType              = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    presentInfo.waitSemaphoreCount = 1;
    presentInfo.pWaitSemaphores    = &waitSemaphore;
    presentInfo.swapchainCount     = 1;
    presentInfo.pSwapchains        = &m_swapchain;
    presentInfo.pImageIndices      = &imageIndex;

    return vkQueuePresentKHR(m_device->PresentQueue(), &presentInfo);
}

// ── Private Implementation ──────────────────────────────────────────────────

bool VulkanSwapchain::CreateSwapchain(u32 width, u32 height)
{
    VkSurfaceCapabilitiesKHR capabilities;
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(
        m_device->PhysicalDevice(), m_device->Surface(), &capabilities);

    VkSurfaceFormatKHR surfaceFormat = ChooseSurfaceFormat();
    VkPresentModeKHR   presentMode  = ChoosePresentMode();
    VkExtent2D         extent       = ChooseExtent(width, height);

    // Request one more than minimum for triple buffering
    u32 imageCount = capabilities.minImageCount + 1;
    if (capabilities.maxImageCount > 0 && imageCount > capabilities.maxImageCount)
    {
        imageCount = capabilities.maxImageCount;
    }
    if (imageCount > kMaxSwapchainImages)
    {
        imageCount = kMaxSwapchainImages;
    }

    VkSwapchainCreateInfoKHR createInfo{};
    createInfo.sType            = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    createInfo.surface          = m_device->Surface();
    createInfo.minImageCount    = imageCount;
    createInfo.imageFormat      = surfaceFormat.format;
    createInfo.imageColorSpace  = surfaceFormat.colorSpace;
    createInfo.imageExtent      = extent;
    createInfo.imageArrayLayers = 1;
    createInfo.imageUsage       = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    createInfo.preTransform     = capabilities.currentTransform;
    createInfo.compositeAlpha   = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    createInfo.presentMode      = presentMode;
    createInfo.clipped          = VK_TRUE;
    createInfo.oldSwapchain     = VK_NULL_HANDLE;

    const QueueFamilyIndices& families = m_device->QueueFamilies();
    u32 queueFamilyIndices[] = { families.graphicsFamily, families.presentFamily };

    if (families.graphicsFamily != families.presentFamily)
    {
        createInfo.imageSharingMode      = VK_SHARING_MODE_CONCURRENT;
        createInfo.queueFamilyIndexCount = 2;
        createInfo.pQueueFamilyIndices   = queueFamilyIndices;
    }
    else
    {
        createInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    }

    VkResult result = vkCreateSwapchainKHR(m_device->Device(), &createInfo, nullptr, &m_swapchain);
    if (result != VK_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create Vulkan swapchain (VkResult=%d)", static_cast<i32>(result));
        return false;
    }

    // Retrieve swapchain images
    vkGetSwapchainImagesKHR(m_device->Device(), m_swapchain, &imageCount, nullptr);
    if (imageCount > kMaxSwapchainImages) { imageCount = kMaxSwapchainImages; }
    vkGetSwapchainImagesKHR(m_device->Device(), m_swapchain, &imageCount, m_images);

    m_info.format     = surfaceFormat.format;
    m_info.colorSpace = surfaceFormat.colorSpace;
    m_info.presentMode = presentMode;
    m_info.extent     = extent;
    m_info.imageCount = imageCount;

    if (!CreateImageViews())
    {
        return false;
    }

    //GEN_LOG_INFO(Core::Log::Category::Renderer,
      //  "Swapchain created: %ux%u, %u images, format=%d",
      //  extent.width, extent.height, imageCount, static_cast<i32>(surfaceFormat.format));

    return true;
}

bool VulkanSwapchain::CreateImageViews()
{
    for (u32 i = 0; i < m_info.imageCount; ++i)
    {
        VkImageViewCreateInfo viewInfo{};
        viewInfo.sType    = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        viewInfo.image    = m_images[i];
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format   = m_info.format;
        viewInfo.components.r = VK_COMPONENT_SWIZZLE_IDENTITY;
        viewInfo.components.g = VK_COMPONENT_SWIZZLE_IDENTITY;
        viewInfo.components.b = VK_COMPONENT_SWIZZLE_IDENTITY;
        viewInfo.components.a = VK_COMPONENT_SWIZZLE_IDENTITY;
        viewInfo.subresourceRange.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
        viewInfo.subresourceRange.baseMipLevel   = 0;
        viewInfo.subresourceRange.levelCount     = 1;
        viewInfo.subresourceRange.baseArrayLayer = 0;
        viewInfo.subresourceRange.layerCount     = 1;

        VkResult result = vkCreateImageView(m_device->Device(), &viewInfo, nullptr, &m_imageViews[i]);
        if (result != VK_SUCCESS)
        {
            GEN_LOG_ERROR(Core::Log::Category::Renderer,
                "Failed to create swapchain image view %u (VkResult=%d)", i, static_cast<i32>(result));
            return false;
        }
    }
    return true;
}

void VulkanSwapchain::DestroySwapchain()
{
    VkDevice device = m_device->Device();

    for (u32 i = 0; i < m_info.imageCount; ++i)
    {
        if (m_imageViews[i] != VK_NULL_HANDLE)
        {
            vkDestroyImageView(device, m_imageViews[i], nullptr);
            m_imageViews[i] = VK_NULL_HANDLE;
        }
        m_images[i] = VK_NULL_HANDLE; // Owned by swapchain
    }

    if (m_swapchain != VK_NULL_HANDLE)
    {
        vkDestroySwapchainKHR(device, m_swapchain, nullptr);
        m_swapchain = VK_NULL_HANDLE;
    }

    m_info = {};
}

VkSurfaceFormatKHR VulkanSwapchain::ChooseSurfaceFormat() const
{
    u32 formatCount = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(
        m_device->PhysicalDevice(), m_device->Surface(), &formatCount, nullptr);

    constexpr u32 kMaxFormats = 32;
    VkSurfaceFormatKHR formats[kMaxFormats];
    if (formatCount > kMaxFormats) { formatCount = kMaxFormats; }
    vkGetPhysicalDeviceSurfaceFormatsKHR(
        m_device->PhysicalDevice(), m_device->Surface(), &formatCount, formats);

    // Prefer UNORM B8G8R8A8 with SRGB_NONLINEAR color space.
    // ImGui writes perceptual (sRGB) color values directly from the style/font pipeline;
    // an SRGB framebuffer would auto-apply an extra linear→sRGB gamma encode, making
    // every UI color appear ~2.2x lighter ("washed out grey").  UNORM passes values
    // through unmodified so the style colors render exactly as authored.
    for (u32 i = 0; i < formatCount; ++i)
    {
        if (formats[i].format == VK_FORMAT_B8G8R8A8_UNORM &&
            formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
        {
            return formats[i];
        }
    }

    // Fallback: any UNORM 8-bit BGRA
    for (u32 i = 0; i < formatCount; ++i)
    {
        if (formats[i].format == VK_FORMAT_B8G8R8A8_UNORM)
        {
            return formats[i];
        }
    }

    // Fallback: any SRGB_NONLINEAR color space (may still gamma-encode, but better than nothing)
    for (u32 i = 0; i < formatCount; ++i)
    {
        if (formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
        {
            return formats[i];
        }
    }

    // Last resort
    return formats[0];
}

VkPresentModeKHR VulkanSwapchain::ChoosePresentMode() const
{
    u32 modeCount = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(
        m_device->PhysicalDevice(), m_device->Surface(), &modeCount, nullptr);

    constexpr u32 kMaxModes = 8;
    VkPresentModeKHR modes[kMaxModes];
    if (modeCount > kMaxModes) { modeCount = kMaxModes; }
    vkGetPhysicalDeviceSurfacePresentModesKHR(
        m_device->PhysicalDevice(), m_device->Surface(), &modeCount, modes);

    if (m_vsyncEnabled)
    {
        // Prefer mailbox for low-latency tear-free present; renderer pacing
        // enforces active-output refresh cap when VSync is enabled.
        for (u32 i = 0; i < modeCount; ++i)
        {
            if (modes[i] == VK_PRESENT_MODE_MAILBOX_KHR)
            {
                return VK_PRESENT_MODE_MAILBOX_KHR;
            }
        }

        // Fallback to FIFO for broad compatibility.
        for (u32 i = 0; i < modeCount; ++i)
        {
            if (modes[i] == VK_PRESENT_MODE_FIFO_KHR)
            {
                return VK_PRESENT_MODE_FIFO_KHR;
            }
        }

        // Fallback: relaxed FIFO if exposed.
        for (u32 i = 0; i < modeCount; ++i)
        {
            if (modes[i] == VK_PRESENT_MODE_FIFO_RELAXED_KHR)
            {
                return VK_PRESENT_MODE_FIFO_RELAXED_KHR;
            }
        }

        // FIFO is guaranteed by Vulkan spec for presentable surfaces.
        return VK_PRESENT_MODE_FIFO_KHR;
    }

    // VSync off: prefer mailbox, then immediate; fall back to FIFO.
    for (u32 i = 0; i < modeCount; ++i)
    {
        if (modes[i] == VK_PRESENT_MODE_MAILBOX_KHR)
        {
            return VK_PRESENT_MODE_MAILBOX_KHR;
        }
    }

    for (u32 i = 0; i < modeCount; ++i)
    {
        if (modes[i] == VK_PRESENT_MODE_IMMEDIATE_KHR)
        {
            return VK_PRESENT_MODE_IMMEDIATE_KHR;
        }
    }

    // Last resort.
    return VK_PRESENT_MODE_FIFO_KHR;
}

VkExtent2D VulkanSwapchain::ChooseExtent(u32 width, u32 height) const
{
    VkSurfaceCapabilitiesKHR capabilities;
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(
        m_device->PhysicalDevice(), m_device->Surface(), &capabilities);

    if (capabilities.currentExtent.width != UINT32_MAX)
    {
        return capabilities.currentExtent;
    }

    VkExtent2D extent = { width, height };
    extent.width  = std::clamp(extent.width,
        capabilities.minImageExtent.width, capabilities.maxImageExtent.width);
    extent.height = std::clamp(extent.height,
        capabilities.minImageExtent.height, capabilities.maxImageExtent.height);
    return extent;
}

} // namespace Genesis::Render
