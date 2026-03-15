#pragma once

/// @file VulkanDescriptors.h
/// @brief Descriptor pool management — foundation for the bindless system.
/// @details Provides a managed VkDescriptorPool with configurable pool sizes and
///          optional UPDATE_AFTER_BIND support (required for bindless resources).
///          The bindless system consumes this to allocate its descriptor sets.

#include <Genesis/Core/Types.h>
#include <vulkan/vulkan.h>

namespace Genesis::Render
{

class VulkanDevice;

/// @brief Configuration for a VulkanDescriptorPool.
struct DescriptorPoolConfig
{
    u32  maxSets            = 32;     ///< Maximum number of descriptor sets allocatable.
    u32  maxSampledImages   = 2048;   ///< Combined image/sampler or sampled image slots.
    u32  maxSamplers        = 32;     ///< Standalone sampler slots.
    u32  maxStorageBuffers  = 64;     ///< Storage buffer slots.
    u32  maxUniformBuffers  = 32;     ///< Uniform buffer slots.
    u32  maxAccelerationStructures = 0; ///< Acceleration structure descriptor slots.
    bool updateAfterBind    = false;  ///< Set true for bindless (adds VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT).
};

/// @brief Managed Vulkan descriptor pool.
///
/// Owns a single VkDescriptorPool. Provides set allocation and full-pool reset.
/// Designed to be created once and reused across many allocations. For bindless
/// resources, set `updateAfterBind = true` in the config.
///
/// Usage:
///   VulkanDescriptorPool pool;
///   pool.Initialize(device, config);
///   VkDescriptorSet mySet = pool.AllocateSet(layout);
///   pool.Shutdown();
class VulkanDescriptorPool
{
public:
    VulkanDescriptorPool() = default;
    ~VulkanDescriptorPool();

    VulkanDescriptorPool(const VulkanDescriptorPool&) = delete;
    VulkanDescriptorPool& operator=(const VulkanDescriptorPool&) = delete;

    /// @brief Creates the VkDescriptorPool with the given configuration.
    [[nodiscard]] bool Initialize(VulkanDevice* device, const DescriptorPoolConfig& config);

    /// @brief Destroys the pool and all sets allocated from it.
    void Shutdown();

    /// @brief Allocates a single descriptor set from the pool.
    /// @param layout The layout the set conforms to.
    /// @return VK_NULL_HANDLE on failure.
    [[nodiscard]] VkDescriptorSet AllocateSet(VkDescriptorSetLayout layout) const;

    /// @brief Allocates a single descriptor set with the UPDATE_AFTER_BIND flag.
    /// @details Required when the pool was created with updateAfterBind = true.
    [[nodiscard]] VkDescriptorSet AllocateBindlessSet(VkDescriptorSetLayout layout) const;

    /// @brief Resets the pool — all previously allocated sets become invalid.
    void Reset() const;

    [[nodiscard]] bool        IsInitialized() const { return m_pool != VK_NULL_HANDLE; }
    [[nodiscard]] VkDescriptorPool Pool()     const { return m_pool; }

private:
    VulkanDevice*      m_device = nullptr;
    VkDescriptorPool   m_pool   = VK_NULL_HANDLE;
};

// ── Descriptor Set Layout Helpers ───────────────────────────────────────────

/// @brief A single binding descriptor for layout creation.
struct DescriptorLayoutBinding
{
    u32                     binding;
    VkDescriptorType        type;
    u32                     count;
    VkShaderStageFlags      stageFlags;
    VkDescriptorBindingFlags bindingFlags = 0;   ///< e.g. UPDATE_AFTER_BIND | PARTIALLY_BOUND
};

/// @brief Creates a VkDescriptorSetLayout from an array of bindings.
///
/// If any binding has non-zero bindingFlags, the layout is created with
/// VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT automatically.
///
/// @param device      Vulkan logical device.
/// @param bindings    Pointer to binding array.
/// @param count       Number of bindings.
/// @return VK_NULL_HANDLE on failure.
[[nodiscard]] VkDescriptorSetLayout CreateDescriptorSetLayout(
    VkDevice device,
    const DescriptorLayoutBinding* bindings,
    u32 count);

} // namespace Genesis::Render
