/// @file VulkanRTCapability.cpp
/// @brief Ray tracing hardware capability detection implementation.

#include "VulkanRTCapability.h"
#include "VulkanDevice.h"

#include <Genesis/Core/Log/Log.h>

#include <cstring>

namespace Genesis::Render
{

// ── Extension names ──────────────────────────────────────────────────────────

static constexpr const char* kExtAccelerationStructure = VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME;
static constexpr const char* kExtRayQuery              = VK_KHR_RAY_QUERY_EXTENSION_NAME;
static constexpr const char* kExtDeferredHostOps       = VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME;

// ── Vendor IDs ───────────────────────────────────────────────────────────────

static constexpr u32 kVendorNVIDIA = 0x10DE;
static constexpr u32 kVendorAMD    = 0x1002;
static constexpr u32 kVendorIntel  = 0x8086;

// ── Implementation ───────────────────────────────────────────────────────────

void VulkanRTCapability::Probe(const VulkanDevice& device)
{
    VkPhysicalDevice physDevice = device.PhysicalDevice();
    if (physDevice == VK_NULL_HANDLE)
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "[RT] No physical device — RT shadows unavailable");
        return;
    }

    const VkPhysicalDeviceProperties& props = device.DeviceProperties();

    // ── 1. Device type ───────────────────────────────────────────────────

    m_info.isDiscreteGPU =
        (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU);

    // ── 2. VRAM ──────────────────────────────────────────────────────────

    VkPhysicalDeviceMemoryProperties memProps{};
    vkGetPhysicalDeviceMemoryProperties(physDevice, &memProps);

    u64 totalDeviceLocalMB = 0;
    for (u32 i = 0; i < memProps.memoryHeapCount; ++i)
    {
        if (memProps.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
        {
            totalDeviceLocalMB += memProps.memoryHeaps[i].size / (1024 * 1024);
        }
    }
    m_info.deviceLocalMemoryMB = totalDeviceLocalMB;

    // ── 3. Extension support ─────────────────────────────────────────────

    m_info.hasAccelerationStructure = CheckExtensionSupport(physDevice, kExtAccelerationStructure);
    m_info.hasRayQuery              = CheckExtensionSupport(physDevice, kExtRayQuery);
    m_info.hasDeferredHostOps       = CheckExtensionSupport(physDevice, kExtDeferredHostOps);

    GEN_LOG_INFO(Core::Log::Category::Renderer,
        "[RT] Extension support — accel_struct=%s  ray_query=%s  deferred_host_ops=%s",
        m_info.hasAccelerationStructure ? "yes" : "no",
        m_info.hasRayQuery              ? "yes" : "no",
        m_info.hasDeferredHostOps       ? "yes" : "no");

    // ── 4. Hardware RT core detection ────────────────────────────────────

    m_info.hasHardwareRTCores = DetectHardwareRTCores(physDevice);

    // ── 5. Query acceleration structure properties (if supported) ────────

    if (m_info.hasAccelerationStructure)
    {
        VkPhysicalDeviceAccelerationStructurePropertiesKHR accelProps{};
        accelProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR;

        VkPhysicalDeviceProperties2 props2{};
        props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        props2.pNext = &accelProps;

        vkGetPhysicalDeviceProperties2(physDevice, &props2);

        m_info.maxGeometryCount    = accelProps.maxGeometryCount;
        m_info.maxInstanceCount    = accelProps.maxInstanceCount;
        m_info.maxPrimitiveCount   = accelProps.maxPrimitiveCount;
        m_info.minAccelStructScratchAlignment =
            static_cast<u32>(accelProps.minAccelerationStructureScratchOffsetAlignment);

        GEN_LOG_INFO(Core::Log::Category::Renderer,
            "[RT] Accel struct limits — maxGeom=%llu  maxInst=%llu  maxPrims=%llu  scratchAlign=%u",
            m_info.maxGeometryCount, m_info.maxInstanceCount,
            m_info.maxPrimitiveCount, m_info.minAccelStructScratchAlignment);
    }

    // ── 6. Determine performance tier (quality scaling only) ──────────────
    //
    // RT shadows are ALWAYS the default mode. Capability detection only
    // determines quality scaling. No automatic switching to CSM.

    const bool rtExtensionsAvailable =
        m_info.hasAccelerationStructure &&
        m_info.hasRayQuery &&
        m_info.hasDeferredHostOps;

    // Shadow mode is always RayTraced — CSM is debug-only
    m_info.activeMode = ShadowMode::RayTraced;

    if (!rtExtensionsAvailable)
    {
        // RT extensions missing — RT will still be the *intended* mode,
        // but the pipeline will skip RT dispatch when extensions are absent.
        // Quality clamped to Low (minimal budget).
        m_info.perfTier = RTPerformanceTier::SoftwareRT;
        m_info.activeQuality = ShadowQuality::Low;
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "[RT] Missing RT extensions — RT shadows will be limited. "
            "CSM debug fallback available via SetShadowMode(CSMDebug)");
    }
    else if (m_info.hasHardwareRTCores && m_info.isDiscreteGPU)
    {
        m_info.perfTier = RTPerformanceTier::HardwareRT;
        m_info.activeQuality = ShadowQuality::High;
        GEN_LOG_INFO(Core::Log::Category::Renderer,
            "[RT] Performance tier: HardwareRT — full quality RT shadows");
    }
    else
    {
        m_info.perfTier = RTPerformanceTier::SoftwareRT;
        m_info.activeQuality = ShadowQuality::Medium;
        GEN_LOG_INFO(Core::Log::Category::Renderer,
            "[RT] Performance tier: SoftwareRT — budget-limited RT shadows");
    }

    // Configure ray budget based on performance tier
    m_info.maxRaysPerPixel = 1;
    m_info.earlyRayTermination = true;
    if (m_info.perfTier == RTPerformanceTier::HardwareRT)
    {
        m_info.maxShadowDistance = 100.0f;
    }
    else
    {
        m_info.maxShadowDistance = 30.0f;  // Reduced range for software RT
    }

    // Legacy tier compat (deprecated — always FullRT for RT-primary)
    m_info.maxTier    = rtExtensionsAvailable ? ShadowTier::FullRT : ShadowTier::FullRT;
    m_info.activeTier = m_info.maxTier;

    GEN_LOG_INFO(Core::Log::Category::Renderer,
        "[RT] GPU: %s | VRAM: %llu MB | Discrete: %s | HW RT: %s | PerfTier: %s | Quality: %u",
        props.deviceName,
        m_info.deviceLocalMemoryMB,
        m_info.isDiscreteGPU      ? "yes" : "no",
        m_info.hasHardwareRTCores ? "yes" : "no",
        m_info.perfTier == RTPerformanceTier::HardwareRT ? "HardwareRT" : "SoftwareRT",
        static_cast<u32>(m_info.activeQuality));
}

u32 VulkanRTCapability::GetRequiredExtensions(
    const char** outExtensions, u32 maxExtensions) const
{
    // Always request RT extensions if available (RT is always the primary path)
    if (!m_info.hasAccelerationStructure || !m_info.hasRayQuery || !m_info.hasDeferredHostOps)
    {
        return 0;
    }

    u32 count = 0;
    if (count < maxExtensions) { outExtensions[count++] = kExtAccelerationStructure; }
    if (count < maxExtensions) { outExtensions[count++] = kExtRayQuery; }
    if (count < maxExtensions) { outExtensions[count++] = kExtDeferredHostOps; }
    return count;
}

void VulkanRTCapability::SetShadowMode(ShadowMode mode)
{
    if (mode == ShadowMode::CSMDebug)
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "[RT] Shadow mode set to CSMDebug — this is a DEBUG-ONLY mode. "
            "Not intended for production rendering.");
    }
    m_info.activeMode = mode;
}

void VulkanRTCapability::SetActiveTier(ShadowTier tier)
{
    // Legacy compat — map to shadow mode
    if (tier == ShadowTier::CSMOnly)
    {
        SetShadowMode(ShadowMode::CSMDebug);
    }
    else
    {
        SetShadowMode(ShadowMode::RayTraced);
    }
    m_info.activeTier = tier;
}

void VulkanRTCapability::SetActiveQuality(ShadowQuality quality)
{
    m_info.activeQuality = quality;
}

f32 VulkanRTCapability::ShadowResolutionScale() const
{
    // Stability-first default: keep RT mask at full resolution for all quality
    // tiers to avoid persistent edge halos from half/quarter-res visibility.
    // Performance scaling remains controlled by culling/range knobs.
    switch (m_info.activeQuality)
    {
        case ShadowQuality::Ultra:
        case ShadowQuality::High:
        case ShadowQuality::Medium:
        case ShadowQuality::Low:
            return 1.0f;
    }
    return 1.0f;
}

bool VulkanRTCapability::IsCheckerboardEnabled() const
{
    // Disable checkerboard by default: alternating stale pixels can create
    // camera-dependent RT shadow fringes at contact edges.
    return false;
}

u32 VulkanRTCapability::SpatialDenoisePassCount() const
{
    // Keep a minimum of 2 passes for edge stability now that RT runs full-res.
    switch (m_info.activeQuality)
    {
        case ShadowQuality::Ultra:  return 3;
        case ShadowQuality::High:   return 2;
        case ShadowQuality::Medium: return 2;
        case ShadowQuality::Low:    return 2;
    }
    return 2;
}

// ── Private Helpers ──────────────────────────────────────────────────────────

bool VulkanRTCapability::CheckExtensionSupport(
    VkPhysicalDevice physDevice, const char* extensionName) const
{
    u32 extCount = 0;
    vkEnumerateDeviceExtensionProperties(physDevice, nullptr, &extCount, nullptr);

    constexpr u32 kMaxExtProps = 512;
    VkExtensionProperties extensions[kMaxExtProps];
    if (extCount > kMaxExtProps) { extCount = kMaxExtProps; }
    vkEnumerateDeviceExtensionProperties(physDevice, nullptr, &extCount, extensions);

    for (u32 i = 0; i < extCount; ++i)
    {
        if (std::strcmp(extensions[i].extensionName, extensionName) == 0)
        {
            return true;
        }
    }
    return false;
}

bool VulkanRTCapability::DetectHardwareRTCores(VkPhysicalDevice physDevice) const
{
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(physDevice, &props);

    const u32 vendorID  = props.vendorID;
    const u32 deviceID  = props.deviceID;

    // NVIDIA: Turing (RTX 20xx, GTX 16xx does NOT have RT cores) and newer
    // RTX 20xx: device IDs 0x1E00-0x1F99 (Turing with RT)
    // RTX 30xx: device IDs 0x2200-0x2599 (Ampere)
    // RTX 40xx: device IDs 0x2600-0x28FF (Ada Lovelace)
    // RTX 50xx: device IDs 0x2900+ (Blackwell)
    if (vendorID == kVendorNVIDIA)
    {
        // Query ray tracing pipeline properties — if maxRayRecursionDepth > 0,
        // the GPU has hardware RT support
        if (m_info.hasAccelerationStructure)
        {
            VkPhysicalDeviceAccelerationStructureFeaturesKHR accelFeatures{};
            accelFeatures.sType =
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;

            VkPhysicalDeviceFeatures2 features2{};
            features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
            features2.pNext = &accelFeatures;

            vkGetPhysicalDeviceFeatures2(physDevice, &features2);

            if (accelFeatures.accelerationStructure == VK_TRUE)
            {
                // NVIDIA: GTX 16xx supports AS in software but no HW RT
                // Use device ID heuristic: RTX cards start at 0x1E00 (Turing RTX)
                if (deviceID >= 0x1E00)
                {
                    return true;
                }
            }
        }
        return false;
    }

    // AMD: RDNA2 (RX 6000) and newer have ray accelerators
    if (vendorID == kVendorAMD)
    {
        // RDNA2: device IDs 0x73xx (Navi 21/22/23/24)
        // RDNA3: device IDs 0x74xx (Navi 31/32/33)
        // RDNA4: device IDs 0x75xx+
        if (deviceID >= 0x7300)
        {
            return true;
        }
        return false;
    }

    // Intel: Arc Alchemist (DG2) and newer
    if (vendorID == kVendorIntel)
    {
        // Arc A-series: device IDs 0x56xx
        if ((deviceID & 0xFF00) == 0x5600)
        {
            return true;
        }
        return false;
    }

    // Unknown vendor — assume no HW RT
    return false;
}

} // namespace Genesis::Render
