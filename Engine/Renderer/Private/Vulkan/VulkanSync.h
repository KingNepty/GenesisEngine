#pragma once

/// @file VulkanSync.h
/// @brief Vulkan synchronization primitives — fences, semaphores per frame.
/// @details Manages per-frame-in-flight fences and semaphores for the
///          triple-buffered rendering pipeline.

#include <Genesis/Core/Types.h>
#include <Genesis/Renderer/RHI.h>
#include <vulkan/vulkan.h>

namespace Genesis::Render
{

class VulkanDevice;

/// @brief Per-frame synchronization objects for triple-buffered rendering.
///
/// Each frame in flight has:
///  - imageAvailableSemaphore: signaled when swapchain image is acquired.
///  - inFlightFence: CPU-waitable fence signaled when GPU completes the frame.
///
/// Additionally, render-finished semaphores are allocated per swapchain image
/// index to ensure semaphores are not reused before the presentation engine
/// has completed waiting on them.
class VulkanSync
{
public:
    VulkanSync() = default;
    ~VulkanSync();

    VulkanSync(const VulkanSync&) = delete;
    VulkanSync& operator=(const VulkanSync&) = delete;

    /// @brief Creates all per-frame synchronization objects.
    [[nodiscard]] bool Initialize(VulkanDevice* device);

    /// @brief Destroys all synchronization objects.
    void Shutdown();

    /// @brief Waits for the given frame's fence with an optional wait budget.
    /// @param waitBudgetNs Maximum wait budget in nanoseconds. `0` means poll only.
    /// @return true when the fence is signaled, false on timeout/device error.
    [[nodiscard]] bool WaitForFence(u32 frameIndex, u64 waitBudgetNs = 0);

    /// @brief Resets the given frame's fence for reuse.
    void ResetFence(u32 frameIndex);

    // ── Accessors ───────────────────────────────────────────────────────────

    [[nodiscard]] VkSemaphore ImageAvailableSemaphore(u32 frameIndex) const
    {
        return m_imageAvailableSemaphores[frameIndex];
    }

    [[nodiscard]] VkSemaphore RenderFinishedSemaphoreForImage(u32 imageIndex) const
    {
        return m_renderFinishedSemaphoresByImage[imageIndex];
    }

    [[nodiscard]] VkFence InFlightFence(u32 frameIndex) const
    {
        return m_inFlightFences[frameIndex];
    }

private:
    static constexpr u32 kMaxSwapchainImages = 4;

    VulkanDevice* m_device = nullptr;

    VkSemaphore m_imageAvailableSemaphores[kMaxFramesInFlight] = {};
    VkSemaphore m_renderFinishedSemaphoresByImage[kMaxSwapchainImages] = {};
    VkFence     m_inFlightFences[kMaxFramesInFlight]           = {};
};

} // namespace Genesis::Render
