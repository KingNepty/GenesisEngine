/// @file VulkanShader.cpp
/// @brief SPIR-V shader loading and SPIRV-Reflect implementation.

#include "VulkanShader.h"
#include "VulkanDevice.h"

#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Log/Log.h>

#include <spirv_reflect.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

namespace Genesis::Render
{

namespace
{

std::optional<std::filesystem::path> GetExecutableDirectory()
{
#if defined(_WIN32)
    char pathBuffer[MAX_PATH]{};
    const DWORD length = GetModuleFileNameA(nullptr, pathBuffer, MAX_PATH);
    if (length == 0 || length == MAX_PATH)
    {
        return std::nullopt;
    }
    return std::filesystem::path(pathBuffer).parent_path();
#else
    return std::nullopt;
#endif
}

void AddCandidatePath(
    std::vector<std::filesystem::path>& candidates,
    const std::filesystem::path& candidate)
{
    if (candidate.empty())
    {
        return;
    }

    for (const auto& existing : candidates)
    {
        if (existing == candidate)
        {
            return;
        }
    }

    candidates.push_back(candidate);
}

std::optional<std::filesystem::path> ResolveShaderPath(const char* filePath)
{
    namespace fs = std::filesystem;

    fs::path inputPath(filePath);
    std::vector<fs::path> candidates;
    candidates.reserve(12);

    AddCandidatePath(candidates, inputPath);

    std::error_code ec;
    AddCandidatePath(candidates, fs::current_path(ec) / inputPath);

    if (auto executableDir = GetExecutableDirectory(); executableDir.has_value())
    {
        AddCandidatePath(candidates, *executableDir / inputPath);

        fs::path parent = *executableDir;
        for (u32 i = 0; i < 4; ++i)
        {
            parent = parent.parent_path();
            if (parent.empty())
            {
                break;
            }
            AddCandidatePath(candidates, parent / inputPath);
        }
    }

#if defined(GENESIS_SOURCE_DIR)
    AddCandidatePath(candidates, fs::path(GENESIS_SOURCE_DIR) / inputPath);
#endif

    for (const auto& candidate : candidates)
    {
        std::error_code existsEc;
        if (fs::exists(candidate, existsEc) && fs::is_regular_file(candidate, existsEc))
        {
            return candidate;
        }
    }

    return std::nullopt;
}

} // namespace

// ── Helpers ─────────────────────────────────────────────────────────────────

/// @brief Converts SPIRV-Reflect format to VkFormat for vertex attributes.
static VkFormat SpvReflectFormatToVkFormat(SpvReflectFormat fmt)
{
    switch (fmt)
    {
    case SPV_REFLECT_FORMAT_R32_SFLOAT:          return VK_FORMAT_R32_SFLOAT;
    case SPV_REFLECT_FORMAT_R32G32_SFLOAT:       return VK_FORMAT_R32G32_SFLOAT;
    case SPV_REFLECT_FORMAT_R32G32B32_SFLOAT:    return VK_FORMAT_R32G32B32_SFLOAT;
    case SPV_REFLECT_FORMAT_R32G32B32A32_SFLOAT: return VK_FORMAT_R32G32B32A32_SFLOAT;
    case SPV_REFLECT_FORMAT_R32_UINT:            return VK_FORMAT_R32_UINT;
    case SPV_REFLECT_FORMAT_R32G32_UINT:         return VK_FORMAT_R32G32_UINT;
    case SPV_REFLECT_FORMAT_R32G32B32_UINT:      return VK_FORMAT_R32G32B32_UINT;
    case SPV_REFLECT_FORMAT_R32G32B32A32_UINT:   return VK_FORMAT_R32G32B32A32_UINT;
    case SPV_REFLECT_FORMAT_R32_SINT:            return VK_FORMAT_R32_SINT;
    case SPV_REFLECT_FORMAT_R32G32_SINT:         return VK_FORMAT_R32G32_SINT;
    case SPV_REFLECT_FORMAT_R32G32B32_SINT:      return VK_FORMAT_R32G32B32_SINT;
    case SPV_REFLECT_FORMAT_R32G32B32A32_SINT:   return VK_FORMAT_R32G32B32A32_SINT;
    default:                                     return VK_FORMAT_UNDEFINED;
    }
}

/// @brief Returns byte size of a VkFormat for vertex stride computation.
static u32 VkFormatSize(VkFormat format)
{
    switch (format)
    {
    case VK_FORMAT_R32_SFLOAT:
    case VK_FORMAT_R32_UINT:
    case VK_FORMAT_R32_SINT:            return 4;
    case VK_FORMAT_R32G32_SFLOAT:
    case VK_FORMAT_R32G32_UINT:
    case VK_FORMAT_R32G32_SINT:         return 8;
    case VK_FORMAT_R32G32B32_SFLOAT:
    case VK_FORMAT_R32G32B32_UINT:
    case VK_FORMAT_R32G32B32_SINT:      return 12;
    case VK_FORMAT_R32G32B32A32_SFLOAT:
    case VK_FORMAT_R32G32B32A32_UINT:
    case VK_FORMAT_R32G32B32A32_SINT:   return 16;
    default:                            return 0;
    }
}

// ── VulkanShader Implementation ─────────────────────────────────────────────

VulkanShader::~VulkanShader()
{
    Shutdown();
}

bool VulkanShader::Initialize(VulkanDevice* device)
{
    GEN_ASSERT(device != nullptr, "Device must be valid");
    m_device = device;
    GEN_LOG_INFO(Core::Log::Category::Renderer, "Shader system initialized");
    return true;
}

void VulkanShader::Shutdown()
{
    m_device = nullptr;
}

ShaderModule VulkanShader::LoadShader(const char* filePath, VkShaderStageFlagBits stage)
{
    GEN_ASSERT(filePath != nullptr, "File path must be valid");
    GEN_ASSERT(m_device != nullptr, "Shader system not initialized");

    const std::optional<std::filesystem::path> resolvedPath = ResolveShaderPath(filePath);
    if (!resolvedPath.has_value())
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to open shader file: %s", filePath);
        return {};
    }

    const std::string openPath = resolvedPath->string();

    // Read SPIR-V binary from file
    FILE* file = std::fopen(openPath.c_str(), "rb");
    if (file == nullptr)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to open shader file: %s", openPath.c_str());
        return {};
    }

    std::fseek(file, 0, SEEK_END);
    long fileSize = std::ftell(file);
    std::fseek(file, 0, SEEK_SET);

    if (fileSize <= 0 || (fileSize % 4) != 0)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Invalid SPIR-V file size: %s (%ld bytes)", openPath.c_str(), fileSize);
        std::fclose(file);
        return {};
    }

    // Stack allocation for small shaders, heap for large ones
    constexpr long kStackThreshold = 64 * 1024; // 64 KB
    u32 stackBuffer[kStackThreshold / sizeof(u32)];
    u32* spirvData = stackBuffer;
    bool heapAllocated = false;

    if (fileSize > kStackThreshold)
    {
        spirvData = new u32[static_cast<usize>(fileSize) / sizeof(u32)];
        heapAllocated = true;
    }

    usize bytesRead = std::fread(spirvData, 1, static_cast<usize>(fileSize), file);
    std::fclose(file);

    if (bytesRead != static_cast<usize>(fileSize))
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to read shader file: %s", openPath.c_str());
        if (heapAllocated) { delete[] spirvData; }
        return {};
    }

    ShaderModule result = LoadShaderFromMemory(spirvData, static_cast<usize>(fileSize), stage);

    if (heapAllocated) { delete[] spirvData; }

    if (result.module != VK_NULL_HANDLE)
    {
        GEN_LOG_INFO(Core::Log::Category::Renderer,
            "Loaded shader: %s (%ld bytes)", openPath.c_str(), fileSize);
    }

    return result;
}

ShaderModule VulkanShader::LoadShaderFromMemory(
    const u32* spirvData, usize spirvSize, VkShaderStageFlagBits stage)
{
    GEN_ASSERT(spirvData != nullptr, "SPIR-V data must be valid");
    GEN_ASSERT(spirvSize > 0 && (spirvSize % 4) == 0, "SPIR-V size must be > 0 and multiple of 4");
    GEN_ASSERT(m_device != nullptr, "Shader system not initialized");

    ShaderModule result{};
    result.stage = stage;

    // Create VkShaderModule
    VkShaderModuleCreateInfo createInfo{};
    createInfo.sType    = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    createInfo.codeSize = spirvSize;
    createInfo.pCode    = spirvData;

    VkResult vkResult = vkCreateShaderModule(
        m_device->Device(), &createInfo, nullptr, &result.module);

    if (vkResult != VK_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create shader module (VkResult=%d)", static_cast<i32>(vkResult));
        return {};
    }

    // Extract reflection data
    if (!ExtractReflection(spirvData, spirvSize, stage, result.reflection))
    {
        GEN_LOG_WARN(Core::Log::Category::Renderer,
            "Failed to extract shader reflection — pipeline layout must be manual");
    }

    return result;
}

void VulkanShader::DestroyShader(ShaderModule& shaderModule)
{
    if (shaderModule.module != VK_NULL_HANDLE && m_device != nullptr)
    {
        vkDestroyShaderModule(m_device->Device(), shaderModule.module, nullptr);
    }
    shaderModule = {};
}

// ── Reflection Extraction ───────────────────────────────────────────────────

bool VulkanShader::ExtractReflection(
    const u32* spirvData, usize spirvSize,
    VkShaderStageFlagBits stage,
    ShaderReflectionData& outReflection)
{
    SpvReflectShaderModule reflectModule{};
    SpvReflectResult result = spvReflectCreateShaderModule(
        spirvSize, spirvData, &reflectModule);

    if (result != SPV_REFLECT_RESULT_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "SPIRV-Reflect failed to create module (result=%d)", static_cast<i32>(result));
        return false;
    }

    // ── Extract descriptor bindings ─────────────────────────────────────────

    u32 bindingCount = 0;
    spvReflectEnumerateDescriptorBindings(&reflectModule, &bindingCount, nullptr);

    if (bindingCount > 0)
    {
        constexpr u32 kMaxReflectBindings = 32;
        SpvReflectDescriptorBinding* bindings[kMaxReflectBindings];
        if (bindingCount > kMaxReflectBindings) { bindingCount = kMaxReflectBindings; }
        spvReflectEnumerateDescriptorBindings(&reflectModule, &bindingCount, bindings);

        for (u32 i = 0; i < bindingCount && outReflection.bindingCount < ShaderReflectionData::kMaxBindings; ++i)
        {
            auto& b = outReflection.bindings[outReflection.bindingCount++];
            b.set            = bindings[i]->set;
            b.binding        = bindings[i]->binding;
            b.descriptorType = static_cast<VkDescriptorType>(bindings[i]->descriptor_type);
            b.count          = bindings[i]->count;
            b.stageFlags     = static_cast<VkShaderStageFlags>(stage);
        }
    }

    // ── Extract push constant ranges ────────────────────────────────────────

    u32 pushCount = 0;
    spvReflectEnumeratePushConstantBlocks(&reflectModule, &pushCount, nullptr);

    if (pushCount > 0)
    {
        constexpr u32 kMaxReflectPush = 4;
        SpvReflectBlockVariable* pushBlocks[kMaxReflectPush];
        if (pushCount > kMaxReflectPush) { pushCount = kMaxReflectPush; }
        spvReflectEnumeratePushConstantBlocks(&reflectModule, &pushCount, pushBlocks);

        for (u32 i = 0; i < pushCount && outReflection.pushConstantCount < ShaderReflectionData::kMaxPushConstants; ++i)
        {
            auto& pc = outReflection.pushConstants[outReflection.pushConstantCount++];
            pc.stageFlags = static_cast<VkShaderStageFlags>(stage);
            pc.offset     = pushBlocks[i]->offset;
            pc.size       = pushBlocks[i]->size;
        }
    }

    // ── Extract vertex input attributes (vertex shader only) ────────────────

    if (stage == VK_SHADER_STAGE_VERTEX_BIT)
    {
        u32 inputCount = 0;
        spvReflectEnumerateInputVariables(&reflectModule, &inputCount, nullptr);

        if (inputCount > 0)
        {
            constexpr u32 kMaxReflectInputs = 16;
            SpvReflectInterfaceVariable* inputs[kMaxReflectInputs];
            if (inputCount > kMaxReflectInputs) { inputCount = kMaxReflectInputs; }
            spvReflectEnumerateInputVariables(&reflectModule, &inputCount, inputs);

            for (u32 i = 0; i < inputCount && outReflection.vertexAttributeCount < ShaderReflectionData::kMaxVertexAttributes; ++i)
            {
                // Skip built-in variables (like gl_VertexIndex)
                if (inputs[i]->decoration_flags & SPV_REFLECT_DECORATION_BUILT_IN)
                {
                    continue;
                }

                auto& attr = outReflection.vertexAttributes[outReflection.vertexAttributeCount++];
                attr.location = inputs[i]->location;
                attr.format   = SpvReflectFormatToVkFormat(inputs[i]->format);
                attr.offset   = 0; // Computed during pipeline creation
            }

            // Sort by location
            for (u32 i = 0; i < outReflection.vertexAttributeCount; ++i)
            {
                for (u32 j = i + 1; j < outReflection.vertexAttributeCount; ++j)
                {
                    if (outReflection.vertexAttributes[j].location < outReflection.vertexAttributes[i].location)
                    {
                        ReflectedVertexAttribute tmp = outReflection.vertexAttributes[i];
                        outReflection.vertexAttributes[i] = outReflection.vertexAttributes[j];
                        outReflection.vertexAttributes[j] = tmp;
                    }
                }
            }

            // Compute offsets based on format sizes
            u32 currentOffset = 0;
            for (u32 i = 0; i < outReflection.vertexAttributeCount; ++i)
            {
                outReflection.vertexAttributes[i].offset = currentOffset;
                currentOffset += VkFormatSize(outReflection.vertexAttributes[i].format);
            }
        }
    }

    spvReflectDestroyShaderModule(&reflectModule);
    return true;
}

// ── Reflection Merging ──────────────────────────────────────────────────────

ShaderReflectionData VulkanShader::MergeReflection(
    const ShaderReflectionData& vertReflect,
    const ShaderReflectionData& fragReflect)
{
    ShaderReflectionData merged{};

    // Copy vertex bindings
    for (u32 i = 0; i < vertReflect.bindingCount && merged.bindingCount < ShaderReflectionData::kMaxBindings; ++i)
    {
        merged.bindings[merged.bindingCount++] = vertReflect.bindings[i];
    }

    // Merge fragment bindings (combine stage flags for duplicate set+binding)
    for (u32 fi = 0; fi < fragReflect.bindingCount; ++fi)
    {
        bool found = false;
        for (u32 mi = 0; mi < merged.bindingCount; ++mi)
        {
            if (merged.bindings[mi].set == fragReflect.bindings[fi].set &&
                merged.bindings[mi].binding == fragReflect.bindings[fi].binding)
            {
                merged.bindings[mi].stageFlags |= fragReflect.bindings[fi].stageFlags;
                found = true;
                break;
            }
        }
        if (!found && merged.bindingCount < ShaderReflectionData::kMaxBindings)
        {
            merged.bindings[merged.bindingCount++] = fragReflect.bindings[fi];
        }
    }

    // Merge push constants (combine stage flags for overlapping ranges)
    for (u32 i = 0; i < vertReflect.pushConstantCount && merged.pushConstantCount < ShaderReflectionData::kMaxPushConstants; ++i)
    {
        merged.pushConstants[merged.pushConstantCount++] = vertReflect.pushConstants[i];
    }
    for (u32 fi = 0; fi < fragReflect.pushConstantCount; ++fi)
    {
        bool found = false;
        for (u32 mi = 0; mi < merged.pushConstantCount; ++mi)
        {
            if (merged.pushConstants[mi].offset == fragReflect.pushConstants[fi].offset &&
                merged.pushConstants[mi].size == fragReflect.pushConstants[fi].size)
            {
                merged.pushConstants[mi].stageFlags |= fragReflect.pushConstants[fi].stageFlags;
                found = true;
                break;
            }
        }
        if (!found && merged.pushConstantCount < ShaderReflectionData::kMaxPushConstants)
        {
            merged.pushConstants[merged.pushConstantCount++] = fragReflect.pushConstants[fi];
        }
    }

    // Vertex attributes come from vertex shader only
    for (u32 i = 0; i < vertReflect.vertexAttributeCount && merged.vertexAttributeCount < ShaderReflectionData::kMaxVertexAttributes; ++i)
    {
        merged.vertexAttributes[merged.vertexAttributeCount++] = vertReflect.vertexAttributes[i];
    }

    return merged;
}

} // namespace Genesis::Render
