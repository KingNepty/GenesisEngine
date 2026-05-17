/// @file VulkanPipeline.cpp
/// @brief Graphics pipeline creation, caching, and layout auto-generation.

#include "VulkanPipeline.h"
#include "VulkanDevice.h"
#include "VulkanShader.h"

#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Log/Log.h>

namespace Genesis::Render
{

// ── RHI Enum → Vulkan Conversions ───────────────────────────────────────────

static VkPrimitiveTopology ToVkTopology(PrimitiveTopology t)
{
    switch (t)
    {
    case PrimitiveTopology::TriangleList:  return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    case PrimitiveTopology::TriangleStrip: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    case PrimitiveTopology::LineList:      return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
    case PrimitiveTopology::LineStrip:     return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
    case PrimitiveTopology::PointList:     return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
    default:                               return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    }
}

static VkPolygonMode ToVkPolygonMode(PolygonMode m)
{
    switch (m)
    {
    case PolygonMode::Fill:  return VK_POLYGON_MODE_FILL;
    case PolygonMode::Line:  return VK_POLYGON_MODE_LINE;
    case PolygonMode::Point: return VK_POLYGON_MODE_POINT;
    default:                 return VK_POLYGON_MODE_FILL;
    }
}

static VkCullModeFlags ToVkCullMode(CullMode c)
{
    switch (c)
    {
    case CullMode::None:  return VK_CULL_MODE_NONE;
    case CullMode::Front: return VK_CULL_MODE_FRONT_BIT;
    case CullMode::Back:  return VK_CULL_MODE_BACK_BIT;
    default:              return VK_CULL_MODE_NONE;
    }
}

static VkFrontFace ToVkFrontFace(FrontFace f)
{
    switch (f)
    {
    case FrontFace::CounterClockwise: return VK_FRONT_FACE_COUNTER_CLOCKWISE;
    case FrontFace::Clockwise:        return VK_FRONT_FACE_CLOCKWISE;
    default:                          return VK_FRONT_FACE_COUNTER_CLOCKWISE;
    }
}

static VkCompareOp ToVkCompareOp(CompareOp c)
{
    switch (c)
    {
    case CompareOp::Never:          return VK_COMPARE_OP_NEVER;
    case CompareOp::Less:           return VK_COMPARE_OP_LESS;
    case CompareOp::Equal:          return VK_COMPARE_OP_EQUAL;
    case CompareOp::LessOrEqual:    return VK_COMPARE_OP_LESS_OR_EQUAL;
    case CompareOp::Greater:        return VK_COMPARE_OP_GREATER;
    case CompareOp::NotEqual:       return VK_COMPARE_OP_NOT_EQUAL;
    case CompareOp::GreaterOrEqual: return VK_COMPARE_OP_GREATER_OR_EQUAL;
    case CompareOp::Always:         return VK_COMPARE_OP_ALWAYS;
    default:                        return VK_COMPARE_OP_LESS;
    }
}

static VkBlendFactor ToVkBlendFactor(BlendFactor f)
{
    switch (f)
    {
    case BlendFactor::Zero:             return VK_BLEND_FACTOR_ZERO;
    case BlendFactor::One:              return VK_BLEND_FACTOR_ONE;
    case BlendFactor::SrcAlpha:         return VK_BLEND_FACTOR_SRC_ALPHA;
    case BlendFactor::OneMinusSrcAlpha: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case BlendFactor::DstAlpha:         return VK_BLEND_FACTOR_DST_ALPHA;
    case BlendFactor::OneMinusDstAlpha: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    default:                            return VK_BLEND_FACTOR_ONE;
    }
}

static VkBlendOp ToVkBlendOp(BlendOp op)
{
    switch (op)
    {
    case BlendOp::Add:             return VK_BLEND_OP_ADD;
    case BlendOp::Subtract:        return VK_BLEND_OP_SUBTRACT;
    case BlendOp::ReverseSubtract: return VK_BLEND_OP_REVERSE_SUBTRACT;
    case BlendOp::Min:             return VK_BLEND_OP_MIN;
    case BlendOp::Max:             return VK_BLEND_OP_MAX;
    default:                       return VK_BLEND_OP_ADD;
    }
}

// ── VulkanPipeline Implementation ───────────────────────────────────────────

VulkanPipeline::~VulkanPipeline()
{
    Shutdown();
}

bool VulkanPipeline::Initialize(VulkanDevice* device, VulkanShader* shader)
{
    GEN_ASSERT(device != nullptr, "Device must be valid");
    GEN_ASSERT(shader != nullptr, "Shader must be valid");

    m_device = device;
    m_shader = shader;

    GEN_LOG_INFO(Core::Log::Category::Renderer, "Pipeline system initialized");
    return true;
}

void VulkanPipeline::Shutdown()
{
    if (m_device == nullptr) { return; }

    VkDevice dev = m_device->Device();

    for (u32 i = 0; i < m_pipelineCount; ++i)
    {
        if (m_cachedPipelines[i] != VK_NULL_HANDLE)
        {
            vkDestroyPipeline(dev, m_cachedPipelines[i], nullptr);
        }
    }
    m_pipelineCount = 0;

    for (u32 i = 0; i < m_layoutCount; ++i)
    {
        if (m_cachedLayouts[i] != VK_NULL_HANDLE)
        {
            vkDestroyPipelineLayout(dev, m_cachedLayouts[i], nullptr);
        }
    }
    m_layoutCount = 0;

    GEN_LOG_INFO(Core::Log::Category::Renderer, "Pipeline system shut down");
    m_device = nullptr;
    m_shader = nullptr;
}

// ── Pipeline Layout ─────────────────────────────────────────────────────────

VkPipelineLayout VulkanPipeline::CreatePipelineLayout(const ShaderReflectionData& reflection)
{
    // Build descriptor set layouts from reflection data
    // Group bindings by set number
    VkDescriptorSetLayout setLayouts[ShaderReflectionData::kMaxDescriptorSets]{};
    u32 maxSet = 0;
    bool hasSets = false;

    for (u32 i = 0; i < reflection.bindingCount; ++i)
    {
        if (reflection.bindings[i].set >= maxSet)
        {
            maxSet = reflection.bindings[i].set + 1;
            hasSets = true;
        }
    }

    // Create descriptor set layouts
    for (u32 setIndex = 0; setIndex < maxSet; ++setIndex)
    {
        VkDescriptorSetLayoutBinding vkBindings[ShaderReflectionData::kMaxBindings]{};
        u32 vkBindingCount = 0;

        for (u32 i = 0; i < reflection.bindingCount; ++i)
        {
            if (reflection.bindings[i].set == setIndex)
            {
                auto& b = vkBindings[vkBindingCount++];
                b.binding         = reflection.bindings[i].binding;
                b.descriptorType  = reflection.bindings[i].descriptorType;
                b.descriptorCount = reflection.bindings[i].count > 0 ? reflection.bindings[i].count : 1;
                b.stageFlags      = reflection.bindings[i].stageFlags;
                b.pImmutableSamplers = nullptr;
            }
        }

        VkDescriptorSetLayoutCreateInfo layoutInfo{};
        layoutInfo.sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        layoutInfo.bindingCount = vkBindingCount;
        layoutInfo.pBindings    = vkBindings;

        VkResult result = vkCreateDescriptorSetLayout(
            m_device->Device(), &layoutInfo, nullptr, &setLayouts[setIndex]);

        if (result != VK_SUCCESS)
        {
            GEN_LOG_ERROR(Core::Log::Category::Renderer,
                "Failed to create descriptor set layout for set %u", setIndex);
            // Cleanup already created layouts
            for (u32 j = 0; j < setIndex; ++j)
            {
                vkDestroyDescriptorSetLayout(m_device->Device(), setLayouts[j], nullptr);
            }
            return VK_NULL_HANDLE;
        }
    }

    // Build push constant ranges
    VkPushConstantRange pushRanges[ShaderReflectionData::kMaxPushConstants]{};
    for (u32 i = 0; i < reflection.pushConstantCount; ++i)
    {
        pushRanges[i].stageFlags = reflection.pushConstants[i].stageFlags;
        pushRanges[i].offset     = reflection.pushConstants[i].offset;
        pushRanges[i].size       = reflection.pushConstants[i].size;
    }

    // Create pipeline layout
    VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
    pipelineLayoutInfo.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pipelineLayoutInfo.setLayoutCount         = hasSets ? maxSet : 0;
    pipelineLayoutInfo.pSetLayouts            = hasSets ? setLayouts : nullptr;
    pipelineLayoutInfo.pushConstantRangeCount = reflection.pushConstantCount;
    pipelineLayoutInfo.pPushConstantRanges    = reflection.pushConstantCount > 0 ? pushRanges : nullptr;

    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkResult result = vkCreatePipelineLayout(
        m_device->Device(), &pipelineLayoutInfo, nullptr, &layout);

    // Cleanup descriptor set layouts — pipeline layout holds a copy
    for (u32 i = 0; i < maxSet; ++i)
    {
        vkDestroyDescriptorSetLayout(m_device->Device(), setLayouts[i], nullptr);
    }

    if (result != VK_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer, "Failed to create pipeline layout");
        return VK_NULL_HANDLE;
    }

    // Track for cleanup
    if (m_layoutCount < kMaxCachedLayouts)
    {
        m_cachedLayouts[m_layoutCount++] = layout;
    }

    return layout;
}

// ── Graphics Pipeline Creation ──────────────────────────────────────────────

CachedPipeline VulkanPipeline::CreateGraphicsPipeline(const GraphicsPipelineDesc& desc)
{
    GEN_ASSERT(m_device != nullptr, "Pipeline system not initialized");
    GEN_ASSERT(desc.vertexShader != nullptr, "Vertex shader required");
    GEN_ASSERT(desc.fragmentShader != nullptr, "Fragment shader required");
    GEN_ASSERT(desc.vertexShader->module != VK_NULL_HANDLE, "Invalid vertex shader module");
    GEN_ASSERT(desc.fragmentShader->module != VK_NULL_HANDLE, "Invalid fragment shader module");

    CachedPipeline result{};

    // Merge reflection data from both stages
    ShaderReflectionData mergedReflection = VulkanShader::MergeReflection(
        desc.vertexShader->reflection,
        desc.fragmentShader->reflection);

    // Determine the pipeline layout. If the caller provides one, use it but do NOT
    // take ownership — DestroyPipeline will skip destruction for external layouts.
    VkPipelineLayout activeLayout = VK_NULL_HANDLE;
    if (desc.overridePipelineLayout != VK_NULL_HANDLE)
    {
        activeLayout  = desc.overridePipelineLayout;
        result.layout = VK_NULL_HANDLE; // Not owned by this CachedPipeline
    }
    else
    {
        result.layout = CreatePipelineLayout(mergedReflection);
        if (result.layout == VK_NULL_HANDLE)
        {
            return {};
        }
        activeLayout = result.layout;
    }

    // ── Shader Stages ───────────────────────────────────────────────────────

    VkPipelineShaderStageCreateInfo shaderStages[2]{};
    shaderStages[0].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    shaderStages[0].stage  = VK_SHADER_STAGE_VERTEX_BIT;
    shaderStages[0].module = desc.vertexShader->module;
    shaderStages[0].pName  = "main";

    shaderStages[1].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    shaderStages[1].stage  = VK_SHADER_STAGE_FRAGMENT_BIT;
    shaderStages[1].module = desc.fragmentShader->module;
    shaderStages[1].pName  = "main";

    // ── Vertex Input ────────────────────────────────────────────────────────

    VkVertexInputAttributeDescription vertexAttribs[ShaderReflectionData::kMaxVertexAttributes]{};
    u32 totalStride    = 0;
    u32 instanceOffset = 0;

    const bool hasInstanceBinding = (desc.instanceVertexBindingStride > 0);
    // Reflection attribute order is not guaranteed by location. Build pipeline
    // input offsets in ascending location order so instance-matrix columns map
    // deterministically to locations 4..7.
    std::array<u32, ShaderReflectionData::kMaxVertexAttributes> attrOrder{};
    for (u32 i = 0; i < mergedReflection.vertexAttributeCount; ++i)
    {
        attrOrder[i] = i;
    }
    std::sort(
        attrOrder.begin(),
        attrOrder.begin() + mergedReflection.vertexAttributeCount,
        [&](u32 lhs, u32 rhs)
        {
            return mergedReflection.vertexAttributes[lhs].location
                < mergedReflection.vertexAttributes[rhs].location;
        });

    for (u32 i = 0; i < mergedReflection.vertexAttributeCount; ++i)
    {
        const u32 reflectionIndex = attrOrder[i];
        const u32 attrLocation = mergedReflection.vertexAttributes[reflectionIndex].location;
        const VkFormat attrFmt = mergedReflection.vertexAttributes[reflectionIndex].format;

        u32 fmtSize = 4u;
        switch (attrFmt)
        {
        case VK_FORMAT_R32_SFLOAT:          fmtSize = 4;  break;
        case VK_FORMAT_R32G32_SFLOAT:       fmtSize = 8;  break;
        case VK_FORMAT_R32G32B32_SFLOAT:    fmtSize = 12; break;
        case VK_FORMAT_R32G32B32A32_SFLOAT: fmtSize = 16; break;
        default:                            fmtSize = 4;  break;
        }

        vertexAttribs[i].location = attrLocation;
        vertexAttribs[i].format   = attrFmt;

        if (hasInstanceBinding && attrLocation >= desc.instanceVertexFirstLocation)
        {
            // Assign to per-instance binding (binding 1).
            // Offsets are recomputed from zero so they are relative to the
            // start of the instance buffer stride (not the whole vertex stride).
            vertexAttribs[i].binding = 1;
            vertexAttribs[i].offset  = instanceOffset;
            instanceOffset += fmtSize;
        }
        else
        {
            // Assign to per-vertex binding (binding 0).
            vertexAttribs[i].binding = 0;
            vertexAttribs[i].offset  = mergedReflection.vertexAttributes[reflectionIndex].offset;
            totalStride += fmtSize;
        }
    }

    VkVertexInputBindingDescription vertexBindings[2]{};
    u32 bindingCount = 0u;

    if (mergedReflection.vertexAttributeCount > 0)
    {
        vertexBindings[0].binding   = 0;
        vertexBindings[0].stride    = (desc.vertexBindingStride > 0) ? desc.vertexBindingStride : totalStride;
        vertexBindings[0].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
        ++bindingCount;

        if (hasInstanceBinding)
        {
            vertexBindings[1].binding   = 1;
            vertexBindings[1].stride    = desc.instanceVertexBindingStride;
            vertexBindings[1].inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;
            ++bindingCount;
        }
    }

    VkPipelineVertexInputStateCreateInfo vertexInput{};
    vertexInput.sType                           = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInput.vertexBindingDescriptionCount   = bindingCount;
    vertexInput.pVertexBindingDescriptions      = vertexBindings;
    vertexInput.vertexAttributeDescriptionCount = mergedReflection.vertexAttributeCount;
    vertexInput.pVertexAttributeDescriptions    = vertexAttribs;

    // ── Input Assembly ──────────────────────────────────────────────────────

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType                  = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology               = ToVkTopology(desc.topology);
    inputAssembly.primitiveRestartEnable = VK_FALSE;

    // ── Viewport/Scissor (Dynamic) ──────────────────────────────────────────

    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType         = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount  = 1;
    // Viewport and scissor are dynamic

    // ── Rasterization ───────────────────────────────────────────────────────

    VkPipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.sType                   = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterizer.depthClampEnable        = desc.raster.depthClamp ? VK_TRUE : VK_FALSE;
    rasterizer.rasterizerDiscardEnable = VK_FALSE;
    rasterizer.polygonMode             = ToVkPolygonMode(desc.raster.polygonMode);
    rasterizer.lineWidth               = desc.raster.lineWidth;
    rasterizer.cullMode                = ToVkCullMode(desc.raster.cullMode);
    rasterizer.frontFace               = ToVkFrontFace(desc.raster.frontFace);
    rasterizer.depthBiasEnable         = desc.raster.depthBias ? VK_TRUE : VK_FALSE;

    // ── Multisample ─────────────────────────────────────────────────────────

    VkPipelineMultisampleStateCreateInfo multisampling{};
    multisampling.sType                = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisampling.sampleShadingEnable  = VK_FALSE;
    multisampling.rasterizationSamples = desc.sampleCount;

    // ── Depth Stencil ───────────────────────────────────────────────────────

    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.sType                 = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable       = desc.depthStencil.depthTestEnable ? VK_TRUE : VK_FALSE;
    depthStencil.depthWriteEnable      = desc.depthStencil.depthWriteEnable ? VK_TRUE : VK_FALSE;
    depthStencil.depthCompareOp        = ToVkCompareOp(desc.depthStencil.depthCompareOp);
    depthStencil.depthBoundsTestEnable = VK_FALSE;
    depthStencil.stencilTestEnable     = VK_FALSE;

    // ── Color Blend ─────────────────────────────────────────────────────────

    u32 colorAttachmentCount = desc.colorAttachmentCount;
    const bool hasExplicitColorArray = (colorAttachmentCount > 0);
    if (!hasExplicitColorArray)
    {
        colorAttachmentCount = (desc.colorFormat != VK_FORMAT_UNDEFINED) ? 1u : 0u;
    }

    VkFormat colorFormats[GraphicsPipelineDesc::kMaxColorAttachments]{};
    if (hasExplicitColorArray)
    {
        GEN_ASSERT(colorAttachmentCount <= GraphicsPipelineDesc::kMaxColorAttachments,
            "Too many color attachments in GraphicsPipelineDesc");
        for (u32 i = 0; i < colorAttachmentCount; ++i)
        {
            colorFormats[i] = desc.colorFormats[i];
        }
    }
    else if (colorAttachmentCount == 1u)
    {
        colorFormats[0] = desc.colorFormat;
    }

    VkPipelineColorBlendAttachmentState colorBlendAttachments[GraphicsPipelineDesc::kMaxColorAttachments]{};
    for (u32 i = 0; i < colorAttachmentCount; ++i)
    {
        auto& colorBlendAttachment = colorBlendAttachments[i];
        colorBlendAttachment.colorWriteMask      = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                                   VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        colorBlendAttachment.blendEnable         = desc.blend.blendEnable ? VK_TRUE : VK_FALSE;
        colorBlendAttachment.srcColorBlendFactor = ToVkBlendFactor(desc.blend.srcColorFactor);
        colorBlendAttachment.dstColorBlendFactor = ToVkBlendFactor(desc.blend.dstColorFactor);
        colorBlendAttachment.colorBlendOp        = ToVkBlendOp(desc.blend.colorBlendOp);
        colorBlendAttachment.srcAlphaBlendFactor = ToVkBlendFactor(desc.blend.srcAlphaFactor);
        colorBlendAttachment.dstAlphaBlendFactor = ToVkBlendFactor(desc.blend.dstAlphaFactor);
        colorBlendAttachment.alphaBlendOp        = ToVkBlendOp(desc.blend.alphaBlendOp);
    }

    const bool hasColorAttachment = (colorAttachmentCount > 0);

    VkPipelineColorBlendStateCreateInfo colorBlending{};
    colorBlending.sType           = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlending.logicOpEnable   = VK_FALSE;
    colorBlending.attachmentCount = colorAttachmentCount;
    colorBlending.pAttachments    = hasColorAttachment ? colorBlendAttachments : nullptr;

    // ── Dynamic State ───────────────────────────────────────────────────────

    VkDynamicState dynamicStates[3] =
    {
        VK_DYNAMIC_STATE_VIEWPORT,
        VK_DYNAMIC_STATE_SCISSOR,
    };
    u32 dynamicStateCount = 2;
    if (desc.raster.depthBias)
    {
        dynamicStates[dynamicStateCount++] = VK_DYNAMIC_STATE_DEPTH_BIAS;
    }

    VkPipelineDynamicStateCreateInfo dynamicState{};
    dynamicState.sType             = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicState.dynamicStateCount = dynamicStateCount;
    dynamicState.pDynamicStates    = dynamicStates;

    // ── Dynamic Rendering (Vulkan 1.3) ──────────────────────────────────────

    VkPipelineRenderingCreateInfo renderingInfo{};
    renderingInfo.sType                   = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    renderingInfo.colorAttachmentCount    = colorAttachmentCount;
    renderingInfo.pColorAttachmentFormats = hasColorAttachment ? colorFormats : nullptr;
    renderingInfo.depthAttachmentFormat   = desc.depthFormat;
    renderingInfo.stencilAttachmentFormat = VK_FORMAT_UNDEFINED;

    // ── Create the Pipeline ─────────────────────────────────────────────────

    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.pNext               = &renderingInfo; // Dynamic rendering
    pipelineInfo.stageCount          = 2;
    pipelineInfo.pStages             = shaderStages;
    pipelineInfo.pVertexInputState   = &vertexInput;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState      = &viewportState;
    pipelineInfo.pRasterizationState = &rasterizer;
    pipelineInfo.pMultisampleState   = &multisampling;
    pipelineInfo.pDepthStencilState  = &depthStencil;
    pipelineInfo.pColorBlendState    = &colorBlending;
    pipelineInfo.pDynamicState       = &dynamicState;
    pipelineInfo.layout              = activeLayout;
    pipelineInfo.renderPass          = VK_NULL_HANDLE; // Dynamic rendering
    pipelineInfo.subpass             = 0;

    VkResult vkResult = vkCreateGraphicsPipelines(
        m_device->Device(), VK_NULL_HANDLE, 1,
        &pipelineInfo, nullptr, &result.pipeline);

    if (vkResult != VK_SUCCESS)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "Failed to create graphics pipeline (VkResult=%d)", static_cast<i32>(vkResult));
        return {};
    }

    // Track for cleanup
    if (m_pipelineCount < kMaxCachedPipelines)
    {
        m_cachedPipelines[m_pipelineCount++] = result.pipeline;
    }

    GEN_LOG_INFO(Core::Log::Category::Renderer, "Graphics pipeline created successfully");
    return result;
}

void VulkanPipeline::DestroyPipeline(CachedPipeline& pipeline)
{
    if (m_device == nullptr) { return; }

    VkDevice dev = m_device->Device();

    if (pipeline.pipeline != VK_NULL_HANDLE)
    {
        vkDestroyPipeline(dev, pipeline.pipeline, nullptr);

        for (u32 i = 0; i < m_pipelineCount; ++i)
        {
            if (m_cachedPipelines[i] == pipeline.pipeline)
            {
                m_cachedPipelines[i] = m_cachedPipelines[m_pipelineCount - 1];
                m_cachedPipelines[m_pipelineCount - 1] = VK_NULL_HANDLE;
                --m_pipelineCount;
                break;
            }
        }
    }
    if (pipeline.layout != VK_NULL_HANDLE)
    {
        vkDestroyPipelineLayout(dev, pipeline.layout, nullptr);

        for (u32 i = 0; i < m_layoutCount; ++i)
        {
            if (m_cachedLayouts[i] == pipeline.layout)
            {
                m_cachedLayouts[i] = m_cachedLayouts[m_layoutCount - 1];
                m_cachedLayouts[m_layoutCount - 1] = VK_NULL_HANDLE;
                --m_layoutCount;
                break;
            }
        }
    }

    pipeline = {};
}

void VulkanPipeline::BindPipeline(VkCommandBuffer cmd, const CachedPipeline& pipeline)
{
    GEN_ASSERT(pipeline.pipeline != VK_NULL_HANDLE, "Cannot bind a null pipeline");
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.pipeline);
}

} // namespace Genesis::Render
