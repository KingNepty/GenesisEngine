#pragma once

/// @file VulkanSwapchain.h
/// @brief Vulkan swapchain management — creation, image acquisition, presentation.
/// @details Manages triple-buffered swapchain with automatic recreation on
///          resize. Provides image views and current frame image index.

#include <Genesis/Core/Types.h>
#include <Genesis/Renderer/RHI.h>
#include <vulkan/vulkan.h>

namespace Genesis::Render
{

class VulkanDevice;

/// @brief Swapchain configuration and state.
struct SwapchainInfo
{
    VkFormat        format       = VK_FORMAT_UNDEFINED;
    VkColorSpaceKHR colorSpace   = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;
    VkExtent2D      extent       = {0, 0};
    u32             imageCount   = 0;
};

/// @brief Vulkan swapchain wrapper — image acquisition and presentation.
///
/// Owns the VkSwapchainKHR and its image views. Supports recreation for
/// window resize. Triple-buffered by default (FIFO_RELAXED or MAILBOX
/// preferred, with FIFO fallback).
class VulkanSwapchain
{
public:
    VulkanSwapchain() = default;
    ~VulkanSwapchain();

    VulkanSwapchain(const VulkanSwapchain&) = delete;
    VulkanSwapchain& operator=(const VulkanSwapchain&) = delete;

    /// @brief Creates the swapchain for the given device and window dimensions.
    /// @param device The Vulkan device.
    /// @param width Window framebuffer width.
    /// @param height Window framebuffer height.
    /// @return true on success.
    [[nodiscard]] bool Initialize(VulkanDevice* device, u32 width, u32 height);

    /// @brief Destroys the swapchain and its image views.
    void Shutdown();

    /// @brief Recreates the swapchain (e.g., after window resize).
    /// @param width New framebuffer width.
    /// @param height New framebuffer height.
    /// @return true on success.
    [[nodiscard]] bool Recreate(u32 width, u32 height);

    /// @brief Sets preferred VSync behavior for present mode selection.
    void SetVSyncEnabled(bool enabled) { m_vsyncEnabled = enabled; }

    /// @brief Returns whether VSync is preferred.
    [[nodiscard]] bool IsVSyncEnabled() const { return m_vsyncEnabled; }

    /// @brief Acquires the next swapchain image.
    /// @param imageAvailableSemaphore Semaphore signaled when image is ready.
    /// @param imageIndex [out] Index of acquired image.
    /// @return VK_SUCCESS, VK_SUBOPTIMAL_KHR, or VK_ERROR_OUT_OF_DATE_KHR.
    [[nodiscard]] VkResult AcquireNextImage(VkSemaphore imageAvailableSemaphore, u32& imageIndex);

    /// @brief Presents the rendered image to the screen.
    /// @param waitSemaphore Semaphore to wait on before presenting.
    /// @param imageIndex Index of the image to present.
    /// @return VK_SUCCESS or error code.
    [[nodiscard]] VkResult Present(VkSemaphore waitSemaphore, u32 imageIndex);

    // ── Accessors ───────────────────────────────────────────────────────────

    [[nodiscard]] VkSwapchainKHR       Handle()        const { return m_swapchain; }
    [[nodiscard]] const SwapchainInfo& Info()           const { return m_info; }
    [[nodiscard]] VkFormat             ImageFormat()    const { return m_info.format; }
    [[nodiscard]] VkExtent2D           Extent()         const { return m_info.extent; }
    [[nodiscard]] u32                  ImageCount()     const { return m_info.imageCount; }

    [[nodiscard]] VkImage     GetImage(u32 index)     const { return m_images[index]; }
    [[nodiscard]] VkImageView GetImageView(u32 index) const { return m_imageViews[index]; }

private:
    [[nodiscard]] bool CreateSwapchain(u32 width, u32 height);
    [[nodiscard]] bool CreateImageViews();
    void DestroySwapchain();

    [[nodiscard]] VkSurfaceFormatKHR ChooseSurfaceFormat() const;
    [[nodiscard]] VkPresentModeKHR   ChoosePresentMode() const;
    [[nodiscard]] VkExtent2D         ChooseExtent(u32 width, u32 height) const;

    VulkanDevice*    m_device    = nullptr;
    VkSwapchainKHR   m_swapchain = VK_NULL_HANDLE;
    SwapchainInfo    m_info{};

    static constexpr u32 kMaxSwapchainImages = 4;
    VkImage     m_images[kMaxSwapchainImages]     = {};
    VkImageView m_imageViews[kMaxSwapchainImages] = {};
    bool        m_vsyncEnabled = true;
};

} // namespace Genesis::Render
