/// @file VulkanDescriptors.cpp
/// @brief Descriptor pool management — foundation for the bindless system.

#include "VulkanDescriptors.h"
#include "VulkanDevice.h"

#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Log/Log.h>

namespace Genesis::Render
{

// ── VulkanDescriptorPool ────────────────────────────────────────────────────

VulkanDescriptorPool::~VulkanDescriptorPool()
{
    Shutdown();
}

bool VulkanDescriptorPool::Initialize(VulkanDevice* device, const DescriptorPoolConfig& config)
{
    GEN_ASSERT(device != nullptr, "Device must be valid");
    GEN_ASSERT(m_pool == VK_NULL_HANDLE, "Pool already initialized");

    m_device = device;

    VkDescriptorPoolSize sizes[6]{};
    u32 sizeCount = 0;

    auto AddSize = [&](VkDescriptorType type, u32 count)
    {
        if (count > 0)
        {
            sizes[sizeCount].type            = type;
            sizes[sizeCount].descriptorCount = count;
            ++sizeCount;
        }
    };

    AddSize(VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, config.maxSampledImages);
    AddSize(VK_DESCRIPTOR_TYPE_SAMPLER,                config.maxSamplers);
    AddSize(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         config.maxStorageBuffers);
    AddSize(VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,         config.maxUniformBuffers);
    AddSize(VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, config.maxAccelerationStructures);

    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.maxSets       = config.maxSets;
    poolInfo.poolSizeCount = sizeCount;
    poolInfo.pPoolSizes    = sizes;
    poolInfo.flags         = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;

    if (config.updateAfterBind)
    {
        poolInfo.flags |= VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
    }

    VkResult result = vkCreateDescriptorPool(device->Device(), &poolInfo, nullptr, &m_pool);
    if (result != VK_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create descriptor pool (VkResult=%d)", static_cast<i32>(result));
        return false;
    }

    GEN_LOG_INFO(Core::Log::Category::Renderer,
        "Descriptor pool created (maxSets=%u, updateAfterBind=%s)",
        config.maxSets, config.updateAfterBind ? "true" : "false");
    return true;
}

void VulkanDescriptorPool::Shutdown()
{
    if (m_pool != VK_NULL_HANDLE && m_device != nullptr)
    {
        vkDestroyDescriptorPool(m_device->Device(), m_pool, nullptr);
        m_pool = VK_NULL_HANDLE;
        GEN_LOG_INFO(Core::Log::Category::Renderer, "Descriptor pool destroyed");
    }
    m_device = nullptr;
}

VkDescriptorSet VulkanDescriptorPool::AllocateSet(VkDescriptorSetLayout layout) const
{
    GEN_ASSERT(m_pool != VK_NULL_HANDLE, "Pool not initialized");
    GEN_ASSERT(layout != VK_NULL_HANDLE, "Layout must be valid");

    VkDescriptorSetAllocateInfo allocInfo{};
    allocInfo.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocInfo.descriptorPool     = m_pool;
    allocInfo.descriptorSetCount = 1;
    allocInfo.pSetLayouts        = &layout;

    VkDescriptorSet set = VK_NULL_HANDLE;
    VkResult result = vkAllocateDescriptorSets(m_device->Device(), &allocInfo, &set);
    if (result != VK_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to allocate descriptor set (VkResult=%d)", static_cast<i32>(result));
        return VK_NULL_HANDLE;
    }
    return set;
}

VkDescriptorSet VulkanDescriptorPool::AllocateBindlessSet(VkDescriptorSetLayout layout) const
{
    GEN_ASSERT(m_pool != VK_NULL_HANDLE, "Pool not initialized");
    GEN_ASSERT(layout != VK_NULL_HANDLE, "Layout must be valid");

    // Bindless sets (PARTIALLY_BOUND + UPDATE_AFTER_BIND) use a fixed-size array,
    // so no VkDescriptorSetVariableDescriptorCountAllocateInfo is needed here.
    // The pool and layout were created with the required UPDATE_AFTER_BIND_POOL_BIT
    // and CREATE_UPDATE_AFTER_BIND_POOL_BIT flags respectively.
    VkDescriptorSetAllocateInfo allocInfo{};
    allocInfo.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocInfo.descriptorPool     = m_pool;
    allocInfo.descriptorSetCount = 1;
    allocInfo.pSetLayouts        = &layout;

    VkDescriptorSet set = VK_NULL_HANDLE;
    VkResult result = vkAllocateDescriptorSets(m_device->Device(), &allocInfo, &set);
    if (result != VK_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to allocate bindless descriptor set (VkResult=%d)", static_cast<i32>(result));
        return VK_NULL_HANDLE;
    }
    return set;
}

void VulkanDescriptorPool::Reset() const
{
    if (m_pool != VK_NULL_HANDLE && m_device != nullptr)
    {
        vkResetDescriptorPool(m_device->Device(), m_pool, 0);
    }
}

// ── CreateDescriptorSetLayout Helper ────────────────────────────────────────

VkDescriptorSetLayout CreateDescriptorSetLayout(
    VkDevice device,
    const DescriptorLayoutBinding* bindings,
    u32 count)
{
    GEN_ASSERT(device != VK_NULL_HANDLE, "Device must be valid");
    GEN_ASSERT(bindings != nullptr, "Bindings must not be null");
    GEN_ASSERT(count > 0 && count <= 16, "Binding count out of range");

    VkDescriptorSetLayoutBinding     vkBindings[16]{};
    VkDescriptorBindingFlags         bindingFlags[16]{};
    bool                             hasBindingFlags = false;

    for (u32 i = 0; i < count; ++i)
    {
        vkBindings[i].binding            = bindings[i].binding;
        vkBindings[i].descriptorType     = bindings[i].type;
        vkBindings[i].descriptorCount    = bindings[i].count;
        vkBindings[i].stageFlags         = bindings[i].stageFlags;
        vkBindings[i].pImmutableSamplers = nullptr;

        bindingFlags[i] = bindings[i].bindingFlags;
        if (bindings[i].bindingFlags != 0)
        {
            hasBindingFlags = true;
        }
    }

    VkDescriptorSetLayoutBindingFlagsCreateInfo flagsInfo{};
    flagsInfo.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
    flagsInfo.bindingCount  = count;
    flagsInfo.pBindingFlags = bindingFlags;

    VkDescriptorSetLayoutCreateInfo layoutInfo{};
    layoutInfo.sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layoutInfo.bindingCount = count;
    layoutInfo.pBindings    = vkBindings;

    if (hasBindingFlags)
    {
        layoutInfo.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
        layoutInfo.pNext = &flagsInfo;
    }

    VkDescriptorSetLayout layout = VK_NULL_HANDLE;
    VkResult result = vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &layout);
    if (result != VK_SUCCESS)
    {
        return VK_NULL_HANDLE;
    }
    return layout;
}

} // namespace Genesis::Render
