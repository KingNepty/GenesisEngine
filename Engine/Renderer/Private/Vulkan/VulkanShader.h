#pragma once

/// @file VulkanShader.h
/// @brief SPIR-V shader loading and SPIRV-Reflect integration.
/// @details Loads .spv shader bytecode from disk, creates VkShaderModules,
///          and extracts reflection data (descriptor set layouts, push
///          constants, vertex input attributes) via SPIRV-Reflect.

#include <Genesis/Core/Types.h>
#include <Genesis/Renderer/RHI.h>
#include <vulkan/vulkan.h>

namespace Genesis::Render
{

class VulkanDevice;

/// @brief Reflected descriptor binding information.
struct ReflectedBinding
{
    u32                  set;
    u32                  binding;
    VkDescriptorType     descriptorType;
    u32                  count;
    VkShaderStageFlags   stageFlags;
};

/// @brief Reflected push constant range.
struct ReflectedPushConstant
{
    VkShaderStageFlags stageFlags;
    u32                offset;
    u32                size;
};

/// @brief Reflected vertex input attribute.
struct ReflectedVertexAttribute
{
    u32      location;
    VkFormat format;
    u32      offset;   ///< Computed during pipeline creation.
};

/// @brief Complete reflection data for a shader program (vertex + fragment).
struct ShaderReflectionData
{
    static constexpr u32 kMaxBindings          = 16;
    static constexpr u32 kMaxPushConstants     = 4;
    static constexpr u32 kMaxVertexAttributes  = 8;
    static constexpr u32 kMaxDescriptorSets    = 4;

    ReflectedBinding         bindings[kMaxBindings];
    u32                      bindingCount = 0;

    ReflectedPushConstant    pushConstants[kMaxPushConstants];
    u32                      pushConstantCount = 0;

    ReflectedVertexAttribute vertexAttributes[kMaxVertexAttributes];
    u32                      vertexAttributeCount = 0;
};

/// @brief A loaded shader module with its reflection data.
struct ShaderModule
{
    VkShaderModule       module = VK_NULL_HANDLE;
    VkShaderStageFlagBits stage = VK_SHADER_STAGE_VERTEX_BIT;
    ShaderReflectionData reflection{};
};

/// @brief Shader system — loads SPIR-V, creates modules, extracts reflection.
///
/// Manages a pool of loaded shader modules. Reflection data is automatically
/// extracted on load and used for pipeline layout auto-generation.
class VulkanShader
{
public:
    VulkanShader() = default;
    ~VulkanShader();

    VulkanShader(const VulkanShader&) = delete;
    VulkanShader& operator=(const VulkanShader&) = delete;

    /// @brief Initializes the shader system.
    [[nodiscard]] bool Initialize(VulkanDevice* device);

    /// @brief Destroys all loaded shader modules.
    void Shutdown();

    /// @brief Loads a SPIR-V shader from a file path.
    /// @param filePath Path to the .spv file.
    /// @param stage Shader stage (vertex, fragment, compute).
    /// @return Loaded shader module with reflection data, or empty on failure.
    [[nodiscard]] ShaderModule LoadShader(const char* filePath, VkShaderStageFlagBits stage);

    /// @brief Loads a SPIR-V shader from memory.
    /// @param spirvData Pointer to SPIR-V bytecode.
    /// @param spirvSize Size in bytes (must be multiple of 4).
    /// @param stage Shader stage.
    /// @return Loaded shader module with reflection data.
    [[nodiscard]] ShaderModule LoadShaderFromMemory(
        const u32* spirvData, usize spirvSize, VkShaderStageFlagBits stage);

    /// @brief Destroys a shader module.
    void DestroyShader(ShaderModule& shaderModule);

    /// @brief Merges reflection data from vertex + fragment shaders.
    [[nodiscard]] static ShaderReflectionData MergeReflection(
        const ShaderReflectionData& vertReflect,
        const ShaderReflectionData& fragReflect);

private:
    [[nodiscard]] bool ExtractReflection(
        const u32* spirvData, usize spirvSize,
        VkShaderStageFlagBits stage,
        ShaderReflectionData& outReflection);

    VulkanDevice* m_device = nullptr;
};

} // namespace Genesis::Render
