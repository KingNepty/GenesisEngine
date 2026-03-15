#pragma once

/// @file VulkanCommands.h
/// @brief Vulkan command pool and command buffer management.
/// @details One command pool per frame in flight. Pools are reset (not freed)
///          each frame for zero-allocation recording.

#include <Genesis/Core/Types.h>
#include <Genesis/Renderer/RHI.h>
#include <vulkan/vulkan.h>

namespace Genesis::Render
{

class VulkanDevice;

/// @brief Per-frame command pool and command buffer management.
///
/// Allocates one command pool per frame in flight (3 pools).
/// Each pool provides a primary command buffer for submission.
/// Pools are reset each frame for zero-allocation recording.
class VulkanCommands
{
public:
    VulkanCommands() = default;
    ~VulkanCommands();

    VulkanCommands(const VulkanCommands&) = delete;
    VulkanCommands& operator=(const VulkanCommands&) = delete;

    /// @brief Creates command pools and allocates primary command buffers.
    [[nodiscard]] bool Initialize(VulkanDevice* device);

    /// @brief Destroys all command pools and associated buffers.
    void Shutdown();

    /// @brief Resets the command pool for the given frame (frees all its buffers).
    void ResetPool(u32 frameIndex);

    /// @brief Begins recording the primary command buffer for the given frame.
    [[nodiscard]] VkCommandBuffer BeginFrame(u32 frameIndex);

    /// @brief Ends recording the primary command buffer for the given frame.
    void EndFrame(u32 frameIndex);

    // ── Accessors ───────────────────────────────────────────────────────────

    [[nodiscard]] VkCommandBuffer PrimaryCommandBuffer(u32 frameIndex) const
    {
        return m_commandBuffers[frameIndex];
    }

    [[nodiscard]] VkCommandPool CommandPool(u32 frameIndex) const
    {
        return m_commandPools[frameIndex];
    }

private:
    VulkanDevice*   m_device = nullptr;

    VkCommandPool   m_commandPools[kMaxFramesInFlight]   = {};
    VkCommandBuffer m_commandBuffers[kMaxFramesInFlight] = {};
};

} // namespace Genesis::Render
