#pragma once

/// @file VulkanDevice.h
/// @brief Vulkan instance, physical device, logical device, and queue management.
/// @details Handles Vulkan initialization (instance + debug messenger + device).
///          Selects best physical device (discrete GPU preferred), creates
///          logical device with required Vulkan 1.3 features, and exposes
///          graphics and transfer queue families.

#include <Genesis/Core/Types.h>
#include <vulkan/vulkan.h>

struct GLFWwindow;

namespace Genesis::Render
{

/// @brief Queue family indices discovered during device selection.
struct QueueFamilyIndices
{
    u32 graphicsFamily = kInvalidIndex;  ///< Graphics + compute + transfer.
    u32 presentFamily  = kInvalidIndex;  ///< Presentation support.
    u32 transferFamily = kInvalidIndex;  ///< Dedicated transfer (async DMA).

    [[nodiscard]] bool IsComplete() const
    {
        return graphicsFamily != kInvalidIndex && presentFamily != kInvalidIndex;
    }

    [[nodiscard]] bool HasDedicatedTransfer() const
    {
        return transferFamily != kInvalidIndex && transferFamily != graphicsFamily;
    }
};

/// @brief Vulkan device wrapper — instance, physical device, logical device, queues.
///
/// Owns all Vulkan device-level resources. Created once at engine startup,
/// destroyed at shutdown. Provides queue handles and device properties to
/// all other Vulkan subsystems.
class VulkanDevice
{
public:
    VulkanDevice() = default;
    ~VulkanDevice();

    // Non-copyable
    VulkanDevice(const VulkanDevice&) = delete;
    VulkanDevice& operator=(const VulkanDevice&) = delete;

    /// @brief Creates Vulkan instance, selects physical device, creates logical device.
    /// @param window GLFW window for surface creation and extension queries.
    /// @return true on success, false on failure (logged).
    [[nodiscard]] bool Initialize(GLFWwindow* window);

    /// @brief Destroys all Vulkan device-level resources.
    void Shutdown();

    // ── Accessors ───────────────────────────────────────────────────────────

    [[nodiscard]] VkInstance       Instance()       const { return m_instance; }
    [[nodiscard]] VkPhysicalDevice PhysicalDevice() const { return m_physicalDevice; }
    [[nodiscard]] VkDevice         Device()         const { return m_device; }
    [[nodiscard]] VkSurfaceKHR     Surface()        const { return m_surface; }

    [[nodiscard]] VkQueue GraphicsQueue() const { return m_graphicsQueue; }
    [[nodiscard]] VkQueue PresentQueue()  const { return m_presentQueue; }
    [[nodiscard]] VkQueue TransferQueue() const { return m_transferQueue; }

    [[nodiscard]] const QueueFamilyIndices& QueueFamilies() const { return m_queueFamilies; }

    [[nodiscard]] const VkPhysicalDeviceProperties& DeviceProperties() const { return m_deviceProperties; }

    /// @brief Returns true if ray tracing extensions were enabled during device creation.
    [[nodiscard]] bool IsRayTracingEnabled() const { return m_rtEnabled; }

    /// @brief Waits for all device operations to complete (CPU blocks on GPU idle).
    void WaitIdle() const;

private:
    [[nodiscard]] bool CreateInstance();
    [[nodiscard]] bool SetupDebugMessenger();
    [[nodiscard]] bool CreateSurface(GLFWwindow* window);
    [[nodiscard]] bool PickPhysicalDevice();
    [[nodiscard]] bool CreateLogicalDevice();

    [[nodiscard]] bool IsDeviceSuitable(VkPhysicalDevice device) const;
    [[nodiscard]] QueueFamilyIndices FindQueueFamilies(VkPhysicalDevice device) const;
    [[nodiscard]] i32 RateDevice(VkPhysicalDevice device) const;

    VkInstance               m_instance       = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT m_debugMessenger = VK_NULL_HANDLE;
    VkSurfaceKHR             m_surface        = VK_NULL_HANDLE;
    VkPhysicalDevice         m_physicalDevice = VK_NULL_HANDLE;
    VkDevice                 m_device         = VK_NULL_HANDLE;

    VkQueue m_graphicsQueue = VK_NULL_HANDLE;
    VkQueue m_presentQueue  = VK_NULL_HANDLE;
    VkQueue m_transferQueue = VK_NULL_HANDLE;

    QueueFamilyIndices           m_queueFamilies{};
    VkPhysicalDeviceProperties   m_deviceProperties{};

    /// @brief True if VK_KHR_acceleration_structure + VK_KHR_ray_query were enabled.
    bool m_rtEnabled = false;
};

} // namespace Genesis::Render
