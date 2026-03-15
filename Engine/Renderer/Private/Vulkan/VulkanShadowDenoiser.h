#pragma once

/// @file VulkanShadowDenoiser.h
/// @brief Temporal + spatial denoiser for noisy RT shadow masks.
/// @details Two-stage pipeline:
///          1. **Temporal accumulation**: reprojects previous shadow mask via
///             motion vectors / depth similarity; blends with current frame.
///          2. **Spatial filter** (à trous wavelet): edge-preserving bilateral
///             filter using depth + normal weights, multiple iterations with
///             increasing kernel stride (1, 2, 4).
///
///          Input:  noisy R8_UNORM shadow mask (from VulkanRTShadows).
///          Output: denoised R8_UNORM shadow mask ready for lighting.

#include <Genesis/Core/Types.h>
#include "VulkanShader.h"
#include <vulkan/vulkan.h>

// VMA forward declarations
struct VmaAllocator_T;
using VmaAllocator = VmaAllocator_T*;
struct VmaAllocation_T;
using VmaAllocation = VmaAllocation_T*;

namespace Genesis::Render
{

class VulkanDevice;
class VulkanMemory;
class VulkanShader;

// ── Denoiser Configuration ───────────────────────────────────────────────────

/// @brief Configuration for the shadow denoiser passes.
struct ShadowDenoiserConfig
{
    f32  temporalAlpha    = 0.05f;     ///< Blend weight for new frame (lower = more stable).
    f32  depthThreshold   = 0.02f;     ///< Relative depth diff for history rejection.
    f32  normalThreshold  = 0.9f;      ///< Min dot(prevN, currN) for history acceptance.
    u32  spatialPasses    = 3;         ///< Number of à trous filter iterations (1–5).
    f32  spatialSigma     = 1.0f;      ///< Spatial kernel weight falloff.
    f32  depthSigma       = 1.0f;      ///< Depth edge-stopping sigma.
    bool enabled          = true;       ///< Master enable for the denoiser.
};

// ── Temporal Accumulation Push Constants ─────────────────────────────────────

/// @brief Push constants for the temporal accumulation compute shader.
struct TemporalPushConstants
{
    f32  texelSizeX;         ///< 1.0 / width.
    f32  texelSizeY;         ///< 1.0 / height.
    u32  width;
    u32  height;
    f32  temporalAlpha;      ///< Blend weight for the current frame.
    f32  depthThreshold;     ///< Depth-based history rejection threshold.
    f32  normalThreshold;    ///< Normal-based history rejection threshold.
    u32  frameIndex;
    f32  reprojection[16];   ///< prevViewProj * inverse(currViewProj), column-major.
};

static_assert(sizeof(TemporalPushConstants) <= 128,
    "Temporal push constants must fit 128 bytes");

// ── Spatial Filter Push Constants ────────────────────────────────────────────

/// @brief Push constants for the à trous spatial filter compute shader.
struct SpatialPushConstants
{
    f32  texelSizeX;
    f32  texelSizeY;
    u32  width;
    u32  height;
    u32  stepSize;           ///< Kernel step (1, 2, 4, 8, ...).
    f32  spatialSigma;       ///< Spatial weight falloff.
    f32  depthSigma;         ///< Depth edge-stopping sigma.
    u32  _pad0;
};

static_assert(sizeof(SpatialPushConstants) <= 128,
    "Spatial push constants must fit 128 bytes");

// ── VulkanShadowDenoiser ─────────────────────────────────────────────────────

/// @brief Shadow mask denoiser with temporal + spatial passes.
///
/// **Pipeline**:
/// ```
/// NoisyShadow → Temporal Accumulation → Spatial (à trous × N) → DenoisedShadow
/// ```
///
/// Maintains a ping-pong history buffer and a sample-count texture
/// (R8_UINT) for adaptive temporal blending.
class VulkanShadowDenoiser
{
public:
    VulkanShadowDenoiser() = default;
    ~VulkanShadowDenoiser();

    VulkanShadowDenoiser(const VulkanShadowDenoiser&) = delete;
    VulkanShadowDenoiser& operator=(const VulkanShadowDenoiser&) = delete;

    /// @brief Initializes denoiser pipelines and intermediate textures.
    /// @param device Vulkan device.
    /// @param memory VMA allocator.
    /// @param shader Shader loader.
    /// @param width  Shadow mask width.
    /// @param height Shadow mask height.
    /// @return true on success.
    [[nodiscard]] bool Initialize(
        VulkanDevice*  device,
        VulkanMemory*  memory,
        VulkanShader*  shader,
        u32            width,
        u32            height);

    /// @brief Destroys all denoiser resources.
    void Shutdown();

    /// @brief Resizes all intermediate textures.
    void Resize(u32 width, u32 height);

    /// @brief Sets the denoiser configuration.
    void SetConfig(const ShadowDenoiserConfig& config);

    /// @brief Sets temporal reprojection matrix for motion-vector-style history sampling.
    /// @param matrix prevViewProj * inverse(currViewProj), column-major.
    void SetReprojectionMatrix(const f32* matrix);

    /// @brief Records all denoiser dispatch passes to the command buffer.
    /// @param cmd       Command buffer in recording state.
    /// @param noisyMask The raw shadow mask image view from VulkanRTShadows.
    /// @param depthView The scene depth buffer image view.
    /// @param frameIndex Current frame-in-flight index.
    void RecordDenoise(
        VkCommandBuffer cmd,
        VkImageView     noisyMask,
        VkImageView     depthView,
        u32             frameIndex);

    /// @brief Returns the final denoised shadow mask image.
    [[nodiscard]] VkImage     DenoisedImage() const;
    [[nodiscard]] VkImageView DenoisedView()  const;

    /// @brief Returns true if the denoiser is initialized and ready.
    [[nodiscard]] bool IsReady() const { return m_isReady; }

private:
    // ── Internal resource types ──────────────────────────────────────────

    /// @brief A single R8_UNORM image used as intermediate or history buffer.
    struct FilterImage
    {
        VkImage       image      = VK_NULL_HANDLE;
        VkImageView   view       = VK_NULL_HANDLE;
        VmaAllocation allocation = nullptr;
    };

    // ── Pipeline creation ────────────────────────────────────────────────

    bool CreateTemporalPipeline();
    bool CreateSpatialPipeline();
    bool CreateDescriptorResources();
    bool CreateFilterImages(u32 width, u32 height);
    void DestroyFilterImages();

    // ── Dispatch helpers ─────────────────────────────────────────────────

    /// @brief Records the temporal accumulation pass.
    void RecordTemporalPass(
        VkCommandBuffer cmd,
        VkImageView     noisyMask,
        VkImageView     depthView,
        u32             frameIndex);

    /// @brief Records a single à trous spatial pass.
    void RecordSpatialPass(
        VkCommandBuffer cmd,
        VkImageView     inputView,
        VkImageView     outputView,
        VkImageView     depthView,
        u32             stepSize,
        u32             frameIndex);

    /// @brief Inserts a compute → compute image barrier.
    static void InsertComputeBarrier(
        VkCommandBuffer cmd,
        VkImage         image);

    // ── Device references ────────────────────────────────────────────────

    VulkanDevice*  m_device  = nullptr;
    VulkanMemory*  m_memory  = nullptr;
    VulkanShader*  m_shaderSystem = nullptr;

    // ── Temporal pipeline ────────────────────────────────────────────────

    VkPipeline       m_temporalPipeline = VK_NULL_HANDLE;
    VkPipelineLayout m_temporalLayout   = VK_NULL_HANDLE;
    ShaderModule     m_temporalShader{};

    // ── Spatial pipeline ─────────────────────────────────────────────────

    VkPipeline       m_spatialPipeline = VK_NULL_HANDLE;
    VkPipelineLayout m_spatialLayout   = VK_NULL_HANDLE;
    ShaderModule     m_spatialShader{};

    // ── Descriptors ──────────────────────────────────────────────────────

    VkDescriptorSetLayout m_temporalDescLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout m_spatialDescLayout  = VK_NULL_HANDLE;
    VkDescriptorPool      m_descPool           = VK_NULL_HANDLE;

    /// @brief Per-frame descriptor sets for temporal pass.
    static constexpr u32 kMaxFramesInFlight = 3;
    VkDescriptorSet m_temporalSets[kMaxFramesInFlight]{};

    /// @brief Spatial pass descriptors — one per pass per frame.
    /// Index: [frameIndex * kMaxSpatialPasses + passIndex].
    static constexpr u32 kMaxSpatialPasses = 5;
    VkDescriptorSet m_spatialSets[kMaxFramesInFlight * kMaxSpatialPasses]{};

    VkSampler m_nearestSampler = VK_NULL_HANDLE;

    // ── Intermediate textures ────────────────────────────────────────────

    /// @brief Ping-pong history buffers for temporal accumulation.
    FilterImage m_history[2]{};
    bool        m_historyInitialized[2]{};
    u32         m_currentHistory = 0;

    /// @brief Ping-pong intermediate buffers for spatial filtering.
    FilterImage m_spatialPingPong[2]{};

    /// @brief Sample count per pixel (for adaptive temporal blending).
    FilterImage m_sampleCount{};

    // ── Configuration ────────────────────────────────────────────────────

    u32  m_width  = 0;
    u32  m_height = 0;
    u32  m_frameCounter = 0;
    f32  m_reprojection[16]{};

    ShadowDenoiserConfig m_config{};
    bool m_isReady = false;
};

} // namespace Genesis::Render
