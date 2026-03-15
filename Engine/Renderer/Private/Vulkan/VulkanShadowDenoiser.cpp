/// @file VulkanShadowDenoiser.cpp
/// @brief Temporal + spatial shadow mask denoiser implementation.

#include "VulkanShadowDenoiser.h"
#include "VulkanDevice.h"
#include "VulkanMemory.h"
#include "VulkanShader.h"

#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Log/Log.h>

#include <vk_mem_alloc.h>

#include <cstring>
#include <algorithm>

namespace Genesis::Render
{

// ── Constants ────────────────────────────────────────────────────────────────

static constexpr u32 kWorkgroupSizeX = 8;
static constexpr u32 kWorkgroupSizeY = 8;

// ── Lifecycle ────────────────────────────────────────────────────────────────

VulkanShadowDenoiser::~VulkanShadowDenoiser()
{
    Shutdown();
}

bool VulkanShadowDenoiser::Initialize(
    VulkanDevice*  device,
    VulkanMemory*  memory,
    VulkanShader*  shader,
    u32            width,
    u32            height)
{
    GEN_ASSERT(device != nullptr, "Device required for shadow denoiser");
    GEN_ASSERT(memory != nullptr, "Memory required for shadow denoiser");
    GEN_ASSERT(shader != nullptr, "Shader system required for shadow denoiser");

    m_device       = device;
    m_memory       = memory;
    m_shaderSystem = shader;
    m_width        = width;
    m_height       = height;
    for (u32 i = 0; i < 16; ++i)
    {
        m_reprojection[i] = (i % 5 == 0) ? 1.0f : 0.0f;
    }

    // Create nearest-neighbor sampler for reading textures
    VkSamplerCreateInfo samplerInfo{};
    samplerInfo.sType         = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    samplerInfo.magFilter     = VK_FILTER_NEAREST;
    samplerInfo.minFilter     = VK_FILTER_NEAREST;
    samplerInfo.mipmapMode    = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    samplerInfo.addressModeU  = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeV  = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeW  = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;

    if (vkCreateSampler(device->Device(), &samplerInfo, nullptr, &m_nearestSampler) != VK_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "[Denoiser] Failed to create sampler");
        return false;
    }

    if (!CreateDescriptorResources())
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "[Denoiser] Failed to create descriptor resources");
        Shutdown();
        return false;
    }

    if (!CreateTemporalPipeline())
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "[Denoiser] Failed to create temporal pipeline");
        Shutdown();
        return false;
    }

    if (!CreateSpatialPipeline())
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "[Denoiser] Failed to create spatial pipeline");
        Shutdown();
        return false;
    }

    if (!CreateFilterImages(width, height))
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "[Denoiser] Failed to create filter images");
        Shutdown();
        return false;
    }

    m_isReady = true;
    m_frameCounter = 0;
    m_historyInitialized[0] = false;
    m_historyInitialized[1] = false;

    GEN_LOG_INFO(Core::Log::Category::Renderer,
        "[Denoiser] Initialized — %ux%u, %u spatial passes",
        width, height, m_config.spatialPasses);

    return true;
}

void VulkanShadowDenoiser::Shutdown()
{
    if (m_device == nullptr) { return; }

    VkDevice device = m_device->Device();

    DestroyFilterImages();

    if (m_temporalPipeline != VK_NULL_HANDLE)
    {
        vkDestroyPipeline(device, m_temporalPipeline, nullptr);
        m_temporalPipeline = VK_NULL_HANDLE;
    }
    if (m_temporalLayout != VK_NULL_HANDLE)
    {
        vkDestroyPipelineLayout(device, m_temporalLayout, nullptr);
        m_temporalLayout = VK_NULL_HANDLE;
    }
    if (m_spatialPipeline != VK_NULL_HANDLE)
    {
        vkDestroyPipeline(device, m_spatialPipeline, nullptr);
        m_spatialPipeline = VK_NULL_HANDLE;
    }
    if (m_spatialLayout != VK_NULL_HANDLE)
    {
        vkDestroyPipelineLayout(device, m_spatialLayout, nullptr);
        m_spatialLayout = VK_NULL_HANDLE;
    }

    if (m_descPool != VK_NULL_HANDLE)
    {
        vkDestroyDescriptorPool(device, m_descPool, nullptr);
        m_descPool = VK_NULL_HANDLE;
    }
    if (m_temporalDescLayout != VK_NULL_HANDLE)
    {
        vkDestroyDescriptorSetLayout(device, m_temporalDescLayout, nullptr);
        m_temporalDescLayout = VK_NULL_HANDLE;
    }
    if (m_spatialDescLayout != VK_NULL_HANDLE)
    {
        vkDestroyDescriptorSetLayout(device, m_spatialDescLayout, nullptr);
        m_spatialDescLayout = VK_NULL_HANDLE;
    }

    if (m_nearestSampler != VK_NULL_HANDLE)
    {
        vkDestroySampler(device, m_nearestSampler, nullptr);
        m_nearestSampler = VK_NULL_HANDLE;
    }

    if (m_temporalShader.module != VK_NULL_HANDLE)
    {
        m_shaderSystem->DestroyShader(m_temporalShader);
    }
    if (m_spatialShader.module != VK_NULL_HANDLE)
    {
        m_shaderSystem->DestroyShader(m_spatialShader);
    }

    m_isReady = false;
    m_device  = nullptr;
    m_memory  = nullptr;
}

void VulkanShadowDenoiser::Resize(u32 width, u32 height)
{
    if (width == m_width && height == m_height) { return; }

    m_device->WaitIdle();
    DestroyFilterImages();
    CreateFilterImages(width, height);

    m_width  = width;
    m_height = height;
    m_currentHistory = 0; // Reset history on resize
    m_frameCounter = 0;
    m_historyInitialized[0] = false;
    m_historyInitialized[1] = false;
}

void VulkanShadowDenoiser::SetConfig(const ShadowDenoiserConfig& config)
{
    m_config = config;
    m_config.spatialPasses = std::min(config.spatialPasses, kMaxSpatialPasses);
}

void VulkanShadowDenoiser::SetReprojectionMatrix(const f32* matrix)
{
    if (matrix == nullptr)
    {
        return;
    }

    std::memcpy(m_reprojection, matrix, sizeof(m_reprojection));
}

// ── Dispatch (Public) ────────────────────────────────────────────────────────

void VulkanShadowDenoiser::RecordDenoise(
    VkCommandBuffer cmd,
    VkImageView     noisyMask,
    VkImageView     depthView,
    u32             frameIndex)
{
    GEN_ASSERT(m_isReady, "Denoiser not initialized");

    if (!m_config.enabled) { return; }

    m_frameCounter++;

    // ── Stage 1: Temporal accumulation ───────────────────────────────────
    //
    // Input:  noisy shadow mask (current frame)
    //         history buffer [m_currentHistory] (previous accumulated result)
    //         depth buffer (for disocclusion detection)
    // Output: history buffer [1 - m_currentHistory] (new accumulated result)

    RecordTemporalPass(cmd, noisyMask, depthView, frameIndex);

    // The temporal output is now in m_history[1 - m_currentHistory]
    u32 temporalOutputIdx = 1 - m_currentHistory;
    InsertComputeBarrier(cmd, m_history[temporalOutputIdx].image);

    // ── Stage 2: Spatial filter (à trous wavelet) ────────────────────────
    //
    // Multiple iterations with increasing step size, reading from temporal
    // output into ping-pong spatial buffers, using depth for edge-stopping.

    u32 passes = m_config.spatialPasses;

    if (passes == 0)
    {
        // No spatial filtering — temporal output is the final output.
        // Swap history so the latest is at index [m_currentHistory].
        m_currentHistory = temporalOutputIdx;
        return;
    }

    // First spatial pass reads from temporal output
    VkImageView inputView  = m_history[temporalOutputIdx].view;
    VkImageView outputView = m_spatialPingPong[0].view;
    VkImage     outputImage = m_spatialPingPong[0].image;

    // Transition spatial ping-pong[0] to GENERAL
    VulkanMemory::TransitionImageLayout(
        cmd, m_spatialPingPong[0].image,
        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_NONE,
        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

    RecordSpatialPass(cmd, inputView, outputView, depthView, 1, frameIndex);
    InsertComputeBarrier(cmd, outputImage);

    // Remaining passes: ping-pong between the two spatial buffers
    for (u32 i = 1; i < passes; ++i)
    {
        u32 srcIdx = (i - 1) % 2;
        u32 dstIdx = i % 2;

        inputView  = m_spatialPingPong[srcIdx].view;
        outputView = m_spatialPingPong[dstIdx].view;
        outputImage = m_spatialPingPong[dstIdx].image;

        // Transition destination to GENERAL if needed
        if (i == 1)
        {
            VulkanMemory::TransitionImageLayout(
                cmd, m_spatialPingPong[1].image,
                VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_NONE,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        }

        u32 stepSize = 1u << i; // 2, 4, 8, ...
        RecordSpatialPass(cmd, inputView, outputView, depthView, stepSize, frameIndex);

        if (i < passes - 1)
        {
            InsertComputeBarrier(cmd, outputImage);
        }
    }

    // Final barrier: last spatial output → shader read
    u32 finalIdx = (passes - 1) % 2;
    VkImageMemoryBarrier2 finalBarrier{};
    finalBarrier.sType         = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    finalBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    finalBarrier.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    finalBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    finalBarrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    finalBarrier.oldLayout     = VK_IMAGE_LAYOUT_GENERAL;
    finalBarrier.newLayout     = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    finalBarrier.image         = m_spatialPingPong[finalIdx].image;
    finalBarrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

    VkDependencyInfo dep{};
    dep.sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers    = &finalBarrier;
    vkCmdPipelineBarrier2(cmd, &dep);

    // Swap history buffer for next frame
    m_currentHistory = temporalOutputIdx;
}

VkImage VulkanShadowDenoiser::DenoisedImage() const
{
    // If spatial passes > 0, the denoised result is in the last spatial buffer.
    // Otherwise, it's in the latest history.
    if (m_config.spatialPasses > 0)
    {
        u32 finalIdx = (m_config.spatialPasses - 1) % 2;
        return m_spatialPingPong[finalIdx].image;
    }
    return m_history[m_currentHistory].image;
}

VkImageView VulkanShadowDenoiser::DenoisedView() const
{
    if (m_config.spatialPasses > 0)
    {
        u32 finalIdx = (m_config.spatialPasses - 1) % 2;
        return m_spatialPingPong[finalIdx].view;
    }
    return m_history[m_currentHistory].view;
}

// ── Private: Temporal Pass Recording ─────────────────────────────────────────

void VulkanShadowDenoiser::RecordTemporalPass(
    VkCommandBuffer cmd,
    VkImageView     noisyMask,
    VkImageView     depthView,
    u32             frameIndex)
{
    // Temporal descriptor layout:
    //   binding 0: noisy shadow mask (sampled)
    //   binding 1: history input (sampled) — previous frame's accumulated result
    //   binding 2: history output (storage image) — new accumulated result
    //   binding 3: depth buffer (sampled)

    u32 prevHistory = m_currentHistory;
    u32 nextHistory = 1 - m_currentHistory;
    const bool hadValidHistory = m_historyInitialized[prevHistory];

    if (!m_historyInitialized[prevHistory])
    {
        VulkanMemory::TransitionImageLayout(
            cmd, m_history[prevHistory].image,
            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_NONE,
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        m_historyInitialized[prevHistory] = true;
    }

    if (!m_historyInitialized[nextHistory])
    {
        VulkanMemory::TransitionImageLayout(
            cmd, m_history[nextHistory].image,
            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_NONE,
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        m_historyInitialized[nextHistory] = true;
    }

    // Update temporal descriptor set for this frame
    VkDescriptorImageInfo noisyInfo{};
    noisyInfo.sampler     = m_nearestSampler;
    noisyInfo.imageView   = noisyMask;
    noisyInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

    VkDescriptorImageInfo historyInInfo{};
    historyInInfo.sampler     = m_nearestSampler;
    historyInInfo.imageView   = m_history[prevHistory].view;
    historyInInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

    VkDescriptorImageInfo historyOutInfo{};
    historyOutInfo.imageView   = m_history[nextHistory].view;
    historyOutInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

    VkDescriptorImageInfo depthInfo{};
    depthInfo.sampler     = m_nearestSampler;
    depthInfo.imageView   = depthView;
    depthInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkWriteDescriptorSet writes[4]{};

    writes[0].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[0].dstSet          = m_temporalSets[frameIndex];
    writes[0].dstBinding      = 0;
    writes[0].descriptorCount = 1;
    writes[0].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[0].pImageInfo      = &noisyInfo;

    writes[1].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[1].dstSet          = m_temporalSets[frameIndex];
    writes[1].dstBinding      = 1;
    writes[1].descriptorCount = 1;
    writes[1].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[1].pImageInfo      = &historyInInfo;

    writes[2].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[2].dstSet          = m_temporalSets[frameIndex];
    writes[2].dstBinding      = 2;
    writes[2].descriptorCount = 1;
    writes[2].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    writes[2].pImageInfo      = &historyOutInfo;

    writes[3].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[3].dstSet          = m_temporalSets[frameIndex];
    writes[3].dstBinding      = 3;
    writes[3].descriptorCount = 1;
    writes[3].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[3].pImageInfo      = &depthInfo;

    vkUpdateDescriptorSets(m_device->Device(), 4, writes, 0, nullptr);

    // Push constants
    TemporalPushConstants pc{};
    pc.texelSizeX      = 1.0f / static_cast<f32>(m_width);
    pc.texelSizeY      = 1.0f / static_cast<f32>(m_height);
    pc.width           = m_width;
    pc.height          = m_height;
    pc.temporalAlpha   = m_config.temporalAlpha;
    pc.depthThreshold  = m_config.depthThreshold;
    pc.normalThreshold = m_config.normalThreshold;
    // When history was just reset (resize/recreate), force first-frame behavior
    // in shader to prevent blending against undefined history contents.
    pc.frameIndex      = hadValidHistory ? m_frameCounter : 0u;
    std::memcpy(pc.reprojection, m_reprojection, sizeof(pc.reprojection));

    // Bind and dispatch
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_temporalPipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
        m_temporalLayout, 0, 1, &m_temporalSets[frameIndex], 0, nullptr);
    vkCmdPushConstants(cmd, m_temporalLayout,
        VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(TemporalPushConstants), &pc);

    const u32 groupsX = (m_width  + kWorkgroupSizeX - 1) / kWorkgroupSizeX;
    const u32 groupsY = (m_height + kWorkgroupSizeY - 1) / kWorkgroupSizeY;
    vkCmdDispatch(cmd, groupsX, groupsY, 1);
}

// ── Private: Spatial Pass Recording ──────────────────────────────────────────

void VulkanShadowDenoiser::RecordSpatialPass(
    VkCommandBuffer cmd,
    VkImageView     inputView,
    VkImageView     outputView,
    VkImageView     depthView,
    u32             stepSize,
    u32             frameIndex)
{
    // Spatial descriptor layout:
    //   binding 0: input shadow mask (sampled)
    //   binding 1: output shadow mask (storage image)
    //   binding 2: depth buffer (sampled)

    // Figure out which descriptor set to use based on pass index
    // stepSize = 1,2,4,8,16 maps to passIndex = 0,1,2,3,4
    u32 passIndex = 0;
    u32 s = stepSize;
    while (s > 1) { s >>= 1; passIndex++; }

    u32 setIndex = frameIndex * kMaxSpatialPasses + passIndex;

    VkDescriptorImageInfo inputInfo{};
    inputInfo.sampler     = m_nearestSampler;
    inputInfo.imageView   = inputView;
    inputInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

    VkDescriptorImageInfo outputInfo{};
    outputInfo.imageView   = outputView;
    outputInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;

    VkDescriptorImageInfo depthInfo{};
    depthInfo.sampler     = m_nearestSampler;
    depthInfo.imageView   = depthView;
    depthInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkWriteDescriptorSet writes[3]{};

    writes[0].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[0].dstSet          = m_spatialSets[setIndex];
    writes[0].dstBinding      = 0;
    writes[0].descriptorCount = 1;
    writes[0].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[0].pImageInfo      = &inputInfo;

    writes[1].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[1].dstSet          = m_spatialSets[setIndex];
    writes[1].dstBinding      = 1;
    writes[1].descriptorCount = 1;
    writes[1].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    writes[1].pImageInfo      = &outputInfo;

    writes[2].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[2].dstSet          = m_spatialSets[setIndex];
    writes[2].dstBinding      = 2;
    writes[2].descriptorCount = 1;
    writes[2].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[2].pImageInfo      = &depthInfo;

    vkUpdateDescriptorSets(m_device->Device(), 3, writes, 0, nullptr);

    // Push constants
    SpatialPushConstants pc{};
    pc.texelSizeX    = 1.0f / static_cast<f32>(m_width);
    pc.texelSizeY    = 1.0f / static_cast<f32>(m_height);
    pc.width         = m_width;
    pc.height        = m_height;
    pc.stepSize      = stepSize;
    pc.spatialSigma  = m_config.spatialSigma;
    pc.depthSigma    = m_config.depthSigma;

    // Bind and dispatch
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_spatialPipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
        m_spatialLayout, 0, 1, &m_spatialSets[setIndex], 0, nullptr);
    vkCmdPushConstants(cmd, m_spatialLayout,
        VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(SpatialPushConstants), &pc);

    const u32 groupsX = (m_width  + kWorkgroupSizeX - 1) / kWorkgroupSizeX;
    const u32 groupsY = (m_height + kWorkgroupSizeY - 1) / kWorkgroupSizeY;
    vkCmdDispatch(cmd, groupsX, groupsY, 1);
}

// ── Private: Pipeline Creation ───────────────────────────────────────────────

bool VulkanShadowDenoiser::CreateTemporalPipeline()
{
    m_temporalShader = m_shaderSystem->LoadShader(
        "Shaders/ShadowTemporalAccum.comp.spv", VK_SHADER_STAGE_COMPUTE_BIT);

    if (m_temporalShader.module == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "[Denoiser] Failed to load ShadowTemporalAccum.comp.spv");
        return false;
    }

    VkPushConstantRange pushRange{};
    pushRange.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    pushRange.offset     = 0;
    pushRange.size       = sizeof(TemporalPushConstants);

    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.setLayoutCount         = 1;
    layoutInfo.pSetLayouts            = &m_temporalDescLayout;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges    = &pushRange;

    if (vkCreatePipelineLayout(m_device->Device(), &layoutInfo, nullptr,
                                &m_temporalLayout) != VK_SUCCESS)
    {
        return false;
    }

    VkComputePipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType  = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    pipelineInfo.layout = m_temporalLayout;
    pipelineInfo.stage.sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    pipelineInfo.stage.stage  = VK_SHADER_STAGE_COMPUTE_BIT;
    pipelineInfo.stage.module = m_temporalShader.module;
    pipelineInfo.stage.pName  = "main";

    return vkCreateComputePipelines(m_device->Device(), VK_NULL_HANDLE, 1,
                                     &pipelineInfo, nullptr, &m_temporalPipeline) == VK_SUCCESS;
}

bool VulkanShadowDenoiser::CreateSpatialPipeline()
{
    m_spatialShader = m_shaderSystem->LoadShader(
        "Shaders/ShadowSpatialDenoise.comp.spv", VK_SHADER_STAGE_COMPUTE_BIT);

    if (m_spatialShader.module == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "[Denoiser] Failed to load ShadowSpatialDenoise.comp.spv");
        return false;
    }

    VkPushConstantRange pushRange{};
    pushRange.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    pushRange.offset     = 0;
    pushRange.size       = sizeof(SpatialPushConstants);

    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.setLayoutCount         = 1;
    layoutInfo.pSetLayouts            = &m_spatialDescLayout;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges    = &pushRange;

    if (vkCreatePipelineLayout(m_device->Device(), &layoutInfo, nullptr,
                                &m_spatialLayout) != VK_SUCCESS)
    {
        return false;
    }

    VkComputePipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType  = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    pipelineInfo.layout = m_spatialLayout;
    pipelineInfo.stage.sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    pipelineInfo.stage.stage  = VK_SHADER_STAGE_COMPUTE_BIT;
    pipelineInfo.stage.module = m_spatialShader.module;
    pipelineInfo.stage.pName  = "main";

    return vkCreateComputePipelines(m_device->Device(), VK_NULL_HANDLE, 1,
                                     &pipelineInfo, nullptr, &m_spatialPipeline) == VK_SUCCESS;
}

// ── Private: Descriptor Resources ────────────────────────────────────────────

bool VulkanShadowDenoiser::CreateDescriptorResources()
{
    VkDevice device = m_device->Device();

    // ── Temporal layout: 4 bindings ──────────────────────────────────────
    VkDescriptorSetLayoutBinding temporalBindings[4]{};

    temporalBindings[0].binding         = 0; // Noisy mask (sampled)
    temporalBindings[0].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    temporalBindings[0].descriptorCount = 1;
    temporalBindings[0].stageFlags      = VK_SHADER_STAGE_COMPUTE_BIT;

    temporalBindings[1].binding         = 1; // History input (sampled)
    temporalBindings[1].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    temporalBindings[1].descriptorCount = 1;
    temporalBindings[1].stageFlags      = VK_SHADER_STAGE_COMPUTE_BIT;

    temporalBindings[2].binding         = 2; // History output (storage)
    temporalBindings[2].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    temporalBindings[2].descriptorCount = 1;
    temporalBindings[2].stageFlags      = VK_SHADER_STAGE_COMPUTE_BIT;

    temporalBindings[3].binding         = 3; // Depth (sampled)
    temporalBindings[3].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    temporalBindings[3].descriptorCount = 1;
    temporalBindings[3].stageFlags      = VK_SHADER_STAGE_COMPUTE_BIT;

    VkDescriptorSetLayoutCreateInfo temporalLayoutInfo{};
    temporalLayoutInfo.sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    temporalLayoutInfo.bindingCount = 4;
    temporalLayoutInfo.pBindings    = temporalBindings;

    if (vkCreateDescriptorSetLayout(device, &temporalLayoutInfo, nullptr,
                                     &m_temporalDescLayout) != VK_SUCCESS)
    {
        return false;
    }

    // ── Spatial layout: 3 bindings ───────────────────────────────────────
    VkDescriptorSetLayoutBinding spatialBindings[3]{};

    spatialBindings[0].binding         = 0; // Input mask (sampled)
    spatialBindings[0].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    spatialBindings[0].descriptorCount = 1;
    spatialBindings[0].stageFlags      = VK_SHADER_STAGE_COMPUTE_BIT;

    spatialBindings[1].binding         = 1; // Output mask (storage)
    spatialBindings[1].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    spatialBindings[1].descriptorCount = 1;
    spatialBindings[1].stageFlags      = VK_SHADER_STAGE_COMPUTE_BIT;

    spatialBindings[2].binding         = 2; // Depth (sampled)
    spatialBindings[2].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    spatialBindings[2].descriptorCount = 1;
    spatialBindings[2].stageFlags      = VK_SHADER_STAGE_COMPUTE_BIT;

    VkDescriptorSetLayoutCreateInfo spatialLayoutInfo{};
    spatialLayoutInfo.sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    spatialLayoutInfo.bindingCount = 3;
    spatialLayoutInfo.pBindings    = spatialBindings;

    if (vkCreateDescriptorSetLayout(device, &spatialLayoutInfo, nullptr,
                                     &m_spatialDescLayout) != VK_SUCCESS)
    {
        return false;
    }

    // ── Pool ─────────────────────────────────────────────────────────────
    // Total sets: kMaxFramesInFlight temporal + kMaxFramesInFlight * kMaxSpatialPasses spatial
    u32 totalSets = kMaxFramesInFlight + kMaxFramesInFlight * kMaxSpatialPasses;

    // Temporal: 3 samplers + 1 storage per frame = 3f samplers + f storage
    // Spatial: 2 samplers + 1 storage per pass per frame
    u32 totalSamplers = kMaxFramesInFlight * 3 + kMaxFramesInFlight * kMaxSpatialPasses * 2;
    u32 totalStorage  = kMaxFramesInFlight * 1 + kMaxFramesInFlight * kMaxSpatialPasses * 1;

    VkDescriptorPoolSize poolSizes[] = {
        { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, totalSamplers },
        { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,          totalStorage  },
    };

    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.flags         = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    poolInfo.maxSets       = totalSets;
    poolInfo.poolSizeCount = 2;
    poolInfo.pPoolSizes    = poolSizes;

    if (vkCreateDescriptorPool(device, &poolInfo, nullptr, &m_descPool) != VK_SUCCESS)
    {
        return false;
    }

    // ── Allocate temporal descriptor sets ─────────────────────────────────
    VkDescriptorSetLayout temporalLayouts[kMaxFramesInFlight];
    for (u32 i = 0; i < kMaxFramesInFlight; ++i)
    {
        temporalLayouts[i] = m_temporalDescLayout;
    }

    VkDescriptorSetAllocateInfo temporalAllocInfo{};
    temporalAllocInfo.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    temporalAllocInfo.descriptorPool     = m_descPool;
    temporalAllocInfo.descriptorSetCount = kMaxFramesInFlight;
    temporalAllocInfo.pSetLayouts        = temporalLayouts;

    if (vkAllocateDescriptorSets(device, &temporalAllocInfo, m_temporalSets) != VK_SUCCESS)
    {
        return false;
    }

    // ── Allocate spatial descriptor sets ──────────────────────────────────
    u32 spatialSetCount = kMaxFramesInFlight * kMaxSpatialPasses;
    VkDescriptorSetLayout spatialLayouts[kMaxFramesInFlight * kMaxSpatialPasses];
    for (u32 i = 0; i < spatialSetCount; ++i)
    {
        spatialLayouts[i] = m_spatialDescLayout;
    }

    VkDescriptorSetAllocateInfo spatialAllocInfo{};
    spatialAllocInfo.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    spatialAllocInfo.descriptorPool     = m_descPool;
    spatialAllocInfo.descriptorSetCount = spatialSetCount;
    spatialAllocInfo.pSetLayouts        = spatialLayouts;

    if (vkAllocateDescriptorSets(device, &spatialAllocInfo, m_spatialSets) != VK_SUCCESS)
    {
        return false;
    }

    return true;
}

// ── Private: Filter Image Management ─────────────────────────────────────────

bool VulkanShadowDenoiser::CreateFilterImages(u32 width, u32 height)
{
    auto createFilterImage = [&](FilterImage& fi) -> bool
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
            &fi.image, &fi.allocation, nullptr);

        if (result != VK_SUCCESS)
        {
            return false;
        }

        VkImageViewCreateInfo viewInfo{};
        viewInfo.sType                           = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        viewInfo.image                           = fi.image;
        viewInfo.viewType                        = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format                          = VK_FORMAT_R8_UNORM;
        viewInfo.subresourceRange.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
        viewInfo.subresourceRange.baseMipLevel   = 0;
        viewInfo.subresourceRange.levelCount     = 1;
        viewInfo.subresourceRange.baseArrayLayer = 0;
        viewInfo.subresourceRange.layerCount     = 1;

        if (vkCreateImageView(m_device->Device(), &viewInfo, nullptr, &fi.view) != VK_SUCCESS)
        {
            return false;
        }

        return true;
    };

    // Create 2 history ping-pong buffers
    for (u32 i = 0; i < 2; ++i)
    {
        if (!createFilterImage(m_history[i]))
        {
            GEN_LOG_ERROR(Core::Log::Category::Renderer,
                "[Denoiser] Failed to create history image %u", i);
            return false;
        }
    }

    // Create 2 spatial ping-pong buffers
    for (u32 i = 0; i < 2; ++i)
    {
        if (!createFilterImage(m_spatialPingPong[i]))
        {
            GEN_LOG_ERROR(Core::Log::Category::Renderer,
                "[Denoiser] Failed to create spatial image %u", i);
            return false;
        }
    }

    return true;
}

void VulkanShadowDenoiser::DestroyFilterImages()
{
    if (m_device == nullptr || m_memory == nullptr) { return; }

    VkDevice device = m_device->Device();

    auto destroyFilterImage = [&](FilterImage& fi)
    {
        if (fi.view != VK_NULL_HANDLE)
        {
            vkDestroyImageView(device, fi.view, nullptr);
            fi.view = VK_NULL_HANDLE;
        }
        if (fi.image != VK_NULL_HANDLE)
        {
            vmaDestroyImage(m_memory->Allocator(), fi.image, fi.allocation);
            fi.image      = VK_NULL_HANDLE;
            fi.allocation = nullptr;
        }
    };

    for (u32 i = 0; i < 2; ++i)
    {
        destroyFilterImage(m_history[i]);
        destroyFilterImage(m_spatialPingPong[i]);
    }

    destroyFilterImage(m_sampleCount);
}

// ── Private: Utility ─────────────────────────────────────────────────────────

void VulkanShadowDenoiser::InsertComputeBarrier(VkCommandBuffer cmd, VkImage image)
{
    VkImageMemoryBarrier2 barrier{};
    barrier.sType         = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    barrier.srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    barrier.dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    barrier.oldLayout     = VK_IMAGE_LAYOUT_GENERAL;
    barrier.newLayout     = VK_IMAGE_LAYOUT_GENERAL;
    barrier.image         = image;
    barrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };

    VkDependencyInfo dep{};
    dep.sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers    = &barrier;
    vkCmdPipelineBarrier2(cmd, &dep);
}

} // namespace Genesis::Render
