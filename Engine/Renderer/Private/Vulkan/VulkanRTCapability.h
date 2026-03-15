#pragma once

/// @file VulkanRTCapability.h
/// @brief Ray tracing hardware capability detection and tier classification.
/// @details Probes the physical device for VK_KHR_acceleration_structure,
///          VK_KHR_ray_query, and VK_KHR_deferred_host_operations support.
///          Classifies the GPU into one of three shadow tiers:
///            Tier 0 — CSM only (no RT extensions)
///            Tier 1 — Hybrid  (RT extensions, no dedicated RT cores / budget-limited)
///            Tier 2 — Full RT (RT extensions + dedicated RT hardware)
///
///          The tier determines the shadow rendering path used each frame.

#include <Genesis/Core/Types.h>
#include <Genesis/Renderer/ShadowTypes.h>
#include <vulkan/vulkan.h>

namespace Genesis::Render
{

class VulkanDevice;

// ── Shadow Tier ──────────────────────────────────────────────────────────────

/// @brief Hardware-determined shadow quality tier.
enum class ShadowTier : u8
{
    CSMOnly  = 0,   ///< No ray tracing — cascaded shadow maps only.
    HybridRT = 1,   ///< RT available, half-res or budget-limited + CSM far field.
    FullRT   = 2,   ///< Hardware RT cores — full-resolution ray-traced shadows.
};

/// @brief Shadow quality preset controlling resolution, denoise, and ray budget.
enum class ShadowQuality : u8
{
    Low    = 0,   ///< CSM only (Tier 0) or minimal RT.
    Medium = 1,   ///< Half-res RT + checkerboard + CSM fallback.
    High   = 2,   ///< Full-res RT, 1 ray/pixel, temporal + spatial denoise.
    Ultra  = 3,   ///< Full-res RT, 1 ray/pixel + jitter, max denoise passes.
};

// ── RT Capability Info ───────────────────────────────────────────────────────

/// @brief Detailed ray tracing capability information for the current GPU.
struct RTCapabilityInfo
{
    // ── Extension support ─────────────────────────────────────
    bool hasAccelerationStructure = false;   ///< VK_KHR_acceleration_structure
    bool hasRayQuery              = false;   ///< VK_KHR_ray_query
    bool hasDeferredHostOps       = false;   ///< VK_KHR_deferred_host_operations

    // ── Device properties ─────────────────────────────────────
    bool hasHardwareRTCores      = false;   ///< Heuristic: dedicated RT accelerator
    bool isDiscreteGPU           = false;   ///< Discrete GPU (not integrated)
    u64  deviceLocalMemoryMB     = 0;       ///< Total device-local VRAM in MB

    // ── Acceleration structure limits ─────────────────────────
    u64  maxGeometryCount        = 0;       ///< Max geometries per BLAS
    u64  maxInstanceCount        = 0;       ///< Max instances in TLAS
    u64  maxPrimitiveCount       = 0;       ///< Max triangles per geometry
    u32  minAccelStructScratchAlignment = 0;

    // ── Determined tier ───────────────────────────────────────
    ShadowTier   maxTier        = ShadowTier::CSMOnly;    ///< Legacy compat.
    ShadowTier   activeTier     = ShadowTier::CSMOnly;    ///< Legacy compat.
    ShadowQuality activeQuality = ShadowQuality::Low;

    // ── RT-primary fields (Phase 15-RT) ───────────────────────
    ShadowMode       activeMode = ShadowMode::RayTraced;  ///< Current shadow mode.
    RTPerformanceTier perfTier  = RTPerformanceTier::SoftwareRT; ///< Quality tier.
    u32              maxRaysPerPixel     = 1;    ///< Ray budget per pixel.
    bool             earlyRayTermination = true; ///< Terminate ray on first hit.
    f32              maxShadowDistance   = 50.0f; ///< Maximum RT shadow distance (meters).
};

// ── VulkanRTCapability ───────────────────────────────────────────────────────

/// @brief Probes physical device capabilities and determines RT shadow tier.
///
/// Call Probe() after VulkanDevice::Initialize(). The returned RTCapabilityInfo
/// determines which shadow rendering path the engine uses.
///
/// Usage:
///   VulkanRTCapability rtCap;
///   rtCap.Probe(device);
///   if (rtCap.Info().maxTier >= ShadowTier::HybridRT) { ... }
class VulkanRTCapability
{
public:
    VulkanRTCapability() = default;

    /// @brief Probes the physical device for RT capabilities.
    /// @param device Initialized VulkanDevice.
    void Probe(const VulkanDevice& device);

    /// @brief Returns the probed capability info.
    [[nodiscard]] const RTCapabilityInfo& Info() const { return m_info; }

    /// @brief Returns true if ray-traced shadows can be enabled (Tier >= 1).
    [[nodiscard]] bool IsRTAvailable() const
    {
        return m_info.maxTier >= ShadowTier::HybridRT;
    }

    /// @brief Returns the list of device extensions needed for the active tier.
    /// @param outExtensions Array to fill with extension name pointers.
    /// @param maxExtensions Maximum capacity of outExtensions.
    /// @return Number of extensions written.
    [[nodiscard]] u32 GetRequiredExtensions(
        const char** outExtensions, u32 maxExtensions) const;

    /// @brief Overrides the active tier (e.g., user forces CSM only).
    void SetActiveTier(ShadowTier tier);

    /// @brief Sets the active quality preset.
    void SetActiveQuality(ShadowQuality quality);

    /// @brief Sets the active shadow mode (RT or CSM debug).
    void SetShadowMode(ShadowMode mode);

    /// @brief Returns true when ray-traced shadows are active (default).
    [[nodiscard]] bool IsRTActive() const
    {
        return m_info.activeMode == ShadowMode::RayTraced;
    }

    /// @brief Returns true when CSM debug mode is active.
    [[nodiscard]] bool IsCSMDebugActive() const
    {
        return m_info.activeMode == ShadowMode::CSMDebug;
    }

    /// @brief Returns the performance tier (quality scaling, not technique).
    [[nodiscard]] RTPerformanceTier PerformanceTier() const
    {
        return m_info.perfTier;
    }

    /// @brief Returns the shadow resolution scale for the current quality.
    [[nodiscard]] f32 ShadowResolutionScale() const;

    /// @brief Returns whether checkerboard rendering is active.
    [[nodiscard]] bool IsCheckerboardEnabled() const;

    /// @brief Returns the number of spatial denoise passes for current quality.
    [[nodiscard]] u32 SpatialDenoisePassCount() const;

private:
    /// @brief Checks extension availability on the physical device.
    bool CheckExtensionSupport(VkPhysicalDevice physDevice, const char* extensionName) const;

    /// @brief Heuristic: determines if dedicated RT cores are present.
    bool DetectHardwareRTCores(VkPhysicalDevice physDevice) const;

    RTCapabilityInfo m_info{};
};

} // namespace Genesis::Render
