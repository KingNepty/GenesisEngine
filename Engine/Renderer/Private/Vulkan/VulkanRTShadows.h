#pragma once

/// @file VulkanRTShadows.h
/// @brief Ray-traced shadow rendering pipeline — compute shader dispatch.
/// @details Manages the compute pipeline and resources for casting shadow rays:
///            - Reads depth buffer + scene TLAS
///            - Dispatches compute shader with ray queries
///            - Outputs R8_UNORM shadow mask (1.0 = lit, 0.0 = shadow)
///
///          Supports full-resolution and half-resolution modes.
///          Integrates with the denoiser for temporal + spatial filtering.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/Vec3.h>
#include <Genesis/Core/Math/Mat4x4.h>
#include "VulkanShader.h"
#include "VulkanMemory.h"
#include <vulkan/vulkan.h>
#include <cstddef>

// VMA forward declarations
struct VmaAllocation_T;
using VmaAllocation = VmaAllocation_T*;

namespace Genesis::Render
{

enum class RTShadowDebugMode : u32
{
    None             = 0,
    RayDirectionY    = 1,
    WorldNormalY     = 2,
    RayOriginBias    = 3,
};

class VulkanDevice;
class VulkanMemory;
class VulkanShader;
class VulkanAccelStructure;
struct VulkanImage;
enum class ShadowQuality : u8;

// ── Push Constants for RT Shadow Compute ─────────────────────────────────────

/// @brief Per-dispatch parameters pushed to the RT shadow compute shader.
struct RTShadowPushConstants
{
    f32 lightDirX;            ///< Light direction X (normalized, world-space).
    f32 lightDirY;            ///< Light direction Y.
    f32 lightDirZ;            ///< Light direction Z.
    f32 shadowBias;           ///< tMin for ray origin offset.

    f32 normalBias;           ///< Offset along surface normal.
    f32 maxRayDistance;       ///< tMax — max shadow ray length.
    u32 frameIndex;           ///< Frame counter for jitter / checkerboard.
    u32 debugMode;            ///< RTShadowDebugMode.

    f32 texelSizeX;           ///< 1.0 / shadowWidth.
    f32 texelSizeY;           ///< 1.0 / shadowHeight.
    u32 shadowWidth;          ///< Shadow mask texture width.
    u32 shadowHeight;         ///< Shadow mask texture height.

    u32 cullingFlags;               ///< Bitmask from RTShadowCullingFlags.
    f32 smallObjectScreenRadiusPx;  ///< Receiver/caster tiny-size cull threshold.
    f32 shadowLodDepthThreshold;    ///< Normalized depth threshold for shadow LOD skipping.
    u32 drawMetadataCount;          ///< Number of valid entries in draw metadata buffer.

    f32 invViewProj[16];      ///< Camera inverse view-projection (column-major).
};

static_assert(sizeof(RTShadowPushConstants) <= 128,
    "Push constants must fit within guaranteed 128-byte limit");

/// @brief Per-draw metadata used for RT alpha-tested shadow intersections.
struct RTShadowDrawMetadata
{
    u64 vertexAddress = 0;          ///< Device address of mesh vertex buffer.
    u64 indexAddress = 0;           ///< Device address of mesh index buffer.
    u32 vertexStride = 0;           ///< Bytes per vertex.
    u32 indexOffset = 0;            ///< Base index offset for this draw.
    u32 alphaType = 0;              ///< Scene::AlphaType value.
    f32 alphaCutoff = 0.5f;         ///< Masked alpha threshold.
    u32 albedoTextureIndex = 0;     ///< Bindless texture index for albedo alpha channel.
    u32 uvOffsetBytes = 24;         ///< Byte offset of UV in vertex layout.
    f32 baseColorAlpha = 1.0f;      ///< Material base color alpha multiplier.
    u32 tangentOffsetBytes = 44;    ///< Byte offset of tangent in vertex layout (w used as wind mask).
    u32 windEnabled = 0;            ///< Global/per-draw wind toggle from GpuTransform.
    u32 materialWindEnabled = 0;    ///< Material wind toggle.
    u32 windDistributionType = 0;   ///< BindlessMeshDrawDesc::WindDistributionType.
    f32 windAmplitude = 0.0f;
    f32 windFrequency = 0.0f;
    f32 windStiffness = 0.0f;
    f32 windGustStrength = 0.0f;
    f32 windPhase = 0.0f;
    f32 windStrength = 1.0f;
    f32 windDirOffset = 0.0f;
    f32 windTime = 0.0f;
    f32 windSpeed = 0.0f;
    f32 windGlobalStrength = 0.0f;
    f32 windDirection[2] = { 1.0f, 0.0f };
    f32 reserved0 = 0.0f;
};

static_assert(sizeof(RTShadowDrawMetadata) == 112,
    "RTShadowDrawMetadata must match RTShadow.comp.glsl layout");
static_assert(offsetof(RTShadowDrawMetadata, vertexAddress) == 0,
    "RTShadowDrawMetadata::vertexAddress offset mismatch");
static_assert(offsetof(RTShadowDrawMetadata, indexAddress) == 8,
    "RTShadowDrawMetadata::indexAddress offset mismatch");
static_assert(offsetof(RTShadowDrawMetadata, vertexStride) == 16,
    "RTShadowDrawMetadata::vertexStride offset mismatch");
static_assert(offsetof(RTShadowDrawMetadata, indexOffset) == 20,
    "RTShadowDrawMetadata::indexOffset offset mismatch");
static_assert(offsetof(RTShadowDrawMetadata, alphaType) == 24,
    "RTShadowDrawMetadata::alphaType offset mismatch");
static_assert(offsetof(RTShadowDrawMetadata, alphaCutoff) == 28,
    "RTShadowDrawMetadata::alphaCutoff offset mismatch");
static_assert(offsetof(RTShadowDrawMetadata, albedoTextureIndex) == 32,
    "RTShadowDrawMetadata::albedoTextureIndex offset mismatch");
static_assert(offsetof(RTShadowDrawMetadata, uvOffsetBytes) == 36,
    "RTShadowDrawMetadata::uvOffsetBytes offset mismatch");
static_assert(offsetof(RTShadowDrawMetadata, baseColorAlpha) == 40,
    "RTShadowDrawMetadata::baseColorAlpha offset mismatch");
static_assert(offsetof(RTShadowDrawMetadata, tangentOffsetBytes) == 44,
    "RTShadowDrawMetadata::tangentOffsetBytes offset mismatch");
static_assert(offsetof(RTShadowDrawMetadata, windEnabled) == 48,
    "RTShadowDrawMetadata::windEnabled offset mismatch");
static_assert(offsetof(RTShadowDrawMetadata, materialWindEnabled) == 52,
    "RTShadowDrawMetadata::materialWindEnabled offset mismatch");
static_assert(offsetof(RTShadowDrawMetadata, windDistributionType) == 56,
    "RTShadowDrawMetadata::windDistributionType offset mismatch");
static_assert(offsetof(RTShadowDrawMetadata, windAmplitude) == 60,
    "RTShadowDrawMetadata::windAmplitude offset mismatch");
static_assert(offsetof(RTShadowDrawMetadata, windFrequency) == 64,
    "RTShadowDrawMetadata::windFrequency offset mismatch");
static_assert(offsetof(RTShadowDrawMetadata, windStiffness) == 68,
    "RTShadowDrawMetadata::windStiffness offset mismatch");
static_assert(offsetof(RTShadowDrawMetadata, windGustStrength) == 72,
    "RTShadowDrawMetadata::windGustStrength offset mismatch");
static_assert(offsetof(RTShadowDrawMetadata, windPhase) == 76,
    "RTShadowDrawMetadata::windPhase offset mismatch");
static_assert(offsetof(RTShadowDrawMetadata, windStrength) == 80,
    "RTShadowDrawMetadata::windStrength offset mismatch");
static_assert(offsetof(RTShadowDrawMetadata, windDirOffset) == 84,
    "RTShadowDrawMetadata::windDirOffset offset mismatch");
static_assert(offsetof(RTShadowDrawMetadata, windTime) == 88,
    "RTShadowDrawMetadata::windTime offset mismatch");
static_assert(offsetof(RTShadowDrawMetadata, windSpeed) == 92,
    "RTShadowDrawMetadata::windSpeed offset mismatch");
static_assert(offsetof(RTShadowDrawMetadata, windGlobalStrength) == 96,
    "RTShadowDrawMetadata::windGlobalStrength offset mismatch");
static_assert(offsetof(RTShadowDrawMetadata, windDirection) == 100,
    "RTShadowDrawMetadata::windDirection offset mismatch");
static_assert(offsetof(RTShadowDrawMetadata, reserved0) == 108,
    "RTShadowDrawMetadata::reserved0 offset mismatch");

// ── RT Shadow Configuration ──────────────────────────────────────────────────

enum RTShadowCullingFlags : u32
{
    RTShadowCull_Backface           = (1u << 0u),
    RTShadowCull_ShadowLod          = (1u << 1u),
    RTShadowCull_SkipFullyLit       = (1u << 2u),
    RTShadowCull_ShadowDistance     = (1u << 3u),
    RTShadowCull_Checkerboard       = (1u << 4u),
};

/// @brief Configuration for the RT shadow rendering pass.
struct RTShadowConfig
{
    f32  shadowBias        = 0.01f;     ///< tMin bias for shadow rays.
    f32  normalBias        = 0.05f;     ///< Normal-based offset.
    f32  maxRayDistance     = 500.0f;    ///< Maximum shadow ray length.
    f32  shadowDistance     = 50.0f;     ///< Legacy compatibility value (mapped to maxRayDistance).
    bool checkerboard      = false;      ///< Trace half pixels per frame.
    f32  resolutionScale   = 1.0f;      ///< 1.0 = full, 0.5 = half-res.
    u32  cullingFlags      = RTShadowCull_Backface | RTShadowCull_ShadowDistance;
    f32  smallObjectScreenRadiusPx = 1.5f; ///< Tiny projected receiver threshold.
    f32  shadowLodDepthThreshold = 0.75f;  ///< Normalized depth threshold for LOD skipping.
    RTShadowDebugMode debugMode = RTShadowDebugMode::None; ///< Optional RT debug visualization.
};

// ── VulkanRTShadows ──────────────────────────────────────────────────────────

/// @brief Ray-traced shadow compute pipeline.
///
/// Usage (each frame):
///   1. SetLightDirection(), SetCameraData()
///   2. RecordDispatch(cmd, accelStruct, depthImage)
///   3. Outputs shadow mask ready for denoiser or direct use
class VulkanRTShadows
{
public:
    VulkanRTShadows() = default;
    ~VulkanRTShadows();

    VulkanRTShadows(const VulkanRTShadows&) = delete;
    VulkanRTShadows& operator=(const VulkanRTShadows&) = delete;

    /// @brief Initializes compute pipeline and shadow mask textures.
    /// @param device Vulkan device (must have ray query enabled).
    /// @param memory VMA allocator.
    /// @param shader Shader loader.
    /// @param width  Render target width.
    /// @param height Render target height.
    /// @return true on success.
    [[nodiscard]] bool Initialize(
        VulkanDevice*  device,
        VulkanMemory*  memory,
        VulkanShader*  shader,
        u32            width,
        u32            height,
        VkDescriptorSetLayout bindlessTextureSetLayout,
        VkDescriptorSet       bindlessTextureSet);

    /// @brief Destroys all RT shadow resources.
    void Shutdown();

    /// @brief Resizes the shadow mask textures.
    void Resize(u32 width, u32 height);

    // ── Per-Frame Setup ──────────────────────────────────────────────────

    /// @brief Sets light direction for this frame's shadow rays.
    void SetLightDirection(const Vec3& direction);

    /// @brief Sets camera inverse view-projection for world-space reconstruction.
    void SetCameraData(const Mat4x4& invViewProj);

    /// @brief Sets shadow rendering configuration.
    void SetConfig(const RTShadowConfig& config);

    /// @brief Uploads per-draw metadata used by RT alpha testing.
    void SetDrawMetadata(u32 frameIndex, const RTShadowDrawMetadata* draws, u32 count);

    /// @brief Returns the current configuration (read-only).
    [[nodiscard]] const RTShadowConfig& Config() const { return m_config; }

    // ── Dispatch ─────────────────────────────────────────────────────────

    /// @brief Records the RT shadow compute dispatch to the command buffer.
    /// @param cmd Command buffer (must be in recording state).
    /// @param accelStruct Acceleration structure manager (provides TLAS).
    /// @param depthImage Depth buffer image to read world positions from.
    /// @param depthView  Depth buffer image view.
    /// @param frameIndex Current frame-in-flight index.
    void RecordDispatch(
        VkCommandBuffer       cmd,
        VulkanAccelStructure& accelStruct,
        VkImage               depthImage,
        VkImageView           depthView,
        u32                   frameIndex);

    // ── Accessors ────────────────────────────────────────────────────────

    /// @brief Returns the raw (noisy) shadow mask image.
    [[nodiscard]] VkImage     ShadowMaskImage() const;
    [[nodiscard]] VkImageView ShadowMaskView()  const;

    /// @brief Returns the shadow mask resolution.
    [[nodiscard]] u32 ShadowWidth()  const { return m_shadowWidth; }
    [[nodiscard]] u32 ShadowHeight() const { return m_shadowHeight; }

    /// @brief Returns true if the RT shadow system is ready to render.
    [[nodiscard]] bool IsReady() const { return m_isReady; }

    /// @brief Returns ray query count estimated for the most recent dispatch.
    [[nodiscard]] u32 LastRayQueriesPerFrame() const { return m_lastRayQueriesPerFrame; }

    /// @brief Returns shadow ray count estimated for the most recent dispatch.
    [[nodiscard]] u32 LastShadowRaysPerFrame() const { return m_lastShadowRaysPerFrame; }

private:
    /// @brief Creates the compute pipeline for RT shadow dispatch.
    bool CreateComputePipeline();

    /// @brief Creates the descriptor set layout and pool for RT shadow resources.
    bool CreateDescriptorResources();

    /// @brief Creates per-frame draw metadata buffers.
    bool CreateDrawMetadataBuffers();

    /// @brief Destroys per-frame draw metadata buffers.
    void DestroyDrawMetadataBuffers();

    /// @brief Creates the shadow mask output textures.
    bool CreateShadowMaskTextures(u32 width, u32 height);

    /// @brief Destroys shadow mask textures (for resize).
    void DestroyShadowMaskTextures();

    /// @brief Updates descriptor sets for the current dispatch.
    void UpdateDescriptors(
        VkAccelerationStructureKHR tlas,
        VkImageView                depthView,
        u32                        frameIndex);

    static constexpr u32 kMaxRTShadowDrawMetadata = 4096;

    VulkanDevice*  m_device  = nullptr;
    VulkanMemory*  m_memory  = nullptr;
    VulkanShader*  m_shaderSystem = nullptr;

    // ── Compute pipeline ─────────────────────────────────────
    VkPipeline       m_pipeline       = VK_NULL_HANDLE;
    VkPipelineLayout m_pipelineLayout = VK_NULL_HANDLE;
    ShaderModule*    m_computeShader  = nullptr;
    ShaderModule     m_computeShaderStorage{};

    // ── Descriptor resources ─────────────────────────────────
    VkDescriptorSetLayout m_descSetLayout = VK_NULL_HANDLE;
    VkDescriptorPool      m_descPool      = VK_NULL_HANDLE;

    /// @brief One descriptor set per frame in flight.
    static constexpr u32 kMaxFramesInFlight = 3;
    VkDescriptorSet m_descSets[kMaxFramesInFlight]{};

    // ── Draw metadata (alpha-tested RT shadow support) ─────────────────
    VulkanBuffer m_drawMetadataBuffers[kMaxFramesInFlight]{};
    u32          m_drawMetadataCount[kMaxFramesInFlight]{};

    // Shared bindless texture descriptor set (set 0).
    VkDescriptorSetLayout m_bindlessTextureSetLayout = VK_NULL_HANDLE;
    VkDescriptorSet       m_bindlessTextureSet       = VK_NULL_HANDLE;

    // ── Shadow mask output ───────────────────────────────────
    VulkanImage* m_shadowMask = nullptr;
    VkSampler    m_depthSampler = VK_NULL_HANDLE;

    // Shadow mask storage (owned, not VulkanImage because we need finer control)
    VkImage       m_shadowMaskImage      = VK_NULL_HANDLE;
    VkImageView   m_shadowMaskView       = VK_NULL_HANDLE;
    VmaAllocation m_shadowMaskAllocation  = nullptr;

    // ── Configuration ────────────────────────────────────────
    u32  m_renderWidth   = 0;
    u32  m_renderHeight  = 0;
    u32  m_shadowWidth   = 0;
    u32  m_shadowHeight  = 0;

    RTShadowConfig m_config{};
    Vec3           m_lightDirection = Vec3(0.0f, -1.0f, 0.0f);
    Mat4x4         m_invViewProj;
    u32            m_frameCounter = 0;
    u32            m_lastRayQueriesPerFrame = 0;
    u32            m_lastShadowRaysPerFrame = 0;
    bool           m_shadowMaskInitialized = false;

    bool m_isReady = false;
};

} // namespace Genesis::Render
