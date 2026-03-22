#pragma once

/// @file VulkanAccelStructure.h
/// @brief BLAS/TLAS acceleration structure management for ray-traced shadows.
/// @details Manages Bottom-Level (per-mesh) and Top-Level (per-scene) acceleration
///          structures using VK_KHR_acceleration_structure. Handles:
///            - BLAS build for static and dynamic meshes
///            - TLAS rebuild per frame with current instance transforms
///            - Per-frame TLAS storage to avoid destroying in-flight AS objects
///            - Scratch buffer management and reuse
///            - Instance buffer triple-buffering for frames in flight
///
///          Depends on VK_KHR_acceleration_structure being enabled on the device.

#include <Genesis/Core/Types.h>
#include <Genesis/Core/Math/Mat4x4.h>
#include <Genesis/Core/Math/Vec3.h>
#include <vulkan/vulkan.h>

// VMA forward declarations
struct VmaAllocation_T;
using VmaAllocation = VmaAllocation_T*;

namespace Genesis::Render
{

class VulkanDevice;
class VulkanMemory;

// ── Constants ────────────────────────────────────────────────────────────────

static constexpr u32 kMaxBLAS                = 1024;   ///< Max unique meshes with BLAS.
static constexpr u32 kMaxTLASInstances       = 2048;   ///< Max instances in scene TLAS.
static constexpr u32 kMaxFramesInFlightAccel = 3;      ///< Triple-buffered instance data.

// ── BLAS Entry ───────────────────────────────────────────────────────────────

/// @brief Identifies a built BLAS for a unique mesh.
struct BLASEntry
{
    u64                          meshKey       = 0;       ///< Unique mesh identifier.
    VkAccelerationStructureKHR   accelStruct   = VK_NULL_HANDLE;
    VkBuffer                     buffer        = VK_NULL_HANDLE;
    VmaAllocation                allocation    = nullptr;
    VkDeviceAddress              deviceAddress = 0;
    u32                          indexOffset   = 0;
    u32                          indexCount    = 0;
    u32                          triangleCount = 0;
    Vec3                         boundsMin     = Vec3::Zero();
    Vec3                         boundsMax     = Vec3::Zero();
    VkBuildAccelerationStructureFlagsKHR buildFlags = 0;
    bool                         hasBounds     = false;
    bool                         valid         = false;
    bool                         isDynamic     = false;   ///< If true, supports refit.
};

// ── TLAS Instance Desc ───────────────────────────────────────────────────────

/// @brief CPU-side instance descriptor for TLAS building.
struct TLASInstanceDesc
{
    u64    blasKey    = 0;             ///< Mesh key to look up the BLAS.
    Mat4x4 transform = Mat4x4::Identity();  ///< World transform.
    u32    customIndex = 0;           ///< instanceCustomIndex — mesh/material ID.
    u8     mask = 0xFF;               ///< Instance mask (0xFF = visible to all rays).
    bool   castsShadow = true;        ///< If false, excluded from shadow TLAS.
    f32    cullingRadiusWs = 0.0f;    ///< Optional world-space radius for distance-culling expansion.
};

// ── VulkanAccelStructure ─────────────────────────────────────────────────────

/// @brief Manages BLAS and TLAS for ray-traced shadow rendering.
///
/// Usage:
///   1. Initialize(device, memory)
///   2. BuildBLAS(meshKey, vertexBuffer, ...) for each unique mesh
///   3. Each frame: BeginFrame() → AddInstance() → BuildTLAS(cmd)
///   4. Bind TLAS in RT shadow compute shader
///   5. Shutdown()
class VulkanAccelStructure
{
public:
    VulkanAccelStructure() = default;
    ~VulkanAccelStructure();

    VulkanAccelStructure(const VulkanAccelStructure&) = delete;
    VulkanAccelStructure& operator=(const VulkanAccelStructure&) = delete;

    /// @brief Initializes the acceleration structure manager.
    /// @param device Vulkan device with RT extensions enabled.
    /// @param memory VMA-backed memory allocator.
    /// @return true on success.
    [[nodiscard]] bool Initialize(VulkanDevice* device, VulkanMemory* memory);

    /// @brief Destroys all acceleration structures and buffers.
    void Shutdown();

    // ── BLAS Management ──────────────────────────────────────────────────

    /// @brief Builds a BLAS for a mesh identified by meshKey.
    /// @param cmd Command buffer for the build commands.
    /// @param meshKey Unique mesh identifier (for cache lookup).
    /// @param vertexBuffer GPU buffer containing vertex positions.
    /// @param vertexStride Bytes per vertex.
    /// @param vertexCount Number of vertices.
    /// @param indexBuffer GPU buffer containing indices.
    /// @param indexCount Number of indices.
    /// @param isDynamic If true, allows acceleration structure update (refit).
    /// @return true on success.
    [[nodiscard]] bool BuildBLAS(
        VkCommandBuffer cmd,
        u64             meshKey,
        VkBuffer        vertexBuffer,
        u32             vertexStride,
        u32             vertexCount,
        VkBuffer        indexBuffer,
        u32             indexOffset,
        u32             indexCount,
        bool            isDynamic = false,
        const Vec3*     boundsMin = nullptr,
        const Vec3*     boundsMax = nullptr);

    /// @brief Returns the BLAS entry for a mesh key, or nullptr if not built.
    [[nodiscard]] const BLASEntry* FindBLAS(u64 meshKey) const;

    /// @brief Destroys a specific BLAS.
    void DestroyBLAS(u64 meshKey);

    // ── TLAS Management (Per-Frame) ──────────────────────────────────────

    /// @brief Resets the per-frame instance list. Call at start of frame.
    void BeginFrame(u32 frameIndex);

    /// @brief Adds an instance to the current frame's TLAS.
    /// @param desc Instance descriptor.
    /// @param cameraPos Camera world position (for distance culling).
    /// @param shadowDistance Max shadow distance from camera; instances beyond are skipped.
    /// @return true if instance was added (false if at capacity).
    [[nodiscard]] bool AddInstance(const TLASInstanceDesc& desc,
                                   const f32* cameraPos = nullptr,
                                   f32 shadowDistance = 0.0f);

    /// @brief Builds the TLAS from all added instances.
    /// @param cmd Command buffer for build commands.
    /// @return true on success (false if no instances or build failed).
    [[nodiscard]] bool BuildTLAS(VkCommandBuffer cmd);

    // ── Accessors ────────────────────────────────────────────────────────

    /// @brief Returns the current frame's TLAS handle for binding in shaders.
    [[nodiscard]] VkAccelerationStructureKHR TLAS() const { return m_tlas[m_currentFrame]; }

    /// @brief Returns the number of BLAS entries currently built.
    [[nodiscard]] u32 BLASCount() const { return m_blasCount; }

    /// @brief Returns the number of instances queued for the current frame.
    [[nodiscard]] u32 InstanceCount() const { return m_instanceCount; }

    /// @brief Returns true if current frame TLAS is valid and ready for ray queries.
    [[nodiscard]] bool IsTLASReady() const { return m_tlasReady[m_currentFrame]; }

    /// @brief Returns total triangles across all BLAS entries.
    [[nodiscard]] u32 TotalBLASTriangles() const;

    /// @brief Returns max triangle count among BLAS entries.
    [[nodiscard]] u32 MaxBLASTriangles() const;

    /// @brief Returns total VRAM used by all acceleration structures (approx).
    [[nodiscard]] u64 TotalMemoryUsageBytes() const;

private:
    /// @brief Creates the scratch buffer for BLAS/TLAS builds.
    bool EnsureScratchBuffer(VkDeviceSize requiredSize);

    /// @brief Gets or loads a Vulkan function pointer for AS operations.
    void LoadFunctionPointers();

    VulkanDevice* m_device = nullptr;
    VulkanMemory* m_memory = nullptr;

    // ── BLAS storage ─────────────────────────────────────────
    BLASEntry m_blasEntries[kMaxBLAS]{};
    u32       m_blasCount = 0;

    // ── TLAS (frame-local, reused by frame slot) ───────────────────────
    VkAccelerationStructureKHR m_tlas[kMaxFramesInFlightAccel]{};
    VkBuffer                   m_tlasBuffer[kMaxFramesInFlightAccel]{};
    VmaAllocation              m_tlasAllocation[kMaxFramesInFlightAccel]{};
    VkDeviceSize               m_tlasBufferCapacity[kMaxFramesInFlightAccel]{}; ///< Allocated size.
    bool                       m_tlasReady[kMaxFramesInFlightAccel]{};

    // ── Instance buffer (triple-buffered) ────────────────────
    VkBuffer      m_instanceBuffers[kMaxFramesInFlightAccel]{};
    VmaAllocation m_instanceAllocations[kMaxFramesInFlightAccel]{};
    void*         m_instanceMappedPtrs[kMaxFramesInFlightAccel]{};

    VkAccelerationStructureInstanceKHR m_instanceStagingData[kMaxTLASInstances]{};
    u32 m_instanceCount = 0;
    u32 m_currentFrame  = 0;

    // ── Scratch buffer (reused across builds) ────────────────
    VkBuffer      m_scratchBuffer     = VK_NULL_HANDLE;
    VmaAllocation m_scratchAllocation = nullptr;
    VkDeviceSize  m_scratchSize       = 0;
    VkDeviceAddress m_scratchAddress  = 0;

    // ── Function pointers (loaded once) ──────────────────────
    PFN_vkCreateAccelerationStructureKHR  m_vkCreateAS  = nullptr;
    PFN_vkDestroyAccelerationStructureKHR m_vkDestroyAS = nullptr;
    PFN_vkCmdBuildAccelerationStructuresKHR m_vkCmdBuildAS = nullptr;
    PFN_vkGetAccelerationStructureBuildSizesKHR m_vkGetASBuildSizes = nullptr;
    PFN_vkGetAccelerationStructureDeviceAddressKHR m_vkGetASDeviceAddress = nullptr;
    PFN_vkGetBufferDeviceAddressKHR m_vkGetBufferDeviceAddress = nullptr;
    bool m_fnPtrsLoaded = false;
    bool m_warnedBlasCapacity = false;
};

} // namespace Genesis::Render
