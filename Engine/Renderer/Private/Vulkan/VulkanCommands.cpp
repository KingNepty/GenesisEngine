/// @file VulkanCommands.cpp
/// @brief Vulkan command pool and command buffer implementation.

#include "VulkanCommands.h"
#include "VulkanDevice.h"

#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Log/Log.h>

namespace Genesis::Render
{

VulkanCommands::~VulkanCommands()
{
    Shutdown();
}

bool VulkanCommands::Initialize(VulkanDevice* device)
{
    GEN_ASSERT(device != nullptr, "Device must be valid");
    m_device = device;

    VkDevice vkDevice = device->Device();
    u32 graphicsFamily = device->QueueFamilies().graphicsFamily;

    for (u32 i = 0; i < kMaxFramesInFlight; ++i)
    {
        // Create command pool
        VkCommandPoolCreateInfo poolInfo{};
        poolInfo.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        poolInfo.queueFamilyIndex = graphicsFamily;
        poolInfo.flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;

        VkResult result = vkCreateCommandPool(vkDevice, &poolInfo, nullptr, &m_commandPools[i]);
        if (result != VK_SUCCESS)
        {
            GEN_LOG_ERROR(Core::Log::Category::Renderer,
                "Failed to create command pool for frame %u (VkResult=%d)", i, static_cast<i32>(result));
            return false;
        }

        // Allocate primary command buffer
        VkCommandBufferAllocateInfo allocInfo{};
        allocInfo.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocInfo.commandPool        = m_commandPools[i];
        allocInfo.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocInfo.commandBufferCount = 1;

        result = vkAllocateCommandBuffers(vkDevice, &allocInfo, &m_commandBuffers[i]);
        if (result != VK_SUCCESS)
        {
            GEN_LOG_ERROR(Core::Log::Category::Renderer,
                "Failed to allocate command buffer for frame %u (VkResult=%d)", i, static_cast<i32>(result));
            return false;
        }
    }

    return true;
}

void VulkanCommands::Shutdown()
{
    if (m_device == nullptr) { return; }

    VkDevice vkDevice = m_device->Device();

    for (u32 i = 0; i < kMaxFramesInFlight; ++i)
    {
        // Command buffers are freed when pool is destroyed
        if (m_commandPools[i] != VK_NULL_HANDLE)
        {
            vkDestroyCommandPool(vkDevice, m_commandPools[i], nullptr);
            m_commandPools[i] = VK_NULL_HANDLE;
        }
        m_commandBuffers[i] = VK_NULL_HANDLE;
    }

    m_device = nullptr;
}

void VulkanCommands::ResetPool(u32 frameIndex)
{
    GEN_ASSERT(frameIndex < kMaxFramesInFlight, "Frame index out of range");
    vkResetCommandPool(m_device->Device(), m_commandPools[frameIndex], 0);
}

VkCommandBuffer VulkanCommands::BeginFrame(u32 frameIndex)
{
    GEN_ASSERT(frameIndex < kMaxFramesInFlight, "Frame index out of range");

    VkCommandBuffer cmd = m_commandBuffers[frameIndex];
    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

    VkResult result = vkBeginCommandBuffer(cmd, &beginInfo);
    GEN_ASSERT(result == VK_SUCCESS, "Failed to begin command buffer");
    (void)result;

    return cmd;
}

void VulkanCommands::EndFrame(u32 frameIndex)
{
    GEN_ASSERT(frameIndex < kMaxFramesInFlight, "Frame index out of range");

    VkResult result = vkEndCommandBuffer(m_commandBuffers[frameIndex]);
    GEN_ASSERT(result == VK_SUCCESS, "Failed to end command buffer");
    (void)result;
}

} // namespace Genesis::Render
