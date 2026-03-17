/// @file VulkanDevice.cpp
/// @brief Vulkan instance, device, and queue creation implementation.

#include "VulkanDevice.h"

#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Log/Log.h>

#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>

#include <cstring>
#include <algorithm>

namespace Genesis::Render
{

// ── Constants ───────────────────────────────────────────────────────────────

static constexpr const char* kValidationLayerName = "VK_LAYER_KHRONOS_validation";

static constexpr const char* kRequiredDeviceExtensions[] = {
    VK_KHR_SWAPCHAIN_EXTENSION_NAME,
};

/// @brief Optional RT extensions — enabled if the GPU supports all three.
static constexpr const char* kOptionalRTExtensions[] = {
    VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
    VK_KHR_RAY_QUERY_EXTENSION_NAME,
    VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,
};
static constexpr u32 kOptionalRTExtensionCount = static_cast<u32>(
    sizeof(kOptionalRTExtensions) / sizeof(kOptionalRTExtensions[0]));

/// @brief Checks whether all optional RT extensions are available on the device.
static bool CheckRTExtensionSupport(VkPhysicalDevice device)
{
    u32 extCount = 0;
    vkEnumerateDeviceExtensionProperties(device, nullptr, &extCount, nullptr);

    constexpr u32 kMaxExts = 512;
    VkExtensionProperties available[kMaxExts];
    if (extCount > kMaxExts) { extCount = kMaxExts; }
    vkEnumerateDeviceExtensionProperties(device, nullptr, &extCount, available);

    for (const char* rtExt : kOptionalRTExtensions)
    {
        bool found = false;
        for (u32 i = 0; i < extCount; ++i)
        {
            if (std::strcmp(available[i].extensionName, rtExt) == 0)
            {
                found = true;
                break;
            }
        }
        if (!found) { return false; }
    }
    return true;
}

// ── Debug Messenger Callback ────────────────────────────────────────────────

static VKAPI_ATTR VkBool32 VKAPI_CALL DebugCallback(
    VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT /*type*/,
    const VkDebugUtilsMessengerCallbackDataEXT* callbackData,
    void* /*userData*/)
{
    using namespace Genesis::Core::Log;

    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
    {
        GEN_LOG_ERROR(Category::Renderer, "[Vulkan] %s", callbackData->pMessage);
    }
    else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT)
    {
        GEN_LOG_WARN(Category::Renderer, "[Vulkan] %s", callbackData->pMessage);
    }
    else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT)
    {
        GEN_LOG_INFO(Category::Renderer, "[Vulkan] %s", callbackData->pMessage);
    }

    return VK_FALSE;
}

// ── Proxy functions for debug utils extension ───────────────────────────────

static VkResult CreateDebugUtilsMessengerEXT(
    VkInstance instance,
    const VkDebugUtilsMessengerCreateInfoEXT* createInfo,
    const VkAllocationCallbacks* allocator,
    VkDebugUtilsMessengerEXT* messenger)
{
    auto func = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
        vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT"));
    if (func != nullptr)
    {
        return func(instance, createInfo, allocator, messenger);
    }
    return VK_ERROR_EXTENSION_NOT_PRESENT;
}

static void DestroyDebugUtilsMessengerEXT(
    VkInstance instance,
    VkDebugUtilsMessengerEXT messenger,
    const VkAllocationCallbacks* allocator)
{
    auto func = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
        vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT"));
    if (func != nullptr)
    {
        func(instance, messenger, allocator);
    }
}

// ── Validation Layer Support ────────────────────────────────────────────────

static bool CheckValidationLayerSupport()
{
    u32 layerCount = 0;
    vkEnumerateInstanceLayerProperties(&layerCount, nullptr);

    VkLayerProperties layers[128]; // Stack alloc — safe for typical counts
    if (layerCount > 128) { layerCount = 128; }
    vkEnumerateInstanceLayerProperties(&layerCount, layers);

    for (u32 i = 0; i < layerCount; ++i)
    {
        if (std::strcmp(layers[i].layerName, kValidationLayerName) == 0)
        {
            return true;
        }
    }
    return false;
}

// ── VulkanDevice Implementation ─────────────────────────────────────────────

VulkanDevice::~VulkanDevice()
{
    Shutdown();
}

bool VulkanDevice::Initialize(GLFWwindow* window)
{
    GEN_ASSERT(window != nullptr, "Window must be valid for Vulkan initialization");

    if (!CreateInstance())       { return false; }
    if (!SetupDebugMessenger())  { return false; }
    if (!CreateSurface(window))  { return false; }
    if (!PickPhysicalDevice())   { return false; }
    if (!CreateLogicalDevice())  { return false; }

    GEN_LOG_INFO(Core::Log::Category::Renderer, "Vulkan device initialized: %s",
        m_deviceProperties.deviceName);

    return true;
}

void VulkanDevice::Shutdown()
{
    if (m_device != VK_NULL_HANDLE)
    {
        vkDestroyDevice(m_device, nullptr);
        m_device = VK_NULL_HANDLE;
    }

    if (m_surface != VK_NULL_HANDLE)
    {
        vkDestroySurfaceKHR(m_instance, m_surface, nullptr);
        m_surface = VK_NULL_HANDLE;
    }

#ifdef GEN_DEBUG
    if (m_debugMessenger != VK_NULL_HANDLE)
    {
        DestroyDebugUtilsMessengerEXT(m_instance, m_debugMessenger, nullptr);
        m_debugMessenger = VK_NULL_HANDLE;
    }
#endif

    if (m_instance != VK_NULL_HANDLE)
    {
        vkDestroyInstance(m_instance, nullptr);
        m_instance = VK_NULL_HANDLE;
    }

    m_physicalDevice = VK_NULL_HANDLE;
    m_graphicsQueue  = VK_NULL_HANDLE;
    m_presentQueue   = VK_NULL_HANDLE;
    m_transferQueue  = VK_NULL_HANDLE;
}

void VulkanDevice::WaitIdle() const
{
    if (m_device != VK_NULL_HANDLE)
    {
        vkDeviceWaitIdle(m_device);
    }
}

// ── Instance Creation ───────────────────────────────────────────────────────

bool VulkanDevice::CreateInstance()
{
    VkApplicationInfo appInfo{};
    appInfo.sType              = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    appInfo.pApplicationName   = "Genesis Engine";
    appInfo.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
    appInfo.pEngineName        = "Genesis";
    appInfo.engineVersion      = VK_MAKE_VERSION(0, 1, 0);
    appInfo.apiVersion         = VK_API_VERSION_1_3;

    // Required extensions from GLFW
    u32 glfwExtCount = 0;
    const char** glfwExts = glfwGetRequiredInstanceExtensions(&glfwExtCount);

    // Build extension list
    constexpr u32 kMaxExts = 16;
    const char* extensions[kMaxExts];
    u32 extCount = 0;

    for (u32 i = 0; i < glfwExtCount && extCount < kMaxExts; ++i)
    {
        extensions[extCount++] = glfwExts[i];
    }

#ifdef GEN_DEBUG
    if (extCount < kMaxExts)
    {
        extensions[extCount++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    }
#endif

    VkInstanceCreateInfo createInfo{};
    createInfo.sType                   = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    createInfo.pApplicationInfo        = &appInfo;
    createInfo.enabledExtensionCount   = extCount;
    createInfo.ppEnabledExtensionNames = extensions;

#ifdef GEN_DEBUG
    const char* validationLayers[] = { kValidationLayerName };
    if (CheckValidationLayerSupport())
    {
        createInfo.enabledLayerCount   = 1;
        createInfo.ppEnabledLayerNames = validationLayers;
        GEN_LOG_INFO(Core::Log::Category::Renderer, "Vulkan validation layers enabled");
    }
    else
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "Vulkan validation layers requested but not available");
        createInfo.enabledLayerCount = 0;
    }
#else
    createInfo.enabledLayerCount = 0;
#endif

    VkResult result = vkCreateInstance(&createInfo, nullptr, &m_instance);
    if (result != VK_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create Vulkan instance (VkResult=%d)", static_cast<i32>(result));
        return false;
    }

    return true;
}

// ── Debug Messenger ─────────────────────────────────────────────────────────

bool VulkanDevice::SetupDebugMessenger()
{
#ifdef GEN_DEBUG
    VkDebugUtilsMessengerCreateInfoEXT createInfo{};
    createInfo.sType           = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
    createInfo.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT
                               | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    createInfo.messageType     = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT
                               | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT
                               | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    createInfo.pfnUserCallback = DebugCallback;

    VkResult result = CreateDebugUtilsMessengerEXT(m_instance, &createInfo, nullptr, &m_debugMessenger);
    if (result != VK_SUCCESS)
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "Failed to create Vulkan debug messenger (VkResult=%d)", static_cast<i32>(result));
        // Non-fatal — continue without debug messenger
    }
#endif
    return true;
}

// ── Surface Creation ────────────────────────────────────────────────────────

bool VulkanDevice::CreateSurface(GLFWwindow* window)
{
    VkResult result = glfwCreateWindowSurface(m_instance, window, nullptr, &m_surface);
    if (result != VK_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create Vulkan window surface (VkResult=%d)", static_cast<i32>(result));
        return false;
    }
    return true;
}

// ── Physical Device Selection ───────────────────────────────────────────────

bool VulkanDevice::PickPhysicalDevice()
{
    u32 deviceCount = 0;
    vkEnumeratePhysicalDevices(m_instance, &deviceCount, nullptr);

    if (deviceCount == 0)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "No Vulkan-capable GPUs found");
        return false;
    }

    constexpr u32 kMaxDevices = 8;
    VkPhysicalDevice devices[kMaxDevices];
    if (deviceCount > kMaxDevices) { deviceCount = kMaxDevices; }
    vkEnumeratePhysicalDevices(m_instance, &deviceCount, devices);

    i32 bestScore = -1;
    for (u32 i = 0; i < deviceCount; ++i)
    {
        if (IsDeviceSuitable(devices[i]))
        {
            i32 score = RateDevice(devices[i]);
            if (score > bestScore)
            {
                bestScore = score;
                m_physicalDevice = devices[i];
            }
        }
    }

    if (m_physicalDevice == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "No suitable GPU found");
        return false;
    }

    vkGetPhysicalDeviceProperties(m_physicalDevice, &m_deviceProperties);
    m_queueFamilies = FindQueueFamilies(m_physicalDevice);

    return true;
}

bool VulkanDevice::IsDeviceSuitable(VkPhysicalDevice device) const
{
    // Check queue families
    QueueFamilyIndices indices = FindQueueFamilies(device);
    if (!indices.IsComplete())
    {
        return false;
    }

    // Check required extensions
    u32 extCount = 0;
    vkEnumerateDeviceExtensionProperties(device, nullptr, &extCount, nullptr);

    constexpr u32 kMaxExts = 512;
    VkExtensionProperties availableExtensions[kMaxExts];
    if (extCount > kMaxExts) { extCount = kMaxExts; }
    vkEnumerateDeviceExtensionProperties(device, nullptr, &extCount, availableExtensions);

    for (const char* required : kRequiredDeviceExtensions)
    {
        bool found = false;
        for (u32 i = 0; i < extCount; ++i)
        {
            if (std::strcmp(availableExtensions[i].extensionName, required) == 0)
            {
                found = true;
                break;
            }
        }
        if (!found) { return false; }
    }

    // Check Vulkan 1.3 support
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(device, &props);
    if (props.apiVersion < VK_API_VERSION_1_3)
    {
        return false;
    }

    return true;
}

QueueFamilyIndices VulkanDevice::FindQueueFamilies(VkPhysicalDevice device) const
{
    QueueFamilyIndices indices;

    u32 familyCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(device, &familyCount, nullptr);

    constexpr u32 kMaxFamilies = 16;
    VkQueueFamilyProperties families[kMaxFamilies];
    if (familyCount > kMaxFamilies) { familyCount = kMaxFamilies; }
    vkGetPhysicalDeviceQueueFamilyProperties(device, &familyCount, families);

    for (u32 i = 0; i < familyCount; ++i)
    {
        // Graphics + compute
        if (families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)
        {
            indices.graphicsFamily = i;
        }

        // Dedicated transfer (no graphics)
        if ((families[i].queueFlags & VK_QUEUE_TRANSFER_BIT) &&
            !(families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT))
        {
            indices.transferFamily = i;
        }

        // Presentation support
        VkBool32 presentSupport = VK_FALSE;
        vkGetPhysicalDeviceSurfaceSupportKHR(device, i, m_surface, &presentSupport);
        if (presentSupport == VK_TRUE)
        {
            indices.presentFamily = i;
        }

        if (indices.IsComplete() && indices.HasDedicatedTransfer())
        {
            break;
        }
    }

    // Fallback: use graphics queue for transfer if no dedicated one
    if (indices.transferFamily == kInvalidIndex)
    {
        indices.transferFamily = indices.graphicsFamily;
    }

    return indices;
}

i32 VulkanDevice::RateDevice(VkPhysicalDevice device) const
{
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(device, &props);

    VkPhysicalDeviceMemoryProperties memProps;
    vkGetPhysicalDeviceMemoryProperties(device, &memProps);

    i32 score = 0;

    // Discrete GPU strongly preferred
    if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)
    {
        score += 10000;
    }
    else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU)
    {
        score += 1000;
    }

    // Bonus for dedicated transfer queue
    QueueFamilyIndices indices = FindQueueFamilies(device);
    if (indices.HasDedicatedTransfer())
    {
        score += 500;
    }

    // Score based on VRAM (device-local heaps)
    for (u32 i = 0; i < memProps.memoryHeapCount; ++i)
    {
        if (memProps.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
        {
            score += static_cast<i32>(memProps.memoryHeaps[i].size / (1024 * 1024)); // MB
        }
    }

    return score;
}

// ── Logical Device Creation ─────────────────────────────────────────────────

bool VulkanDevice::CreateLogicalDevice()
{
    // Collect unique queue families
    constexpr u32 kMaxQueues = 3;
    u32 uniqueFamilies[kMaxQueues];
    u32 uniqueCount = 0;

    auto addUnique = [&](u32 family)
    {
        for (u32 i = 0; i < uniqueCount; ++i)
        {
            if (uniqueFamilies[i] == family) { return; }
        }
        if (uniqueCount < kMaxQueues)
        {
            uniqueFamilies[uniqueCount++] = family;
        }
    };

    addUnique(m_queueFamilies.graphicsFamily);
    addUnique(m_queueFamilies.presentFamily);
    if (m_queueFamilies.HasDedicatedTransfer())
    {
        addUnique(m_queueFamilies.transferFamily);
    }

    f32 queuePriority = 1.0f;
    VkDeviceQueueCreateInfo queueCreateInfos[kMaxQueues]{};
    for (u32 i = 0; i < uniqueCount; ++i)
    {
        queueCreateInfos[i].sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        queueCreateInfos[i].queueFamilyIndex = uniqueFamilies[i];
        queueCreateInfos[i].queueCount       = 1;
        queueCreateInfos[i].pQueuePriorities = &queuePriority;
    }

    // ── Probe optional RT extension support ────────────────────────────────
    bool rtAvailable = CheckRTExtensionSupport(m_physicalDevice);

    // Build combined extension list: required + optional RT
    constexpr u32 kMaxDeviceExts = 16;
    const char* enabledExtensions[kMaxDeviceExts];
    u32 enabledExtCount = 0;

    for (const char* ext : kRequiredDeviceExtensions)
    {
        if (enabledExtCount < kMaxDeviceExts)
        {
            enabledExtensions[enabledExtCount++] = ext;
        }
    }

    if (rtAvailable)
    {
        for (const char* ext : kOptionalRTExtensions)
        {
            if (enabledExtCount < kMaxDeviceExts)
            {
                enabledExtensions[enabledExtCount++] = ext;
            }
        }
        GEN_LOG_INFO(Core::Log::Category::Renderer,
            "Ray tracing extensions available — enabling RT shadow support");
    }
    else
    {
        GEN_LOG_INFO(Core::Log::Category::Renderer,
            "Ray tracing extensions not available — CSM shadows only");
    }

    // Vulkan 1.3 features — dynamic rendering + synchronization2
    VkPhysicalDeviceVulkan13Features features13{};
    features13.sType            = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    features13.dynamicRendering = VK_TRUE;
    features13.synchronization2 = VK_TRUE;

    // Vulkan 1.2 features — descriptor indexing for bindless
    VkPhysicalDeviceVulkan12Features features12{};
    features12.sType                                             = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    features12.pNext                                             = &features13;
    features12.descriptorIndexing                                = VK_TRUE;
    features12.runtimeDescriptorArray                            = VK_TRUE;
    features12.descriptorBindingPartiallyBound                   = VK_TRUE;
    features12.descriptorBindingSampledImageUpdateAfterBind      = VK_TRUE;
    features12.descriptorBindingStorageBufferUpdateAfterBind     = VK_TRUE;
    features12.shaderSampledImageArrayNonUniformIndexing         = VK_TRUE;  // Required for nonuniformEXT() in shaders (Phase 8)
    features12.shaderStorageBufferArrayNonUniformIndexing        = VK_TRUE;  // Required for SSBO non-uniform indexing
    features12.bufferDeviceAddress                               = VK_TRUE;
    features12.timelineSemaphore                                 = VK_TRUE;

    // ── Optional RT features (chained only when extensions are available) ──
    VkPhysicalDeviceAccelerationStructureFeaturesKHR accelFeatures{};
    accelFeatures.sType                = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
    accelFeatures.accelerationStructure = VK_TRUE;
    accelFeatures.descriptorBindingAccelerationStructureUpdateAfterBind = VK_TRUE;

    VkPhysicalDeviceRayQueryFeaturesKHR rayQueryFeatures{};
    rayQueryFeatures.sType    = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
    rayQueryFeatures.rayQuery = VK_TRUE;

    if (rtAvailable)
    {
        rayQueryFeatures.pNext = &accelFeatures;
        features13.pNext       = &rayQueryFeatures;
    }

    VkPhysicalDeviceFeatures2 deviceFeatures{};
    deviceFeatures.sType                             = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    deviceFeatures.pNext                             = &features12;
    deviceFeatures.features.fillModeNonSolid         = VK_TRUE;
    deviceFeatures.features.wideLines                = VK_TRUE;
    deviceFeatures.features.samplerAnisotropy        = VK_TRUE;
    deviceFeatures.features.multiDrawIndirect        = VK_TRUE;

    VkDeviceCreateInfo createInfo{};
    createInfo.sType                   = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    createInfo.pNext                   = &deviceFeatures;
    createInfo.queueCreateInfoCount    = uniqueCount;
    createInfo.pQueueCreateInfos       = queueCreateInfos;
    createInfo.enabledExtensionCount   = enabledExtCount;
    createInfo.ppEnabledExtensionNames = enabledExtensions;

    VkResult result = vkCreateDevice(m_physicalDevice, &createInfo, nullptr, &m_device);
    if (result != VK_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create Vulkan logical device (VkResult=%d)", static_cast<i32>(result));
        return false;
    }

    // Retrieve queue handles
    vkGetDeviceQueue(m_device, m_queueFamilies.graphicsFamily, 0, &m_graphicsQueue);
    vkGetDeviceQueue(m_device, m_queueFamilies.presentFamily, 0, &m_presentQueue);
    vkGetDeviceQueue(m_device, m_queueFamilies.transferFamily, 0, &m_transferQueue);

    m_rtEnabled = rtAvailable;

    return true;
}

} // namespace Genesis::Render
