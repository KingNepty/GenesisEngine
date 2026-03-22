/// @file VulkanAccelStructure.cpp
/// @brief BLAS/TLAS acceleration structure management implementation.

#include "VulkanAccelStructure.h"
#include "VulkanDevice.h"
#include "VulkanMemory.h"

#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Log/Log.h>

#include <vk_mem_alloc.h>

#include <cstring>
#include <algorithm>
#include <limits>

namespace Genesis::Render
{

// ── Lifecycle ────────────────────────────────────────────────────────────────

VulkanAccelStructure::~VulkanAccelStructure()
{
    Shutdown();
}

bool VulkanAccelStructure::Initialize(VulkanDevice* device, VulkanMemory* memory)
{
    GEN_ASSERT(device != nullptr, "Device required for acceleration structures");
    GEN_ASSERT(memory != nullptr, "Memory required for acceleration structures");

    m_device = device;
    m_memory = memory;
    m_warnedBlasCapacity = false;

    LoadFunctionPointers();

    if (!m_fnPtrsLoaded)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "[AccelStruct] Failed to load VK_KHR_acceleration_structure function pointers");
        return false;
    }

    // Create triple-buffered instance buffers (host-visible, persistently mapped)
    const VkDeviceSize instanceBufferSize =
        sizeof(VkAccelerationStructureInstanceKHR) * kMaxTLASInstances;

    for (u32 i = 0; i < kMaxFramesInFlightAccel; ++i)
    {
        VkBufferCreateInfo bufferInfo{};
        bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bufferInfo.size  = instanceBufferSize;
        bufferInfo.usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR
                         | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;

        VmaAllocationCreateInfo allocInfo{};
        allocInfo.usage = VMA_MEMORY_USAGE_CPU_TO_GPU;
        allocInfo.flags = VMA_ALLOCATION_CREATE_MAPPED_BIT;

        VmaAllocationInfo resultInfo{};
        VkResult result = vmaCreateBuffer(
            m_memory->Allocator(), &bufferInfo, &allocInfo,
            &m_instanceBuffers[i], &m_instanceAllocations[i], &resultInfo);

        if (result != VK_SUCCESS)
        {
            GEN_LOG_ERROR(Core::Log::Category::Renderer,
                "[AccelStruct] Failed to create instance buffer %u", i);
            Shutdown();
            return false;
        }

        m_instanceMappedPtrs[i] = resultInfo.pMappedData;
    }

    GEN_LOG_INFO(Core::Log::Category::Renderer,
        "[AccelStruct] Initialized — maxBLAS=%u  maxInstances=%u  frames=%u",
        kMaxBLAS, kMaxTLASInstances, kMaxFramesInFlightAccel);

    return true;
}

void VulkanAccelStructure::Shutdown()
{
    if (m_device == nullptr) { return; }

    VkDevice device = m_device->Device();

    m_device->WaitIdle();

    // Destroy TLAS (all frame slots)
    for (u32 i = 0; i < kMaxFramesInFlightAccel; ++i)
    {
        if (m_tlas[i] != VK_NULL_HANDLE && m_vkDestroyAS != nullptr)
        {
            m_vkDestroyAS(device, m_tlas[i], nullptr);
            m_tlas[i] = VK_NULL_HANDLE;
        }
        if (m_tlasBuffer[i] != VK_NULL_HANDLE)
        {
            vmaDestroyBuffer(m_memory->Allocator(), m_tlasBuffer[i], m_tlasAllocation[i]);
            m_tlasBuffer[i] = VK_NULL_HANDLE;
            m_tlasAllocation[i] = nullptr;
        }
        m_tlasReady[i] = false;
        m_tlasBufferCapacity[i] = 0;
    }

    // Destroy all BLAS
    for (u32 i = 0; i < m_blasCount; ++i)
    {
        auto& entry = m_blasEntries[i];
        if (entry.accelStruct != VK_NULL_HANDLE && m_vkDestroyAS != nullptr)
        {
            m_vkDestroyAS(device, entry.accelStruct, nullptr);
        }
        if (entry.buffer != VK_NULL_HANDLE)
        {
            vmaDestroyBuffer(m_memory->Allocator(), entry.buffer, entry.allocation);
        }
        entry = {};
    }
    m_blasCount = 0;

    // Destroy scratch buffer
    if (m_scratchBuffer != VK_NULL_HANDLE)
    {
        vmaDestroyBuffer(m_memory->Allocator(), m_scratchBuffer, m_scratchAllocation);
        m_scratchBuffer = VK_NULL_HANDLE;
        m_scratchAllocation = nullptr;
        m_scratchSize = 0;
    }

    // Destroy instance buffers
    for (u32 i = 0; i < kMaxFramesInFlightAccel; ++i)
    {
        if (m_instanceBuffers[i] != VK_NULL_HANDLE)
        {
            vmaDestroyBuffer(m_memory->Allocator(), m_instanceBuffers[i],
                             m_instanceAllocations[i]);
            m_instanceBuffers[i]     = VK_NULL_HANDLE;
            m_instanceAllocations[i] = nullptr;
            m_instanceMappedPtrs[i]  = nullptr;
        }
    }

    m_device = nullptr;
    m_memory = nullptr;
    m_warnedBlasCapacity = false;
}

// ── BLAS ─────────────────────────────────────────────────────────────────────

bool VulkanAccelStructure::BuildBLAS(
    VkCommandBuffer cmd,
    u64             meshKey,
    VkBuffer        vertexBuffer,
    u32             vertexStride,
    u32             vertexCount,
    VkBuffer        indexBuffer,
    u32             indexOffset,
    u32             indexCount,
    bool            isDynamic,
    const Vec3*     boundsMin,
    const Vec3*     boundsMax)
{
    GEN_ASSERT(m_device != nullptr, "AccelStructure not initialized");
    GEN_ASSERT(cmd != VK_NULL_HANDLE, "Valid command buffer required");

    if (vertexBuffer == VK_NULL_HANDLE || indexBuffer == VK_NULL_HANDLE)
    {
        return false;
    }

    if (vertexStride < sizeof(f32) * 3u || vertexCount == 0)
    {
        return false;
    }

    // Check if BLAS already exists for this mesh
    for (u32 i = 0; i < m_blasCount; ++i)
    {
        if (m_blasEntries[i].meshKey == meshKey && m_blasEntries[i].valid)
        {
            return true; // Already built
        }
    }

    if (m_blasCount >= kMaxBLAS)
    {
        if (!m_warnedBlasCapacity)
        {
            m_warnedBlasCapacity = true;
            GEN_LOG_WARN(Core::Log::Category::Renderer,
                "[AccelStruct] BLAS limit reached (%u); additional unique meshes will skip RT BLAS",
                kMaxBLAS);
        }
        return false;
    }

    VkDevice device = m_device->Device();
    if (indexCount == 0 || (indexCount % 3u) != 0u)
    {
        return false;
    }

    if (indexOffset > (std::numeric_limits<u32>::max() - indexCount))
    {
        return false;
    }

    const u32 triangleCount = indexCount / 3;

    // ── Get vertex/index buffer device addresses ─────────────────────────

    VkBufferDeviceAddressInfo vertAddrInfo{};
    vertAddrInfo.sType  = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
    vertAddrInfo.buffer = vertexBuffer;
    VkDeviceAddress vertexAddress = m_vkGetBufferDeviceAddress(device, &vertAddrInfo);

    VkBufferDeviceAddressInfo idxAddrInfo{};
    idxAddrInfo.sType  = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
    idxAddrInfo.buffer = indexBuffer;
    VkDeviceAddress indexAddress = m_vkGetBufferDeviceAddress(device, &idxAddrInfo);

    if (vertexAddress == 0 || indexAddress == 0)
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "[AccelStruct] Invalid buffer device address for BLAS build (meshKey=%llu)",
            meshKey);
        return false;
    }

    // ── Geometry descriptor ──────────────────────────────────────────────

    VkAccelerationStructureGeometryKHR geometry{};
    geometry.sType        = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    geometry.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    geometry.flags        = VK_GEOMETRY_OPAQUE_BIT_KHR;  // All geometry opaque for shadow perf

    auto& triangles = geometry.geometry.triangles;
    triangles.sType                    = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    triangles.vertexFormat             = VK_FORMAT_R32G32B32_SFLOAT;
    triangles.vertexData.deviceAddress = vertexAddress;
    triangles.vertexStride             = vertexStride;
    triangles.maxVertex                = vertexCount - 1;
    triangles.indexType                = VK_INDEX_TYPE_UINT32;
    triangles.indexData.deviceAddress  = indexAddress + (static_cast<VkDeviceAddress>(indexOffset) * sizeof(u32));

    // ── Query build sizes ────────────────────────────────────────────────

    VkAccelerationStructureBuildGeometryInfoKHR buildGeomInfo{};
    buildGeomInfo.sType         = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    buildGeomInfo.type          = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    buildGeomInfo.flags         = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    if (isDynamic)
    {
        buildGeomInfo.flags |= VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR;
    }
    buildGeomInfo.geometryCount = 1;
    buildGeomInfo.pGeometries   = &geometry;

    VkAccelerationStructureBuildSizesInfoKHR sizeInfo{};
    sizeInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;

    m_vkGetASBuildSizes(device,
        VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
        &buildGeomInfo, &triangleCount, &sizeInfo);

    // ── Create BLAS buffer ───────────────────────────────────────────────

    VkBufferCreateInfo blasBufferInfo{};
    blasBufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    blasBufferInfo.size  = sizeInfo.accelerationStructureSize;
    blasBufferInfo.usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR
                         | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;

    VmaAllocationCreateInfo blasAllocInfo{};
    blasAllocInfo.usage = VMA_MEMORY_USAGE_GPU_ONLY;

    BLASEntry& entry = m_blasEntries[m_blasCount];
    VkResult result = vmaCreateBuffer(
        m_memory->Allocator(), &blasBufferInfo, &blasAllocInfo,
        &entry.buffer, &entry.allocation, nullptr);

    if (result != VK_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "[AccelStruct] Failed to allocate BLAS buffer (size=%llu)", sizeInfo.accelerationStructureSize);
        return false;
    }

    // ── Create BLAS acceleration structure ────────────────────────────────

    VkAccelerationStructureCreateInfoKHR asCreateInfo{};
    asCreateInfo.sType  = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
    asCreateInfo.buffer = entry.buffer;
    asCreateInfo.size   = sizeInfo.accelerationStructureSize;
    asCreateInfo.type   = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;

    result = m_vkCreateAS(device, &asCreateInfo, nullptr, &entry.accelStruct);
    if (result != VK_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "[AccelStruct] Failed to create BLAS");
        vmaDestroyBuffer(m_memory->Allocator(), entry.buffer, entry.allocation);
        entry = {};
        return false;
    }

    // Get BLAS device address
    VkAccelerationStructureDeviceAddressInfoKHR addrInfo{};
    addrInfo.sType                 = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
    addrInfo.accelerationStructure = entry.accelStruct;
    entry.deviceAddress = m_vkGetASDeviceAddress(device, &addrInfo);

    // ── Ensure scratch buffer is large enough ────────────────────────────

    if (!EnsureScratchBuffer(sizeInfo.buildScratchSize))
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "[AccelStruct] Failed to allocate scratch buffer for BLAS build");
        m_vkDestroyAS(device, entry.accelStruct, nullptr);
        vmaDestroyBuffer(m_memory->Allocator(), entry.buffer, entry.allocation);
        entry = {};
        return false;
    }

    // ── Build BLAS on GPU ────────────────────────────────────────────────

    buildGeomInfo.mode                      = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    buildGeomInfo.dstAccelerationStructure  = entry.accelStruct;
    buildGeomInfo.scratchData.deviceAddress = m_scratchAddress;

    VkAccelerationStructureBuildRangeInfoKHR rangeInfo{};
    rangeInfo.primitiveCount  = triangleCount;
    rangeInfo.primitiveOffset = 0;
    rangeInfo.firstVertex     = 0;
    rangeInfo.transformOffset = 0;

    const VkAccelerationStructureBuildRangeInfoKHR* pRangeInfo = &rangeInfo;

    m_vkCmdBuildAS(cmd, 1, &buildGeomInfo, &pRangeInfo);

    // Barrier: BLAS build writes → future TLAS build reads
    VkMemoryBarrier2 blasBarrier{};
    blasBarrier.sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    blasBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
    blasBarrier.srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    blasBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
    blasBarrier.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR;

    VkDependencyInfo dep{};
    dep.sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.memoryBarrierCount      = 1;
    dep.pMemoryBarriers         = &blasBarrier;
    vkCmdPipelineBarrier2(cmd, &dep);

    // Fill entry metadata
    entry.meshKey      = meshKey;
    entry.indexOffset = indexOffset;
    entry.indexCount = indexCount;
    entry.triangleCount = triangleCount;
    if (boundsMin != nullptr && boundsMax != nullptr)
    {
        entry.boundsMin = *boundsMin;
        entry.boundsMax = *boundsMax;
        entry.hasBounds = true;
    }
    else
    {
        entry.boundsMin = Vec3::Zero();
        entry.boundsMax = Vec3::Zero();
        entry.hasBounds = false;
    }
    entry.buildFlags = buildGeomInfo.flags;
    entry.valid        = true;
    entry.isDynamic    = isDynamic;
    m_blasCount++;

    return true;
}

const BLASEntry* VulkanAccelStructure::FindBLAS(u64 meshKey) const
{
    for (u32 i = 0; i < m_blasCount; ++i)
    {
        if (m_blasEntries[i].meshKey == meshKey && m_blasEntries[i].valid)
        {
            return &m_blasEntries[i];
        }
    }
    return nullptr;
}

void VulkanAccelStructure::DestroyBLAS(u64 meshKey)
{
    for (u32 i = 0; i < m_blasCount; ++i)
    {
        auto& entry = m_blasEntries[i];
        if (entry.meshKey == meshKey && entry.valid)
        {
            if (entry.accelStruct != VK_NULL_HANDLE && m_vkDestroyAS != nullptr)
            {
                m_vkDestroyAS(m_device->Device(), entry.accelStruct, nullptr);
            }
            if (entry.buffer != VK_NULL_HANDLE)
            {
                vmaDestroyBuffer(m_memory->Allocator(), entry.buffer, entry.allocation);
            }
            entry = {};

            // Compact: swap with last
            if (i != m_blasCount - 1)
            {
                m_blasEntries[i] = m_blasEntries[m_blasCount - 1];
                m_blasEntries[m_blasCount - 1] = {};
            }
            m_blasCount--;
            return;
        }
    }
}

// ── TLAS ─────────────────────────────────────────────────────────────────────

void VulkanAccelStructure::BeginFrame(u32 frameIndex)
{
    GEN_ASSERT(frameIndex < kMaxFramesInFlightAccel, "Frame index out of range for accel structure");
    m_currentFrame  = frameIndex;
    m_instanceCount = 0;
}

bool VulkanAccelStructure::AddInstance(const TLASInstanceDesc& desc,
                                       const f32* cameraPos,
                                       f32 shadowDistance)
{
    if (!desc.castsShadow) { return true; } // Skip non-shadow-casters

    if (m_instanceCount >= kMaxTLASInstances)
    {
        return false;
    }

    // ── Distance culling: skip instances beyond shadowDistance, expanded by
    // the submitted world-space radius so large meshes are not pivot-overculled. ──
    if (cameraPos != nullptr && shadowDistance > 0.0f)
    {
        // Use the translation column of the instance transform as the object center.
        const f32* m = desc.transform.Data(); // Column-major 4×4
        const f32 dx = m[12] - cameraPos[0];
        const f32 dy = m[13] - cameraPos[1];
        const f32 dz = m[14] - cameraPos[2];
        const f32 distSq = dx * dx + dy * dy + dz * dz;
        const f32 radius = std::max(desc.cullingRadiusWs, 0.0f);
        // Use 1.5× shadowDistance as cull radius to avoid popping at boundary
        const f32 cullDist = shadowDistance * 1.5f + radius;
        if (distSq > cullDist * cullDist)
        {
            return true; // Too far — skip silently
        }
    }

    const BLASEntry* blas = FindBLAS(desc.blasKey);
    if (blas == nullptr || !blas->valid)
    {
        return false; // BLAS not yet built
    }

    // Convert engine Mat4x4 (column-major) → VkTransformMatrixKHR (3×4 row-major)
    VkAccelerationStructureInstanceKHR& inst = m_instanceStagingData[m_instanceCount];
    std::memset(&inst, 0, sizeof(inst));

    const f32* m = desc.transform.Data();  // Column-major 4×4
    // Row 0
    inst.transform.matrix[0][0] = m[0];  inst.transform.matrix[0][1] = m[4];
    inst.transform.matrix[0][2] = m[8];  inst.transform.matrix[0][3] = m[12];
    // Row 1
    inst.transform.matrix[1][0] = m[1];  inst.transform.matrix[1][1] = m[5];
    inst.transform.matrix[1][2] = m[9];  inst.transform.matrix[1][3] = m[13];
    // Row 2
    inst.transform.matrix[2][0] = m[2];  inst.transform.matrix[2][1] = m[6];
    inst.transform.matrix[2][2] = m[10]; inst.transform.matrix[2][3] = m[14];

    inst.instanceCustomIndex                    = desc.customIndex & 0x00FFFFFF;
    inst.mask                                   = desc.mask;
    inst.instanceShaderBindingTableRecordOffset = 0;
    inst.flags                                  = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
    inst.accelerationStructureReference         = blas->deviceAddress;

    m_instanceCount++;
    return true;
}

bool VulkanAccelStructure::BuildTLAS(VkCommandBuffer cmd)
{
    GEN_ASSERT(m_device != nullptr, "AccelStructure not initialized");

    if (m_instanceCount == 0)
    {
        m_tlasReady[m_currentFrame] = false;
        return false;
    }

  

    VkDevice device = m_device->Device();
    const u32 frame = m_currentFrame;

    // Upload instance data to the current frame's instance buffer
    const VkDeviceSize dataSize =
        sizeof(VkAccelerationStructureInstanceKHR) * m_instanceCount;
    std::memcpy(m_instanceMappedPtrs[m_currentFrame],
                m_instanceStagingData, dataSize);

    // Get instance buffer device address
    VkBufferDeviceAddressInfo instAddrInfo{};
    instAddrInfo.sType  = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
    instAddrInfo.buffer = m_instanceBuffers[m_currentFrame];
    VkDeviceAddress instanceBufferAddress =
        m_vkGetBufferDeviceAddress(device, &instAddrInfo);

    // ── TLAS geometry ────────────────────────────────────────────────────

    VkAccelerationStructureGeometryKHR tlasGeometry{};
    tlasGeometry.sType        = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    tlasGeometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    tlasGeometry.flags        = VK_GEOMETRY_OPAQUE_BIT_KHR;
    tlasGeometry.geometry.instances.sType =
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    tlasGeometry.geometry.instances.arrayOfPointers = VK_FALSE;
    tlasGeometry.geometry.instances.data.deviceAddress = instanceBufferAddress;

    // ── Query build sizes ────────────────────────────────────────────────

    VkAccelerationStructureBuildGeometryInfoKHR buildInfo{};
    buildInfo.sType         = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    buildInfo.type          = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    buildInfo.flags         = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR;
    buildInfo.geometryCount = 1;
    buildInfo.pGeometries   = &tlasGeometry;

    VkAccelerationStructureBuildSizesInfoKHR sizeInfo{};
    sizeInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;

    m_vkGetASBuildSizes(device,
        VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,
        &buildInfo, &m_instanceCount, &sizeInfo);

    // ── Create/resize TLAS buffer if needed ──────────────────────────────

    // Reuse existing TLAS buffer if large enough; only reallocate on growth.
    // This eliminates per-frame VMA allocation churn and driver AS-handle
    // accumulation that degrades ray-query cache performance over time.
    const VkDeviceSize requiredSize = sizeInfo.accelerationStructureSize;

    if (m_tlasBufferCapacity[frame] < requiredSize)
    {
        // Need a larger buffer — destroy old one first
        if (m_tlas[frame] != VK_NULL_HANDLE)
        {
            m_vkDestroyAS(device, m_tlas[frame], nullptr);
            m_tlas[frame] = VK_NULL_HANDLE;
        }
        if (m_tlasBuffer[frame] != VK_NULL_HANDLE)
        {
            vmaDestroyBuffer(m_memory->Allocator(), m_tlasBuffer[frame], m_tlasAllocation[frame]);
            m_tlasBuffer[frame] = VK_NULL_HANDLE;
            m_tlasAllocation[frame] = nullptr;
            m_tlasBufferCapacity[frame] = 0;
        }

        // Allocate with 2× headroom to reduce future reallocations
        const VkDeviceSize allocSize = requiredSize * 2;

        VkBufferCreateInfo tlasBufferInfo{};
        tlasBufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        tlasBufferInfo.size  = allocSize;
        tlasBufferInfo.usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR
                             | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;

        VmaAllocationCreateInfo tlasAllocInfo{};
        tlasAllocInfo.usage = VMA_MEMORY_USAGE_GPU_ONLY;

        VkResult result = vmaCreateBuffer(
            m_memory->Allocator(), &tlasBufferInfo, &tlasAllocInfo,
            &m_tlasBuffer[frame], &m_tlasAllocation[frame], nullptr);

        if (result != VK_SUCCESS)
        {
            GEN_LOG_ERROR(Core::Log::Category::Renderer,
                "[AccelStruct] Failed to allocate TLAS buffer");
            m_tlasReady[frame] = false;
            return false;
        }

        m_tlasBufferCapacity[frame] = allocSize;

        VkAccelerationStructureCreateInfoKHR tlasCreateInfo{};
        tlasCreateInfo.sType  = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
        tlasCreateInfo.buffer = m_tlasBuffer[frame];
        tlasCreateInfo.size   = allocSize;
        tlasCreateInfo.type   = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;

        result = m_vkCreateAS(device, &tlasCreateInfo, nullptr, &m_tlas[frame]);
        if (result != VK_SUCCESS)
        {
            GEN_LOG_ERROR(Core::Log::Category::Renderer,
                "[AccelStruct] Failed to create TLAS");
            m_tlasReady[frame] = false;
            return false;
        }
    }

    // ── Ensure scratch buffer ────────────────────────────────────────────

    if (!EnsureScratchBuffer(sizeInfo.buildScratchSize))
    {
        m_tlasReady[frame] = false;
        return false;
    }

    // ── Build TLAS ───────────────────────────────────────────────────────

    buildInfo.mode                      = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    buildInfo.dstAccelerationStructure  = m_tlas[frame];
    buildInfo.scratchData.deviceAddress = m_scratchAddress;

    VkAccelerationStructureBuildRangeInfoKHR rangeInfo{};
    rangeInfo.primitiveCount  = m_instanceCount;
    rangeInfo.primitiveOffset = 0;
    rangeInfo.firstVertex     = 0;
    rangeInfo.transformOffset = 0;

    const VkAccelerationStructureBuildRangeInfoKHR* pRangeInfo = &rangeInfo;

    m_vkCmdBuildAS(cmd, 1, &buildInfo, &pRangeInfo);

    // Barrier: TLAS build → compute shader read
    VkMemoryBarrier2 tlasBarrier{};
    tlasBarrier.sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    tlasBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
    tlasBarrier.srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    tlasBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    tlasBarrier.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR;

    VkDependencyInfo dep{};
    dep.sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.memoryBarrierCount      = 1;
    dep.pMemoryBarriers         = &tlasBarrier;
    vkCmdPipelineBarrier2(cmd, &dep);

    m_tlasReady[frame] = true;
    return true;
}

u32 VulkanAccelStructure::TotalBLASTriangles() const
{
    u32 totalTriangles = 0;
    for (u32 i = 0; i < m_blasCount; ++i)
    {
        if (m_blasEntries[i].valid)
        {
            totalTriangles += m_blasEntries[i].triangleCount;
        }
    }

    return totalTriangles;
}

u32 VulkanAccelStructure::MaxBLASTriangles() const
{
    u32 maxTriangles = 0;
    for (u32 i = 0; i < m_blasCount; ++i)
    {
        if (m_blasEntries[i].valid)
        {
            maxTriangles = std::max(maxTriangles, m_blasEntries[i].triangleCount);
        }
    }

    return maxTriangles;
}

u64 VulkanAccelStructure::TotalMemoryUsageBytes() const
{
    u64 total = 0;

    // BLAS
    for (u32 i = 0; i < m_blasCount; ++i)
    {
        if (m_blasEntries[i].valid)
        {
            VmaAllocationInfo info{};
            vmaGetAllocationInfo(m_memory->Allocator(), m_blasEntries[i].allocation, &info);
            total += info.size;
        }
    }

    // TLAS
    for (u32 i = 0; i < kMaxFramesInFlightAccel; ++i)
    {
        if (m_tlasAllocation[i] != nullptr)
        {
            VmaAllocationInfo info{};
            vmaGetAllocationInfo(m_memory->Allocator(), m_tlasAllocation[i], &info);
            total += info.size;
        }
    }

    // Scratch
    total += m_scratchSize;

    // Instance buffers
    for (u32 i = 0; i < kMaxFramesInFlightAccel; ++i)
    {
        if (m_instanceAllocations[i] != nullptr)
        {
            total += sizeof(VkAccelerationStructureInstanceKHR) * kMaxTLASInstances;
        }
    }

    return total;
}

// ── Private ──────────────────────────────────────────────────────────────────

bool VulkanAccelStructure::EnsureScratchBuffer(VkDeviceSize requiredSize)
{
    // Align up to device's minimum scratch alignment
    const u32 alignment = std::max(m_memory ? 256u : 256u, 256u);
    requiredSize = (requiredSize + alignment - 1) & ~(static_cast<VkDeviceSize>(alignment) - 1);

    if (m_scratchSize >= requiredSize && m_scratchBuffer != VK_NULL_HANDLE)
    {
        return true; // Existing buffer is large enough
    }

    // Destroy old scratch buffer
    if (m_scratchBuffer != VK_NULL_HANDLE)
    {
        vmaDestroyBuffer(m_memory->Allocator(), m_scratchBuffer, m_scratchAllocation);
        m_scratchBuffer = VK_NULL_HANDLE;
        m_scratchAllocation = nullptr;
    }

    // Allocate new (double the required to reduce future re-allocations)
    VkDeviceSize allocSize = std::max(requiredSize, m_scratchSize * 2);
    allocSize = std::max(allocSize, static_cast<VkDeviceSize>(1024 * 1024)); // Min 1 MB

    VkBufferCreateInfo bufferInfo{};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size  = allocSize;
    bufferInfo.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT
                     | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;

    VmaAllocationCreateInfo allocInfo{};
    allocInfo.usage = VMA_MEMORY_USAGE_GPU_ONLY;

    VkResult result = vmaCreateBuffer(
        m_memory->Allocator(), &bufferInfo, &allocInfo,
        &m_scratchBuffer, &m_scratchAllocation, nullptr);

    if (result != VK_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "[AccelStruct] Failed to allocate scratch buffer (size=%llu)", allocSize);
        return false;
    }

    m_scratchSize = allocSize;

    // Get scratch buffer device address
    VkBufferDeviceAddressInfo addrInfo{};
    addrInfo.sType  = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
    addrInfo.buffer = m_scratchBuffer;
    m_scratchAddress = m_vkGetBufferDeviceAddress(m_device->Device(), &addrInfo);

    return true;
}

void VulkanAccelStructure::LoadFunctionPointers()
{
    if (m_fnPtrsLoaded) { return; }

    VkDevice device = m_device->Device();

    m_vkCreateAS = reinterpret_cast<PFN_vkCreateAccelerationStructureKHR>(
        vkGetDeviceProcAddr(device, "vkCreateAccelerationStructureKHR"));

    m_vkDestroyAS = reinterpret_cast<PFN_vkDestroyAccelerationStructureKHR>(
        vkGetDeviceProcAddr(device, "vkDestroyAccelerationStructureKHR"));

    m_vkCmdBuildAS = reinterpret_cast<PFN_vkCmdBuildAccelerationStructuresKHR>(
        vkGetDeviceProcAddr(device, "vkCmdBuildAccelerationStructuresKHR"));

    m_vkGetASBuildSizes = reinterpret_cast<PFN_vkGetAccelerationStructureBuildSizesKHR>(
        vkGetDeviceProcAddr(device, "vkGetAccelerationStructureBuildSizesKHR"));

    m_vkGetASDeviceAddress = reinterpret_cast<PFN_vkGetAccelerationStructureDeviceAddressKHR>(
        vkGetDeviceProcAddr(device, "vkGetAccelerationStructureDeviceAddressKHR"));

    m_vkGetBufferDeviceAddress = reinterpret_cast<PFN_vkGetBufferDeviceAddressKHR>(
        vkGetDeviceProcAddr(device, "vkGetBufferDeviceAddressKHR"));

    // Vulkan 1.2 promoted buffer device address to core; some drivers only
    // expose the core symbol when using Vulkan 1.2+ features.
    if (m_vkGetBufferDeviceAddress == nullptr)
    {
        m_vkGetBufferDeviceAddress = reinterpret_cast<PFN_vkGetBufferDeviceAddressKHR>(
            vkGetDeviceProcAddr(device, "vkGetBufferDeviceAddress"));
    }

    m_fnPtrsLoaded =
        m_vkCreateAS != nullptr &&
        m_vkDestroyAS != nullptr &&
        m_vkCmdBuildAS != nullptr &&
        m_vkGetASBuildSizes != nullptr &&
        m_vkGetASDeviceAddress != nullptr &&
        m_vkGetBufferDeviceAddress != nullptr;

    if (!m_fnPtrsLoaded)
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "[AccelStruct] Some AS function pointers are null — RT extensions may not be enabled");
    }
}

} // namespace Genesis::Render
