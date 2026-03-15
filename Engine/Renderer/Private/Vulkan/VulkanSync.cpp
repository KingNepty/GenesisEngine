/// @file VulkanSync.cpp
/// @brief Vulkan synchronization primitives implementation.

#include "VulkanSync.h"
#include "VulkanDevice.h"

#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Log/Log.h>

namespace Genesis::Render
{

VulkanSync::~VulkanSync()
{
    Shutdown();
}

bool VulkanSync::Initialize(VulkanDevice* device)
{
    GEN_ASSERT(device != nullptr, "Device must be valid");
    m_device = device;

    VkSemaphoreCreateInfo semaphoreInfo{};
    semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

    VkFenceCreateInfo fenceInfo{};
    fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT; // Start signaled so first WaitForFence works

    VkDevice vkDevice = device->Device();

    for (u32 i = 0; i < kMaxFramesInFlight; ++i)
    {
        VkResult r1 = vkCreateSemaphore(vkDevice, &semaphoreInfo, nullptr, &m_imageAvailableSemaphores[i]);
        VkResult r2 = vkCreateFence(vkDevice, &fenceInfo, nullptr, &m_inFlightFences[i]);

        if (r1 != VK_SUCCESS || r2 != VK_SUCCESS)
        {
            GEN_LOG_ERROR(Core::Log::Category::Renderer,
                "Failed to create synchronization objects for frame %u", i);
            return false;
        }
    }

    for (u32 i = 0; i < kMaxSwapchainImages; ++i)
    {
        VkResult result = vkCreateSemaphore(
            vkDevice, &semaphoreInfo, nullptr, &m_renderFinishedSemaphoresByImage[i]);
        if (result != VK_SUCCESS)
        {
            GEN_LOG_ERROR(Core::Log::Category::Renderer,
                "Failed to create render-finished semaphore for swapchain image %u", i);
            return false;
        }
    }

    return true;
}

void VulkanSync::Shutdown()
{
    if (m_device == nullptr) { return; }

    VkDevice vkDevice = m_device->Device();

    for (u32 i = 0; i < kMaxFramesInFlight; ++i)
    {
        if (m_imageAvailableSemaphores[i] != VK_NULL_HANDLE)
        {
            vkDestroySemaphore(vkDevice, m_imageAvailableSemaphores[i], nullptr);
            m_imageAvailableSemaphores[i] = VK_NULL_HANDLE;
        }
        if (m_inFlightFences[i] != VK_NULL_HANDLE)
        {
            vkDestroyFence(vkDevice, m_inFlightFences[i], nullptr);
            m_inFlightFences[i] = VK_NULL_HANDLE;
        }
    }

    for (u32 i = 0; i < kMaxSwapchainImages; ++i)
    {
        if (m_renderFinishedSemaphoresByImage[i] != VK_NULL_HANDLE)
        {
            vkDestroySemaphore(vkDevice, m_renderFinishedSemaphoresByImage[i], nullptr);
            m_renderFinishedSemaphoresByImage[i] = VK_NULL_HANDLE;
        }
    }

    m_device = nullptr;
}

[[nodiscard]] bool VulkanSync::WaitForFence(u32 frameIndex, u64 waitBudgetNs)
{
    GEN_ASSERT(frameIndex < kMaxFramesInFlight, "Frame index out of range");

    VkDevice device = m_device->Device();
    VkFence  fence  = m_inFlightFences[frameIndex];

    const VkResult status = vkGetFenceStatus(device, fence);
    if (status == VK_SUCCESS)
    {
        return true;
    }

    if (status != VK_NOT_READY)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "vkGetFenceStatus failed (frame=%u, VkResult=%d)",
            frameIndex,
            static_cast<i32>(status));
        return false;
    }

    if (waitBudgetNs == 0)
    {
        return false;
    }

    VkResult waitResult = vkWaitForFences(device, 1, &fence, VK_TRUE, waitBudgetNs);
    if (waitResult == VK_SUCCESS)
    {
        return true;
    }

    if (waitResult == VK_TIMEOUT)
    {
        return false;
    }

    GEN_LOG_ERROR(Core::Log::Category::Renderer,
        "vkWaitForFences failed (frame=%u, VkResult=%d)",
        frameIndex,
        static_cast<i32>(waitResult));
    return false;
}

void VulkanSync::ResetFence(u32 frameIndex)
{
    GEN_ASSERT(frameIndex < kMaxFramesInFlight, "Frame index out of range");
    vkResetFences(m_device->Device(), 1, &m_inFlightFences[frameIndex]);
}

} // namespace Genesis::Render
