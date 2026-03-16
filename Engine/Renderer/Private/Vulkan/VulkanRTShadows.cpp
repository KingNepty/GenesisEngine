/// @file VulkanRTShadows.cpp
/// @brief Ray-traced shadow compute pipeline implementation.

#include "VulkanRTShadows.h"
#include "VulkanDevice.h"
#include "VulkanMemory.h"
#include "VulkanShader.h"
#include "VulkanAccelStructure.h"

#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Log/Log.h>

#include <vk_mem_alloc.h>

#include <cstring>
#include <cmath>
#include <algorithm>

namespace Genesis::Render
{

// ── Constants ────────────────────────────────────────────────────────────────

static constexpr u32 kWorkgroupSizeX = 8;
static constexpr u32 kWorkgroupSizeY = 8;

// ── Lifecycle ────────────────────────────────────────────────────────────────

VulkanRTShadows::~VulkanRTShadows()
{
    Shutdown();
}

bool VulkanRTShadows::Initialize(
    VulkanDevice*  device,
    VulkanMemory*  memory,
    VulkanShader*  shader,
    u32            width,
    u32            height,
    VkDescriptorSetLayout bindlessTextureSetLayout,
    VkDescriptorSet       bindlessTextureSet)
{
    GEN_ASSERT(device != nullptr, "Device required for RT shadows");
    GEN_ASSERT(memory != nullptr, "Memory required for RT shadows");
    GEN_ASSERT(shader != nullptr, "Shader system required for RT shadows");

    m_device       = device;
    m_memory       = memory;
    m_shaderSystem = shader;
    m_renderWidth  = width;
    m_renderHeight = height;
    m_bindlessTextureSetLayout = bindlessTextureSetLayout;
    m_bindlessTextureSet = bindlessTextureSet;

    // Apply resolution scale
    m_shadowWidth  = static_cast<u32>(width * m_config.resolutionScale);
    m_shadowHeight = static_cast<u32>(height * m_config.resolutionScale);
    m_shadowWidth  = std::max(m_shadowWidth,  1u);
    m_shadowHeight = std::max(m_shadowHeight, 1u);

    // Create depth sampler for reading the depth buffer
    VkSamplerCreateInfo samplerInfo{};
    samplerInfo.sType         = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    samplerInfo.magFilter     = VK_FILTER_NEAREST;
    samplerInfo.minFilter     = VK_FILTER_NEAREST;
    samplerInfo.mipmapMode    = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    samplerInfo.addressModeU  = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeV  = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeW  = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.maxLod        = 1.0f;

    if (vkCreateSampler(device->Device(), &samplerInfo, nullptr, &m_depthSampler) != VK_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "[RTShadow] Failed to create depth sampler");
        return false;
    }

    if (!CreateDescriptorResources())
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "[RTShadow] Failed to create descriptor resources");
        Shutdown();
        return false;
    }

    if (!CreateDrawMetadataBuffers())
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "[RTShadow] Failed to create draw metadata buffers");
        Shutdown();
        return false;
    }

    if (!CreateComputePipeline())
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "[RTShadow] Failed to create compute pipeline");
        Shutdown();
        return false;
    }

    if (!CreateShadowMaskTextures(m_shadowWidth, m_shadowHeight))
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "[RTShadow] Failed to create shadow mask textures");
        Shutdown();
        return false;
    }

    m_isReady = true;

    GEN_LOG_INFO(Core::Log::Category::Renderer,
        "[RTShadow] Initialized — %ux%u shadow mask (scale=%.1f)",
        m_shadowWidth, m_shadowHeight, m_config.resolutionScale);

    return true;
}

void VulkanRTShadows::Shutdown()
{
    if (m_device == nullptr) { return; }

    VkDevice device = m_device->Device();

    DestroyShadowMaskTextures();

    if (m_pipeline != VK_NULL_HANDLE)
    {
        vkDestroyPipeline(device, m_pipeline, nullptr);
        m_pipeline = VK_NULL_HANDLE;
    }

    if (m_pipelineLayout != VK_NULL_HANDLE)
    {
        vkDestroyPipelineLayout(device, m_pipelineLayout, nullptr);
        m_pipelineLayout = VK_NULL_HANDLE;
    }

    if (m_descPool != VK_NULL_HANDLE)
    {
        vkDestroyDescriptorPool(device, m_descPool, nullptr);
        m_descPool = VK_NULL_HANDLE;
    }

    if (m_descSetLayout != VK_NULL_HANDLE)
    {
        vkDestroyDescriptorSetLayout(device, m_descSetLayout, nullptr);
        m_descSetLayout = VK_NULL_HANDLE;
    }

    if (m_depthSampler != VK_NULL_HANDLE)
    {
        vkDestroySampler(device, m_depthSampler, nullptr);
        m_depthSampler = VK_NULL_HANDLE;
    }

    if (m_computeShaderStorage.module != VK_NULL_HANDLE)
    {
        m_shaderSystem->DestroyShader(m_computeShaderStorage);
    }

    DestroyDrawMetadataBuffers();

    m_isReady = false;
    m_device  = nullptr;
    m_memory  = nullptr;
    m_shadowMaskInitialized = false;
    m_bindlessTextureSetLayout = VK_NULL_HANDLE;
    m_bindlessTextureSet = VK_NULL_HANDLE;
}

void VulkanRTShadows::Resize(u32 width, u32 height)
{
    m_renderWidth  = width;
    m_renderHeight = height;

    u32 newShadowW = static_cast<u32>(width  * m_config.resolutionScale);
    u32 newShadowH = static_cast<u32>(height * m_config.resolutionScale);
    newShadowW = std::max(newShadowW, 1u);
    newShadowH = std::max(newShadowH, 1u);

    if (newShadowW == m_shadowWidth && newShadowH == m_shadowHeight)
    {
        return; // No change
    }

    m_device->WaitIdle();
    DestroyShadowMaskTextures();
    CreateShadowMaskTextures(newShadowW, newShadowH);
    m_shadowMaskInitialized = false;

    m_shadowWidth  = newShadowW;
    m_shadowHeight = newShadowH;
}

// ── Per-Frame Setup ──────────────────────────────────────────────────────────

void VulkanRTShadows::SetLightDirection(const Vec3& direction)
{
    m_lightDirection = direction.NormalizedSafe();
}

void VulkanRTShadows::SetCameraData(const Mat4x4& invViewProj)
{
    m_invViewProj = invViewProj;
}

void VulkanRTShadows::SetConfig(const RTShadowConfig& config)
{
    bool needsResize = (config.resolutionScale != m_config.resolutionScale);
    m_config = config;

    if (needsResize && m_isReady)
    {
        Resize(m_renderWidth, m_renderHeight);
    }
}

void VulkanRTShadows::SetDrawMetadata(u32 frameIndex, const RTShadowDrawMetadata* draws, u32 count)
{
    GEN_ASSERT(frameIndex < kMaxFramesInFlight, "Frame index out of range for RT draw metadata");

    const u32 clampedCount = std::min(count, kMaxRTShadowDrawMetadata);
    m_drawMetadataCount[frameIndex] = clampedCount;

    if (clampedCount == 0 || draws == nullptr)
    {
        return;
    }

    VulkanBuffer& dst = m_drawMetadataBuffers[frameIndex];
    if (dst.mappedData == nullptr)
    {
        return;
    }

    std::memcpy(dst.mappedData, draws, sizeof(RTShadowDrawMetadata) * clampedCount);
}

// ── Dispatch ─────────────────────────────────────────────────────────────────

void VulkanRTShadows::RecordDispatch(
    VkCommandBuffer       cmd,
    VulkanAccelStructure& accelStruct,
    VkImage               depthImage,
    VkImageView           depthView,
    u32                   frameIndex)
{
    GEN_ASSERT(m_isReady, "RT shadow system not initialized");
    static_cast<void>(depthImage);

    m_lastRayQueriesPerFrame = 0;
    m_lastShadowRaysPerFrame = 0;

    if (!accelStruct.IsTLASReady())
    {
        if (!m_shadowMaskInitialized && m_shadowMaskImage != VK_NULL_HANDLE)
        {
            VulkanMemory::TransitionImageLayout(
                cmd,
                m_shadowMaskImage,
                VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_2_NONE,
                VK_ACCESS_2_NONE,
                VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                VK_ACCESS_2_TRANSFER_WRITE_BIT);

            const VkClearColorValue clearColor = { { 255.0f / 255.0f, 0.0f, 0.0f, 0.0f } };
            const VkImageSubresourceRange clearRange = {
                VK_IMAGE_ASPECT_COLOR_BIT,
                0,
                1,
                0,
                1,
            };
            vkCmdClearColorImage(
                cmd,
                m_shadowMaskImage,
                VK_IMAGE_LAYOUT_GENERAL,
                &clearColor,
                1,
                &clearRange);

            VkImageMemoryBarrier2 readyBarrier{};
            readyBarrier.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            readyBarrier.srcStageMask        = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
            readyBarrier.srcAccessMask       = VK_ACCESS_2_TRANSFER_WRITE_BIT;
            readyBarrier.dstStageMask        = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
            readyBarrier.dstAccessMask       = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            readyBarrier.oldLayout           = VK_IMAGE_LAYOUT_GENERAL;
            readyBarrier.newLayout           = VK_IMAGE_LAYOUT_GENERAL;
            readyBarrier.image               = m_shadowMaskImage;
            readyBarrier.subresourceRange    = clearRange;

            VkDependencyInfo readyDep{};
            readyDep.sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            readyDep.imageMemoryBarrierCount = 1;
            readyDep.pImageMemoryBarriers    = &readyBarrier;
            vkCmdPipelineBarrier2(cmd, &readyDep);

            m_shadowMaskInitialized = true;
        }
        return; // No TLAS — skip RT shadows this frame
    }

    m_frameCounter++;

    const u32 totalPixels = m_shadowWidth * m_shadowHeight;
    if (m_config.checkerboard)
    {
        const u32 parityEvenCount = (totalPixels + 1u) / 2u;
        const u32 parityOddCount = totalPixels - parityEvenCount;
        const bool evenParityFrame = ((m_frameCounter & 1u) == 0u);
        m_lastShadowRaysPerFrame = evenParityFrame ? parityEvenCount : parityOddCount;
    }
    else
    {
        m_lastShadowRaysPerFrame = totalPixels;
    }
    m_lastRayQueriesPerFrame = m_lastShadowRaysPerFrame;

    // ── Transition shadow mask to GENERAL for compute write ──────────────

    const VkImageLayout oldLayout =
        m_shadowMaskInitialized ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED;
    const VkPipelineStageFlags2 srcStageMask =
        m_shadowMaskInitialized ? VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT : VK_PIPELINE_STAGE_2_NONE;
    const VkAccessFlags2 srcAccessMask =
        m_shadowMaskInitialized
            ? (VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT)
            : VK_ACCESS_2_NONE;

    VulkanMemory::TransitionImageLayout(
        cmd, m_shadowMaskImage,
        oldLayout,
        VK_IMAGE_LAYOUT_GENERAL,
        srcStageMask,
        srcAccessMask,
        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
        VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

    m_shadowMaskInitialized = true;

    // ── Update descriptors for this frame ────────────────────────────────

    UpdateDescriptors(accelStruct.TLAS(), depthView, frameIndex);

    // ── Push constants ───────────────────────────────────────────────────

    RTShadowPushConstants pc{};
    pc.lightDirX      = m_lightDirection.x;
    pc.lightDirY      = m_lightDirection.y;
    pc.lightDirZ      = m_lightDirection.z;
    pc.shadowBias     = m_config.shadowBias;
    pc.normalBias     = m_config.normalBias;
    pc.maxRayDistance  = m_config.maxRayDistance;
    pc.frameIndex     = m_frameCounter;
    pc.debugMode      = static_cast<u32>(m_config.debugMode);
    pc.texelSizeX     = 1.0f / static_cast<f32>(m_shadowWidth);
    pc.texelSizeY     = 1.0f / static_cast<f32>(m_shadowHeight);
    pc.shadowWidth    = m_shadowWidth;
    pc.shadowHeight   = m_shadowHeight;
    pc.cullingFlags   = m_config.cullingFlags;
    if (m_config.checkerboard)
    {
        pc.cullingFlags |= RTShadowCull_Checkerboard;
    }
    pc.smallObjectScreenRadiusPx = std::max(m_config.smallObjectScreenRadiusPx, 0.0f);
    pc.shadowLodDepthThreshold = std::clamp(m_config.shadowLodDepthThreshold, 0.0f, 1.0f);
    pc.drawMetadataCount = m_drawMetadataCount[frameIndex];

    std::memcpy(pc.invViewProj, m_invViewProj.Data(), sizeof(f32) * 16);

    // ── Bind pipeline + descriptors + push constants ─────────────────────

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pipeline);

    VkDescriptorSet sets[2] = { m_bindlessTextureSet, m_descSets[frameIndex] };
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
        m_pipelineLayout, 0, 2, sets, 0, nullptr);

    vkCmdPushConstants(cmd, m_pipelineLayout,
        VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(RTShadowPushConstants), &pc);

    // ── Dispatch ─────────────────────────────────────────────────────────

    const u32 groupsX = (m_shadowWidth  + kWorkgroupSizeX - 1) / kWorkgroupSizeX;
    const u32 groupsY = (m_shadowHeight + kWorkgroupSizeY - 1) / kWorkgroupSizeY;

    vkCmdDispatch(cmd, groupsX, groupsY, 1);

    // ── Barrier: compute write → fragment read (for denoiser or lighting) ─

    VkImageMemoryBarrier2 barrier{};
    barrier.sType         = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    barrier.srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    barrier.dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    barrier.oldLayout     = VK_IMAGE_LAYOUT_GENERAL;
    barrier.newLayout     = VK_IMAGE_LAYOUT_GENERAL;  // Keep GENERAL for denoiser write
    barrier.image         = m_shadowMaskImage;
    barrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

    VkDependencyInfo dep{};
    dep.sType                    = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.imageMemoryBarrierCount  = 1;
    dep.pImageMemoryBarriers     = &barrier;
    vkCmdPipelineBarrier2(cmd, &dep);
}

VkImage VulkanRTShadows::ShadowMaskImage() const
{
    return m_shadowMaskImage;
}

VkImageView VulkanRTShadows::ShadowMaskView() const
{
    return m_shadowMaskView;
}

// ── Private: Pipeline Creation ───────────────────────────────────────────────

bool VulkanRTShadows::CreateComputePipeline()
{
    // Load RT shadow compute shader
    m_computeShaderStorage = m_shaderSystem->LoadShader(
        "Shaders/RTShadow.comp.spv", VK_SHADER_STAGE_COMPUTE_BIT);

    if (m_computeShaderStorage.module == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "[RTShadow] Failed to load RTShadow.comp.spv");
        return false;
    }
    m_computeShader = &m_computeShaderStorage;

    // Pipeline layout: set 0 bindless textures + set 1 RT resources + push constants
    VkPushConstantRange pushRange{};
    pushRange.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    pushRange.offset     = 0;
    pushRange.size       = sizeof(RTShadowPushConstants);

    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    VkDescriptorSetLayout setLayouts[2] = { m_bindlessTextureSetLayout, m_descSetLayout };
    layoutInfo.setLayoutCount         = 2;
    layoutInfo.pSetLayouts            = setLayouts;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges    = &pushRange;

    if (vkCreatePipelineLayout(m_device->Device(), &layoutInfo, nullptr,
                                &m_pipelineLayout) != VK_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "[RTShadow] Failed to create pipeline layout");
        return false;
    }

    // Compute pipeline
    VkComputePipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType  = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    pipelineInfo.layout = m_pipelineLayout;
    pipelineInfo.stage.sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    pipelineInfo.stage.stage  = VK_SHADER_STAGE_COMPUTE_BIT;
    pipelineInfo.stage.module = m_computeShader->module;
    pipelineInfo.stage.pName  = "main";

    if (vkCreateComputePipelines(m_device->Device(), VK_NULL_HANDLE, 1,
                                  &pipelineInfo, nullptr, &m_pipeline) != VK_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "[RTShadow] Failed to create compute pipeline");
        return false;
    }

    return true;
}

// ── Private: Descriptor Resources ────────────────────────────────────────────

bool VulkanRTShadows::CreateDescriptorResources()
{
    VkDevice device = m_device->Device();

    // Descriptor set layout:
    //   binding 0: acceleration structure (TLAS)
    //   binding 1: storage image (shadow mask output, R8)
    //   binding 2: combined image sampler (depth buffer)
    //   binding 3: storage buffer (draw metadata)
    VkDescriptorSetLayoutBinding bindings[4]{};

    bindings[0].binding         = 0;
    bindings[0].descriptorType  = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
    bindings[0].descriptorCount = 1;
    bindings[0].stageFlags      = VK_SHADER_STAGE_COMPUTE_BIT;

    bindings[1].binding         = 1;
    bindings[1].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    bindings[1].descriptorCount = 1;
    bindings[1].stageFlags      = VK_SHADER_STAGE_COMPUTE_BIT;

    bindings[2].binding         = 2;
    bindings[2].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[2].descriptorCount = 1;
    bindings[2].stageFlags      = VK_SHADER_STAGE_COMPUTE_BIT;

    bindings[3].binding         = 3;
    bindings[3].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    bindings[3].descriptorCount = 1;
    bindings[3].stageFlags      = VK_SHADER_STAGE_COMPUTE_BIT;

    VkDescriptorSetLayoutCreateInfo layoutInfo{};
    layoutInfo.sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layoutInfo.bindingCount = 4;
    layoutInfo.pBindings    = bindings;

    if (vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr,
                                     &m_descSetLayout) != VK_SUCCESS)
    {
        return false;
    }

    // Descriptor pool (3 sets for triple-buffering)
    VkDescriptorPoolSize poolSizes[] = {
        { VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, kMaxFramesInFlight },
        { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,              kMaxFramesInFlight },
        { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,     kMaxFramesInFlight },
        { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,             kMaxFramesInFlight },
    };

    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.flags         = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    poolInfo.maxSets       = kMaxFramesInFlight;
    poolInfo.poolSizeCount = 4;
    poolInfo.pPoolSizes    = poolSizes;

    if (vkCreateDescriptorPool(device, &poolInfo, nullptr, &m_descPool) != VK_SUCCESS)
    {
        return false;
    }

    // Allocate descriptor sets
    VkDescriptorSetLayout layouts[kMaxFramesInFlight];
    for (u32 i = 0; i < kMaxFramesInFlight; ++i)
    {
        layouts[i] = m_descSetLayout;
    }

    VkDescriptorSetAllocateInfo allocInfo{};
    allocInfo.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocInfo.descriptorPool     = m_descPool;
    allocInfo.descriptorSetCount = kMaxFramesInFlight;
    allocInfo.pSetLayouts        = layouts;

    if (vkAllocateDescriptorSets(device, &allocInfo, m_descSets) != VK_SUCCESS)
    {
        return false;
    }

    return true;
}

bool VulkanRTShadows::CreateDrawMetadataBuffers()
{
    const VkDeviceSize bufferSize = sizeof(RTShadowDrawMetadata) * kMaxRTShadowDrawMetadata;
    for (u32 i = 0; i < kMaxFramesInFlight; ++i)
    {
        m_drawMetadataBuffers[i] = m_memory->CreateBuffer(
            bufferSize,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            MemoryLocation::HostCoherent);

        if (m_drawMetadataBuffers[i].buffer == VK_NULL_HANDLE)
        {
            return false;
        }
        m_drawMetadataCount[i] = 0;
    }
    return true;
}

void VulkanRTShadows::DestroyDrawMetadataBuffers()
{
    if (m_memory == nullptr)
    {
        return;
    }

    for (u32 i = 0; i < kMaxFramesInFlight; ++i)
    {
        if (m_drawMetadataBuffers[i].buffer != VK_NULL_HANDLE)
        {
            m_memory->DestroyBuffer(m_drawMetadataBuffers[i]);
        }
        m_drawMetadataCount[i] = 0;
    }
}

// ── Private: Shadow Mask Textures ────────────────────────────────────────────

bool VulkanRTShadows::CreateShadowMaskTextures(u32 width, u32 height)
{
    VkImageCreateInfo imageInfo{};
    imageInfo.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.imageType     = VK_IMAGE_TYPE_2D;
    imageInfo.format        = VK_FORMAT_R8_UNORM;
    imageInfo.extent        = { width, height, 1 };
    imageInfo.mipLevels     = 1;
    imageInfo.arrayLayers   = 1;
    imageInfo.samples       = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling        = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage         = VK_IMAGE_USAGE_STORAGE_BIT
                             | VK_IMAGE_USAGE_SAMPLED_BIT;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VmaAllocationCreateInfo allocInfo{};
    allocInfo.usage = VMA_MEMORY_USAGE_GPU_ONLY;

    VkResult result = vmaCreateImage(
        m_memory->Allocator(), &imageInfo, &allocInfo,
        &m_shadowMaskImage, &m_shadowMaskAllocation, nullptr);

    if (result != VK_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "[RTShadow] Failed to create shadow mask image (%ux%u)", width, height);
        return false;
    }

    VkImageViewCreateInfo viewInfo{};
    viewInfo.sType                           = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewInfo.image                           = m_shadowMaskImage;
    viewInfo.viewType                        = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format                          = VK_FORMAT_R8_UNORM;
    viewInfo.subresourceRange.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
    viewInfo.subresourceRange.baseMipLevel   = 0;
    viewInfo.subresourceRange.levelCount     = 1;
    viewInfo.subresourceRange.baseArrayLayer = 0;
    viewInfo.subresourceRange.layerCount     = 1;

    if (vkCreateImageView(m_device->Device(), &viewInfo, nullptr,
                           &m_shadowMaskView) != VK_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "[RTShadow] Failed to create shadow mask image view");
        DestroyShadowMaskTextures();
        return false;
    }

    m_shadowWidth  = width;
    m_shadowHeight = height;
    return true;
}

void VulkanRTShadows::DestroyShadowMaskTextures()
{
    if (m_device == nullptr) { return; }

    VkDevice device = m_device->Device();

    if (m_shadowMaskView != VK_NULL_HANDLE)
    {
        vkDestroyImageView(device, m_shadowMaskView, nullptr);
        m_shadowMaskView = VK_NULL_HANDLE;
    }

    if (m_shadowMaskImage != VK_NULL_HANDLE)
    {
        vmaDestroyImage(m_memory->Allocator(), m_shadowMaskImage, m_shadowMaskAllocation);
        m_shadowMaskImage     = VK_NULL_HANDLE;
        m_shadowMaskAllocation = nullptr;
    }

    m_shadowMaskInitialized = false;
}

// ── Private: Descriptor Updates ──────────────────────────────────────────────

void VulkanRTShadows::UpdateDescriptors(
    VkAccelerationStructureKHR tlas,
    VkImageView                depthView,
    u32                        frameIndex)
{
    VkDevice device = m_device->Device();

    // Binding 0: TLAS
    VkWriteDescriptorSetAccelerationStructureKHR asWrite{};
    asWrite.sType                      = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
    asWrite.accelerationStructureCount = 1;
    asWrite.pAccelerationStructures    = &tlas;

    VkWriteDescriptorSet writes[4]{};

    writes[0].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[0].pNext           = &asWrite;
    writes[0].dstSet          = m_descSets[frameIndex];
    writes[0].dstBinding      = 0;
    writes[0].descriptorCount = 1;
    writes[0].descriptorType  = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;

    // Binding 1: Shadow mask (storage image)
    VkDescriptorImageInfo shadowMaskInfo{};
    shadowMaskInfo.imageView   = m_shadowMaskView;
    shadowMaskInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

    writes[1].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[1].dstSet          = m_descSets[frameIndex];
    writes[1].dstBinding      = 1;
    writes[1].descriptorCount = 1;
    writes[1].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    writes[1].pImageInfo      = &shadowMaskInfo;

    // Binding 2: Depth buffer (sampled)
    VkDescriptorImageInfo depthInfo{};
    depthInfo.sampler     = m_depthSampler;
    depthInfo.imageView   = depthView;
    depthInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    writes[2].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[2].dstSet          = m_descSets[frameIndex];
    writes[2].dstBinding      = 2;
    writes[2].descriptorCount = 1;
    writes[2].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[2].pImageInfo      = &depthInfo;

    // Binding 3: Per-draw metadata for alpha-tested RT shadow hits.
    VkDescriptorBufferInfo drawMetaInfo{};
    drawMetaInfo.buffer = m_drawMetadataBuffers[frameIndex].buffer;
    drawMetaInfo.offset = 0;
    drawMetaInfo.range = sizeof(RTShadowDrawMetadata) * kMaxRTShadowDrawMetadata;

    writes[3].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[3].dstSet          = m_descSets[frameIndex];
    writes[3].dstBinding      = 3;
    writes[3].descriptorCount = 1;
    writes[3].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    writes[3].pBufferInfo     = &drawMetaInfo;

    vkUpdateDescriptorSets(device, 4, writes, 0, nullptr);
}

} // namespace Genesis::Render
