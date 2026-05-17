/// @file VulkanBindless.cpp
/// @brief Bindless descriptor system — texture array, transform SSBO, material SSBO.

#include "VulkanBindless.h"
#include "VulkanDevice.h"

#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Log/Log.h>

#include <cstring> // memcpy

namespace Genesis::Render
{

// ── VulkanBindless Lifecycle ─────────────────────────────────────────────────

VulkanBindless::~VulkanBindless()
{
    Shutdown();
}

bool VulkanBindless::Initialize(VulkanDevice* device, VulkanMemory* memory)
{
    GEN_ASSERT(device != nullptr, "Device must be valid");
    GEN_ASSERT(memory != nullptr, "Memory must be valid");
    GEN_ASSERT(!IsInitialized(), "VulkanBindless already initialized");

    m_device = device;
    m_memory = memory;

    if (!CreateLayouts())        { Shutdown(); return false; }
    if (!CreatePipelineLayout()) { Shutdown(); return false; }
    if (!CreatePools())          { Shutdown(); return false; }
    if (!AllocateSets())         { Shutdown(); return false; }
    if (!CreateSsboBuffers())    { Shutdown(); return false; }
    if (!CreateDefaultSampler()) { Shutdown(); return false; }

    GEN_LOG_INFO(Core::Log::Category::Renderer,
        "Bindless system initialized (maxTextures=%u, maxTransforms=%u, maxMaterials=%u)",
        kMaxBindlessTextures, kMaxTransforms, kMaxMaterials);
    return true;
}

void VulkanBindless::Shutdown()
{
    if (m_device == nullptr) { return; }

    VkDevice dev = m_device->Device();
    m_device->WaitIdle();

    if (m_defaultSampler != VK_NULL_HANDLE)
    {
        vkDestroySampler(dev, m_defaultSampler, nullptr);
        m_defaultSampler = VK_NULL_HANDLE;
    }

    for (u32 i = 0; i < kMaxFramesInFlight; ++i)
    {
        if (m_transformBuffers[i].buffer != VK_NULL_HANDLE)
            m_memory->DestroyBuffer(m_transformBuffers[i]);
        if (m_materialBuffers[i].buffer != VK_NULL_HANDLE)
            m_memory->DestroyBuffer(m_materialBuffers[i]);
        if (m_sceneDataBuffers[i].buffer != VK_NULL_HANDLE)
            m_memory->DestroyBuffer(m_sceneDataBuffers[i]);
        if (m_selectionBuffers[i].buffer != VK_NULL_HANDLE)
            m_memory->DestroyBuffer(m_selectionBuffers[i]);
        if (m_drawParameterBuffers[i].buffer != VK_NULL_HANDLE)
            m_memory->DestroyBuffer(m_drawParameterBuffers[i]);
        if (m_taaDataBuffers[i].buffer != VK_NULL_HANDLE)
            m_memory->DestroyBuffer(m_taaDataBuffers[i]);
        if (m_boneBuffers[i].buffer != VK_NULL_HANDLE)
            m_memory->DestroyBuffer(m_boneBuffers[i]);
    }

    // Pools own the descriptor sets — destroying pools frees all sets.
    m_ssboPool.Shutdown();
    m_bindlessPool.Shutdown();

    if (m_pipelineLayout != VK_NULL_HANDLE)
    {
        vkDestroyPipelineLayout(dev, m_pipelineLayout, nullptr);
        m_pipelineLayout = VK_NULL_HANDLE;
    }

    if (m_set1Layout != VK_NULL_HANDLE)
    {
        vkDestroyDescriptorSetLayout(dev, m_set1Layout, nullptr);
        m_set1Layout = VK_NULL_HANDLE;
    }

    if (m_set0Layout != VK_NULL_HANDLE)
    {
        vkDestroyDescriptorSetLayout(dev, m_set0Layout, nullptr);
        m_set0Layout = VK_NULL_HANDLE;
    }

    m_set0 = VK_NULL_HANDLE;
    for (u32 i = 0; i < kMaxFramesInFlight; ++i)
        m_set1[i] = VK_NULL_HANDLE;

    m_textureCount = 0;
    for (u32& slot : m_textureSlotUsed)
        slot = 0;

    GEN_LOG_INFO(Core::Log::Category::Renderer, "Bindless system shut down");
    m_device = nullptr;
    m_memory = nullptr;
}

// ── Layout Creation ──────────────────────────────────────────────────────────

bool VulkanBindless::CreateLayouts()
{
    VkDevice dev = m_device->Device();

    // ── Set 0: Bindless combined_image_sampler[kMaxBindlessTextures] ─────────
    {
        DescriptorLayoutBinding b0{};
        b0.binding      = 0;
        b0.type         = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        b0.count        = kMaxBindlessTextures;
        b0.stageFlags   = VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;
        b0.bindingFlags = VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT |
                          VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT;

        m_set0Layout = CreateDescriptorSetLayout(dev, &b0, 1);
        if (m_set0Layout == VK_NULL_HANDLE)
        {
            GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create set 0 layout (bindless textures)");
            return false;
        }
    }

    // ── Set 1: Transform SSBO (0) + Material SSBO (1) + SceneData SSBO (2) + TLAS (3) + Selection SSBO (4) + TAA data SSBO (5) + Bones SSBO (6) + Draw parameters SSBO (7) ──
    {
        DescriptorLayoutBinding bindings[8]{};

        bindings[0].binding    = 0;
        bindings[0].type       = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        bindings[0].count      = 1;
        bindings[0].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

        bindings[1].binding    = 1;
        bindings[1].type       = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        bindings[1].count      = 1;
        bindings[1].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

        bindings[2].binding    = 2;
        bindings[2].type       = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        bindings[2].count      = 1;
        bindings[2].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

        bindings[3].binding    = 3;
        bindings[3].type       = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
        bindings[3].count      = 1;
        bindings[3].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        bindings[3].bindingFlags = VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT;

        bindings[4].binding    = 4;
        bindings[4].type       = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        bindings[4].count      = 1;
        bindings[4].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

        bindings[5].binding    = 5;
        bindings[5].type       = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        bindings[5].count      = 1;
        bindings[5].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

        bindings[6].binding    = 6;
        bindings[6].type       = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        bindings[6].count      = 1;
        bindings[6].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;

        bindings[7].binding    = 7;
        bindings[7].type       = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        bindings[7].count      = 1;
        // DrawParameters is read by both vertex (for transform/drawIndex resolution) and
        // fragment (for terrain splat maps, material type, layer blending in LightingPass/Terrain).
        bindings[7].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

        m_set1Layout = CreateDescriptorSetLayout(dev, bindings, 8);
        if (m_set1Layout == VK_NULL_HANDLE)
        {
            GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create set 1 layout (SSBOs)");
            return false;
        }
    }

    GEN_LOG_INFO(Core::Log::Category::Renderer, "Bindless descriptor set layouts created");
    return true;
}

bool VulkanBindless::CreatePipelineLayout()
{
    VkDescriptorSetLayout setLayouts[] = { m_set0Layout, m_set1Layout };

    VkPushConstantRange pushRange{};
    pushRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    pushRange.offset     = 0;
    pushRange.size       = sizeof(BindlessPushConstants);

    VkPipelineLayoutCreateInfo info{};
    info.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    info.setLayoutCount         = 2;
    info.pSetLayouts            = setLayouts;
    info.pushConstantRangeCount = 1;
    info.pPushConstantRanges    = &pushRange;

    VkResult result = vkCreatePipelineLayout(m_device->Device(), &info, nullptr, &m_pipelineLayout);
    if (result != VK_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create bindless pipeline layout (VkResult=%d)", static_cast<i32>(result));
        return false;
    }

    GEN_LOG_INFO(Core::Log::Category::Renderer, "Bindless pipeline layout created");
    return true;
}

bool VulkanBindless::CreatePools()
{
    // Pool for set 0 — UPDATE_AFTER_BIND for the texture array
    {
        DescriptorPoolConfig cfg{};
        cfg.maxSets          = 1;
        cfg.maxSampledImages = kMaxBindlessTextures;
        cfg.updateAfterBind  = true;
        if (!m_bindlessPool.Initialize(m_device, cfg))
        {
            GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create bindless descriptor pool");
            return false;
        }
    }

    // Pool for set 1 — normal SSBOs, one set per frame in flight
    {
        DescriptorPoolConfig cfg{};
        cfg.maxSets           = kMaxFramesInFlight;
        cfg.maxStorageBuffers = kMaxFramesInFlight * 7;  // 7 SSBOs per frame
        cfg.maxAccelerationStructures = kMaxFramesInFlight;
        cfg.updateAfterBind   = true;
        if (!m_ssboPool.Initialize(m_device, cfg))
        {
            GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create SSBO descriptor pool");
            return false;
        }
    }

    return true;
}

bool VulkanBindless::AllocateSets()
{
    // Set 0 — bindless (single global set)
    m_set0 = m_bindlessPool.AllocateBindlessSet(m_set0Layout);
    if (m_set0 == VK_NULL_HANDLE)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to allocate bindless texture descriptor set");
        return false;
    }

    // Set 1 — one per frame in flight
    for (u32 i = 0; i < kMaxFramesInFlight; ++i)
    {
        m_set1[i] = m_ssboPool.AllocateSet(m_set1Layout);
        if (m_set1[i] == VK_NULL_HANDLE)
        {
            GEN_LOG_ERROR(Core::Log::Category::Renderer,
                "Failed to allocate SSBO descriptor set for frame %u", i);
            return false;
        }
    }

    GEN_LOG_INFO(Core::Log::Category::Renderer, "Bindless descriptor sets allocated");
    return true;
}

bool VulkanBindless::CreateSsboBuffers()
{
    constexpr VkDeviceSize kTransformBufferSize = sizeof(GpuTransform)  * kMaxTransforms;
    constexpr VkDeviceSize kMaterialBufferSize  = sizeof(GpuMaterial)   * kMaxMaterials;
    constexpr VkDeviceSize kSceneDataBufferSize = sizeof(GpuSceneData);
    constexpr VkDeviceSize kSelectionBufferSize = sizeof(GpuSelectionMetadata) * kMaxDrawRecords;
    constexpr VkDeviceSize kDrawParameterBufferSize = sizeof(GpuDrawParameters) * kMaxDrawRecords;
    constexpr VkDeviceSize kTaaDataBufferSize   = sizeof(GpuTaaData);
    constexpr VkDeviceSize kBoneBufferSize      = sizeof(Mat4x4) * kMaxBoneMatrices;

    VkDevice dev = m_device->Device();

    for (u32 i = 0; i < kMaxFramesInFlight; ++i)
    {
        m_transformBuffers[i] = m_memory->CreateBuffer(
            kTransformBufferSize,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            MemoryLocation::HostCoherent);

        if (m_transformBuffers[i].buffer == VK_NULL_HANDLE)
        {
            GEN_LOG_ERROR(Core::Log::Category::Renderer,
                "Failed to create transform SSBO for frame %u", i);
            return false;
        }

        m_materialBuffers[i] = m_memory->CreateBuffer(
            kMaterialBufferSize,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            MemoryLocation::HostCoherent);

        if (m_materialBuffers[i].buffer == VK_NULL_HANDLE)
        {
            GEN_LOG_ERROR(Core::Log::Category::Renderer,
                "Failed to create material SSBO for frame %u", i);
            return false;
        }

        m_sceneDataBuffers[i] = m_memory->CreateBuffer(
            kSceneDataBufferSize,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            MemoryLocation::HostCoherent);

        if (m_sceneDataBuffers[i].buffer == VK_NULL_HANDLE)
        {
            GEN_LOG_ERROR(Core::Log::Category::Renderer,
                "Failed to create scene data SSBO for frame %u", i);
            return false;
        }

        m_selectionBuffers[i] = m_memory->CreateBuffer(
            kSelectionBufferSize,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            MemoryLocation::HostCoherent);

        if (m_selectionBuffers[i].buffer == VK_NULL_HANDLE)
        {
            GEN_LOG_ERROR(Core::Log::Category::Renderer,
                "Failed to create selection metadata SSBO for frame %u", i);
            return false;
        }

        m_drawParameterBuffers[i] = m_memory->CreateBuffer(
            kDrawParameterBufferSize,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            MemoryLocation::HostCoherent);

        if (m_drawParameterBuffers[i].buffer == VK_NULL_HANDLE)
        {
            GEN_LOG_ERROR(Core::Log::Category::Renderer,
                "Failed to create draw-parameter SSBO for frame %u", i);
            return false;
        }

        m_taaDataBuffers[i] = m_memory->CreateBuffer(
            kTaaDataBufferSize,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            MemoryLocation::HostCoherent);

        if (m_taaDataBuffers[i].buffer == VK_NULL_HANDLE)
        {
            GEN_LOG_ERROR(Core::Log::Category::Renderer,
                "Failed to create TAA data SSBO for frame %u", i);
            return false;
        }

        m_boneBuffers[i] = m_memory->CreateBuffer(
            kBoneBufferSize,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
            MemoryLocation::HostCoherent);

        if (m_boneBuffers[i].buffer == VK_NULL_HANDLE)
        {
            GEN_LOG_ERROR(Core::Log::Category::Renderer,
                "Failed to create bone data SSBO for frame %u", i);
            return false;
        }

        VkDescriptorBufferInfo transformInfo{};
        transformInfo.buffer = m_transformBuffers[i].buffer;
        transformInfo.offset = 0;
        transformInfo.range  = kTransformBufferSize;

        VkDescriptorBufferInfo materialInfo{};
        materialInfo.buffer = m_materialBuffers[i].buffer;
        materialInfo.offset = 0;
        materialInfo.range  = kMaterialBufferSize;

        VkDescriptorBufferInfo sceneDataInfo{};
        sceneDataInfo.buffer = m_sceneDataBuffers[i].buffer;
        sceneDataInfo.offset = 0;
        sceneDataInfo.range  = kSceneDataBufferSize;

        VkDescriptorBufferInfo selectionInfo{};
        selectionInfo.buffer = m_selectionBuffers[i].buffer;
        selectionInfo.offset = 0;
        selectionInfo.range  = kSelectionBufferSize;

        VkDescriptorBufferInfo drawParameterInfo{};
        drawParameterInfo.buffer = m_drawParameterBuffers[i].buffer;
        drawParameterInfo.offset = 0;
        drawParameterInfo.range  = kDrawParameterBufferSize;

        VkDescriptorBufferInfo taaDataInfo{};
        taaDataInfo.buffer = m_taaDataBuffers[i].buffer;
        taaDataInfo.offset = 0;
        taaDataInfo.range  = kTaaDataBufferSize;

        VkDescriptorBufferInfo boneDataInfo{};
        boneDataInfo.buffer = m_boneBuffers[i].buffer;
        boneDataInfo.offset = 0;
        boneDataInfo.range  = kBoneBufferSize;

        VkWriteDescriptorSet writes[7]{};

        writes[0].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[0].dstSet          = m_set1[i];
        writes[0].dstBinding      = 0;
        writes[0].descriptorCount = 1;
        writes[0].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[0].pBufferInfo     = &transformInfo;

        writes[1].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[1].dstSet          = m_set1[i];
        writes[1].dstBinding      = 1;
        writes[1].descriptorCount = 1;
        writes[1].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[1].pBufferInfo     = &materialInfo;

        writes[2].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[2].dstSet          = m_set1[i];
        writes[2].dstBinding      = 2;
        writes[2].descriptorCount = 1;
        writes[2].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[2].pBufferInfo     = &sceneDataInfo;

        writes[3].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[3].dstSet          = m_set1[i];
        writes[3].dstBinding      = 4;
        writes[3].descriptorCount = 1;
        writes[3].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[3].pBufferInfo     = &selectionInfo;

        writes[4].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[4].dstSet          = m_set1[i];
        writes[4].dstBinding      = 5;
        writes[4].descriptorCount = 1;
        writes[4].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[4].pBufferInfo     = &taaDataInfo;

        writes[5].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[5].dstSet          = m_set1[i];
        writes[5].dstBinding      = 6;
        writes[5].descriptorCount = 1;
        writes[5].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[5].pBufferInfo     = &boneDataInfo;

        writes[6].sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[6].dstSet          = m_set1[i];
        writes[6].dstBinding      = 7;
        writes[6].descriptorCount = 1;
        writes[6].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[6].pBufferInfo     = &drawParameterInfo;

        vkUpdateDescriptorSets(dev, 7, writes, 0, nullptr);
    }

    GEN_LOG_INFO(Core::Log::Category::Renderer,
        "SSBO buffers created (transforms=%u B, materials=%u B, sceneData=%u B, selection=%u B, drawParameters=%u B, taaData=%u B, bones=%u B per frame)",
        static_cast<u32>(kTransformBufferSize),
        static_cast<u32>(kMaterialBufferSize),
        static_cast<u32>(kSceneDataBufferSize),
        static_cast<u32>(kSelectionBufferSize),
        static_cast<u32>(kDrawParameterBufferSize),
        static_cast<u32>(kTaaDataBufferSize),
        static_cast<u32>(kBoneBufferSize));
    return true;
}

bool VulkanBindless::CreateDefaultSampler()
{
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(m_device->PhysicalDevice(), &props);

    VkSamplerCreateInfo samplerInfo{};
    samplerInfo.sType            = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    samplerInfo.magFilter        = VK_FILTER_LINEAR;
    samplerInfo.minFilter        = VK_FILTER_LINEAR;
    samplerInfo.addressModeU     = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    samplerInfo.addressModeV     = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    samplerInfo.addressModeW     = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    samplerInfo.anisotropyEnable = VK_TRUE;
    samplerInfo.maxAnisotropy    = props.limits.maxSamplerAnisotropy;
    samplerInfo.borderColor      = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
    samplerInfo.unnormalizedCoordinates = VK_FALSE;
    samplerInfo.compareEnable    = VK_FALSE;
    samplerInfo.compareOp        = VK_COMPARE_OP_ALWAYS;
    samplerInfo.mipmapMode       = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    samplerInfo.mipLodBias       = 0.0f;
    samplerInfo.minLod           = 0.0f;
    samplerInfo.maxLod           = VK_LOD_CLAMP_NONE;

    VkResult result = vkCreateSampler(m_device->Device(), &samplerInfo, nullptr, &m_defaultSampler);
    if (result != VK_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create default bindless sampler (VkResult=%d)", static_cast<i32>(result));
        return false;
    }

    GEN_LOG_INFO(Core::Log::Category::Renderer, "Default bindless sampler created");
    return true;
}

// ── Texture Registration ─────────────────────────────────────────────────────

void VulkanBindless::WriteTextureSlot(
    u32 index,
    VkImageView imageView,
    VkSampler sampler,
    VkImageLayout layout) const
{
    GEN_ASSERT(IsInitialized(), "VulkanBindless not initialized");
    GEN_ASSERT(index < kMaxBindlessTextures, "Texture index out of range");
    GEN_ASSERT(imageView != VK_NULL_HANDLE, "ImageView must be valid");

    VkSampler usedSampler = (sampler != VK_NULL_HANDLE) ? sampler : m_defaultSampler;

    VkDescriptorImageInfo imageInfo{};
    imageInfo.sampler     = usedSampler;
    imageInfo.imageView   = imageView;
    imageInfo.imageLayout = layout;

    VkWriteDescriptorSet write{};
    write.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet          = m_set0;
    write.dstBinding      = 0;
    write.dstArrayElement = index;
    write.descriptorCount = 1;
    write.descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo      = &imageInfo;

    vkUpdateDescriptorSets(m_device->Device(), 1, &write, 0, nullptr);
}

bool VulkanBindless::TryGetTextureBinding(
    u32 index,
    VkImageView& outImageView,
    VkSampler& outSampler,
    VkImageLayout& outLayout) const
{
    if (!IsInitialized() || index >= kMaxBindlessTextures)
    {
        return false;
    }

    const u32 word = index / 32u;
    const u32 bit = index % 32u;
    if ((m_textureSlotUsed[word] & (1u << bit)) == 0)
    {
        return false;
    }

    const VkImageView imageView = m_textureViews[index];
    const VkSampler sampler = m_textureSamplers[index];
    if (imageView == VK_NULL_HANDLE || sampler == VK_NULL_HANDLE)
    {
        return false;
    }

    outImageView = imageView;
    outSampler = sampler;
    outLayout = m_textureLayouts[index];
    return true;
}

u32 VulkanBindless::RegisterTexture(VkImageView imageView, VkSampler sampler, VkImageLayout layout)
{
    GEN_ASSERT(IsInitialized(), "VulkanBindless not initialized");
    GEN_ASSERT(imageView != VK_NULL_HANDLE, "ImageView must be valid");

    // Find a free slot via bitmask
    u32 slotIndex = kInvalidIndex;
    for (u32 word = 0; word < (kMaxBindlessTextures / 32); ++word)
    {
        u32 mask = m_textureSlotUsed[word];
        if (mask == 0xFFFFFFFFu) { continue; } // All bits used

        // Find first zero bit
        u32 bit = 0;
        while ((mask >> bit) & 1u) { ++bit; }
        slotIndex = word * 32 + bit;
        m_textureSlotUsed[word] |= (1u << bit);
        break;
    }

    if (slotIndex == kInvalidIndex)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Bindless texture slots exhausted (max=%u)", kMaxBindlessTextures);
        return kInvalidIndex;
    }

    ++m_textureCount;
    m_textureViews[slotIndex] = imageView;
    m_textureSamplers[slotIndex] = (sampler != VK_NULL_HANDLE) ? sampler : m_defaultSampler;
    m_textureLayouts[slotIndex] = layout;

    WriteTextureSlot(slotIndex, imageView, sampler, layout);

    GEN_LOG_INFO(Core::Log::Category::Renderer,
        "Texture registered at bindless slot %u", slotIndex);
    return slotIndex;
}

void VulkanBindless::UpdateTexture(u32 index, VkImageView imageView, VkSampler sampler, VkImageLayout layout)
{
    GEN_ASSERT(IsInitialized(), "VulkanBindless not initialized");
    GEN_ASSERT(index < kMaxBindlessTextures, "Texture index out of range");

    const u32 word = index / 32;
    const u32 bit = index % 32;
    GEN_ASSERT((m_textureSlotUsed[word] & (1u << bit)) != 0, "Texture slot is not allocated");

    m_textureViews[index] = imageView;
    m_textureSamplers[index] = (sampler != VK_NULL_HANDLE) ? sampler : m_defaultSampler;
    m_textureLayouts[index] = layout;
    WriteTextureSlot(index, imageView, sampler, layout);
}

void VulkanBindless::UnregisterTexture(u32 index)
{
    GEN_ASSERT(IsInitialized(), "VulkanBindless not initialized");
    GEN_ASSERT(index < kMaxBindlessTextures, "Texture index out of range");

    u32 word = index / 32;
    u32 bit  = index % 32;

    if ((m_textureSlotUsed[word] & (1u << bit)) == 0)
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "Attempted to unregister a texture slot that is not in use: %u", index);
        return;
    }

    m_textureSlotUsed[word] &= ~(1u << bit);
    m_textureViews[index] = VK_NULL_HANDLE;
    m_textureSamplers[index] = VK_NULL_HANDLE;
    m_textureLayouts[index] = VK_IMAGE_LAYOUT_UNDEFINED;
    if (m_textureCount > 0) { --m_textureCount; }
}

// ── SSBO Updates ─────────────────────────────────────────────────────────────

void VulkanBindless::UpdateTransforms(u32 frameIndex, const GpuTransform* transforms, u32 count)
{
    GEN_ASSERT(IsInitialized(), "VulkanBindless not initialized");
    GEN_ASSERT(frameIndex < kMaxFramesInFlight, "Frame index out of range");
    GEN_ASSERT(count <= kMaxTransforms, "Transform count exceeds maximum");

    auto& buf = m_transformBuffers[frameIndex];
    GEN_ASSERT(buf.mappedData != nullptr, "Transform buffer not persistently mapped");

    std::memcpy(buf.mappedData, transforms, sizeof(GpuTransform) * count);
}

void VulkanBindless::UpdateTransformsRange(
    u32 frameIndex,
    u32 firstIndex,
    const GpuTransform* transforms,
    u32 count)
{
    GEN_ASSERT(IsInitialized(), "VulkanBindless not initialized");
    GEN_ASSERT(frameIndex < kMaxFramesInFlight, "Frame index out of range");
    GEN_ASSERT((firstIndex + count) <= kMaxTransforms, "Transform range exceeds maximum");

    auto& buf = m_transformBuffers[frameIndex];
    GEN_ASSERT(buf.mappedData != nullptr, "Transform buffer not persistently mapped");

    std::memcpy(
        static_cast<u8*>(buf.mappedData) + (sizeof(GpuTransform) * firstIndex),
        transforms,
        sizeof(GpuTransform) * count);
}

void VulkanBindless::UpdateMaterials(u32 frameIndex, const GpuMaterial* materials, u32 count)
{
    GEN_ASSERT(IsInitialized(), "VulkanBindless not initialized");
    GEN_ASSERT(frameIndex < kMaxFramesInFlight, "Frame index out of range");
    GEN_ASSERT(count <= kMaxMaterials, "Material count exceeds maximum");

    auto& buf = m_materialBuffers[frameIndex];
    GEN_ASSERT(buf.mappedData != nullptr, "Material buffer not persistently mapped");

    std::memcpy(buf.mappedData, materials, sizeof(GpuMaterial) * count);
}

void VulkanBindless::UpdateMaterialsRange(
    u32 frameIndex,
    u32 firstIndex,
    const GpuMaterial* materials,
    u32 count)
{
    GEN_ASSERT(IsInitialized(), "VulkanBindless not initialized");
    GEN_ASSERT(frameIndex < kMaxFramesInFlight, "Frame index out of range");
    GEN_ASSERT((firstIndex + count) <= kMaxMaterials, "Material range exceeds maximum");

    auto& buf = m_materialBuffers[frameIndex];
    GEN_ASSERT(buf.mappedData != nullptr, "Material buffer not persistently mapped");

    std::memcpy(
        static_cast<u8*>(buf.mappedData) + (sizeof(GpuMaterial) * firstIndex),
        materials,
        sizeof(GpuMaterial) * count);
}

void VulkanBindless::UpdateSceneData(u32 frameIndex, const GpuSceneData& sceneData)
{
    GEN_ASSERT(IsInitialized(), "VulkanBindless not initialized");
    GEN_ASSERT(frameIndex < kMaxFramesInFlight, "Frame index out of range");

    auto& buf = m_sceneDataBuffers[frameIndex];
    GEN_ASSERT(buf.mappedData != nullptr, "Scene data buffer not persistently mapped");

    std::memcpy(buf.mappedData, &sceneData, sizeof(GpuSceneData));
}

void VulkanBindless::UpdateSelectionMetadata(
    u32 frameIndex,
    const GpuSelectionMetadata* metadata,
    u32 count)
{
    GEN_ASSERT(IsInitialized(), "VulkanBindless not initialized");
    GEN_ASSERT(frameIndex < kMaxFramesInFlight, "Frame index out of range");
    GEN_ASSERT(count <= kMaxDrawRecords, "Selection metadata count exceeds maximum");

    auto& buf = m_selectionBuffers[frameIndex];
    GEN_ASSERT(buf.mappedData != nullptr, "Selection metadata buffer not persistently mapped");

    std::memcpy(buf.mappedData, metadata, sizeof(GpuSelectionMetadata) * count);
}

void VulkanBindless::UpdateDrawParameters(
    u32 frameIndex,
    const GpuDrawParameters* drawParameters,
    u32 count)
{
    GEN_ASSERT(IsInitialized(), "VulkanBindless not initialized");
    GEN_ASSERT(frameIndex < kMaxFramesInFlight, "Frame index out of range");
    GEN_ASSERT(count <= kMaxDrawRecords, "Draw-parameter count exceeds maximum");

    auto& buf = m_drawParameterBuffers[frameIndex];
    GEN_ASSERT(buf.mappedData != nullptr, "Draw-parameter buffer not persistently mapped");

    std::memcpy(buf.mappedData, drawParameters, sizeof(GpuDrawParameters) * count);
}

void VulkanBindless::UpdateDrawParametersRange(
    u32 frameIndex,
    u32 firstIndex,
    const GpuDrawParameters* drawParameters,
    u32 count)
{
    GEN_ASSERT(IsInitialized(), "VulkanBindless not initialized");
    GEN_ASSERT(frameIndex < kMaxFramesInFlight, "Frame index out of range");
    GEN_ASSERT((firstIndex + count) <= kMaxDrawRecords, "Draw-parameter range exceeds maximum");

    auto& buf = m_drawParameterBuffers[frameIndex];
    GEN_ASSERT(buf.mappedData != nullptr, "Draw-parameter buffer not persistently mapped");

    std::memcpy(
        static_cast<u8*>(buf.mappedData) + (sizeof(GpuDrawParameters) * firstIndex),
        drawParameters,
        sizeof(GpuDrawParameters) * count);
}

void VulkanBindless::UpdateTaaData(u32 frameIndex, const GpuTaaData& taaData)
{
    GEN_ASSERT(IsInitialized(), "VulkanBindless not initialized");
    GEN_ASSERT(frameIndex < kMaxFramesInFlight, "Frame index out of range");

    auto& buf = m_taaDataBuffers[frameIndex];
    GEN_ASSERT(buf.mappedData != nullptr, "TAA data buffer not persistently mapped");

    std::memcpy(buf.mappedData, &taaData, sizeof(GpuTaaData));
}

void VulkanBindless::UpdateBoneMatrices(u32 frameIndex, const Mat4x4* boneMatrices, u32 count)
{
    GEN_ASSERT(IsInitialized(), "VulkanBindless not initialized");
    GEN_ASSERT(frameIndex < kMaxFramesInFlight, "Frame index out of range");
    GEN_ASSERT(count <= kMaxBoneMatrices, "Bone matrix count exceeds maximum");

    auto& buf = m_boneBuffers[frameIndex];
    GEN_ASSERT(buf.mappedData != nullptr, "Bone matrix buffer not persistently mapped");

    if (count == 0 || boneMatrices == nullptr)
    {
        return;
    }

    std::memcpy(buf.mappedData, boneMatrices, sizeof(Mat4x4) * count);
}

void VulkanBindless::UpdateRTAccelerationStructure(
    u32 frameIndex,
    VkAccelerationStructureKHR tlas)
{
    GEN_ASSERT(IsInitialized(), "VulkanBindless not initialized");
    GEN_ASSERT(frameIndex < kMaxFramesInFlight, "Frame index out of range");
    if (tlas == VK_NULL_HANDLE)
    {
        return;
    }

    VkWriteDescriptorSetAccelerationStructureKHR asInfo{};
    asInfo.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
    asInfo.accelerationStructureCount = 1;
    asInfo.pAccelerationStructures = &tlas;

    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.pNext = &asInfo;
    write.dstSet = m_set1[frameIndex];
    write.dstBinding = 3;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;

    vkUpdateDescriptorSets(m_device->Device(), 1, &write, 0, nullptr);
}

// ── Frame Binding ─────────────────────────────────────────────────────────────

void VulkanBindless::Bind(VkCommandBuffer cmd, u32 frameIndex) const
{
    GEN_ASSERT(IsInitialized(), "VulkanBindless not initialized");
    GEN_ASSERT(frameIndex < kMaxFramesInFlight, "Frame index out of range");

    VkDescriptorSet sets[] = { m_set0, m_set1[frameIndex] };
    vkCmdBindDescriptorSets(
        cmd,
        VK_PIPELINE_BIND_POINT_GRAPHICS,
        m_pipelineLayout,
        0,       // first set
        2,       // set count
        sets,
        0, nullptr);   // no dynamic offsets
}

VkDescriptorSet VulkanBindless::Set1(u32 frameIndex) const
{
    GEN_ASSERT(frameIndex < kMaxFramesInFlight, "Frame index out of range");
    return m_set1[frameIndex];
}

} // namespace Genesis::Render
