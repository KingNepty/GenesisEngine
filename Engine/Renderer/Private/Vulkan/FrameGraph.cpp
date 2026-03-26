/// @file FrameGraph.cpp
/// @brief Frame graph implementation — Phase 9.
///
/// Provides declarative render pass management with automatic barrier
/// insertion, pass culling, resource lifetime tracking, and transient
/// resource reuse via per-frame-slot pooled VkImage free-lists.
///
/// Design constraints (from ENGINE_RULES.md):
///   - No std::vector, std::string, std::unordered_map — fixed-size arrays only.
///   - std::function used for type-erased pass lambdas (no engine equivalent).
///   - No Vulkan types in the public FrameGraph.h header.
///   - Zero dynamic allocation during Execute() hot path.
///   - All barriers via VK_KHR_synchronization2 (Vulkan 1.3).
///   - All rendering via VK_KHR_dynamic_rendering (Vulkan 1.3 — no VkRenderPass).

#include <Genesis/Renderer/FrameGraph.h>
#include <Genesis/Core/Assert.h>
#include <Genesis/Core/Log/Log.h>

#include "VulkanDevice.h"
#include "VulkanMemory.h"
#include "VulkanSwapchain.h"

#include <vulkan/vulkan.h>

// STL algorithms are allowed per R-LANG-06 when no engine equivalent exists.
#include <algorithm>

namespace Genesis::Render
{

// ━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━
// Section 1 — Internal types
// ━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━

static constexpr u32 kMaxPassReads      = 16;    ///< Max reads per pass.
static constexpr u32 kMaxPassWrites     = 8;     ///< Max writes per pass.
static constexpr u32 kMaxPassDeps       = 32;    ///< Max dependencies per pass.
static constexpr u32 kMaxTransientPool  = 64;    ///< Max pooled VkImages.

// ── Resource access type ──────────────────────────────────────────────────────

enum class FGAccessType : u8
{
    ColorWrite,   ///< Write to a color attachment via dynamic rendering.
    DepthWrite,   ///< Write to a depth/stencil attachment via dynamic rendering.
    ShaderRead,   ///< Sample as a texture in a shader.
};

// ── Per-access record ─────────────────────────────────────────────────────────

struct FGAccess
{
    FGTextureId  resource;
    FGAccessType type = FGAccessType::ColorWrite;
    u32          slot = 0;   ///< Color attachment slot (ColorWrite only).
};

// ── Internal pass descriptor ──────────────────────────────────────────────────

struct FGPass
{
    const char*                  name       = nullptr;
    FGAccess                     reads[kMaxPassReads];
    u32                          readCount  = 0;
    FGAccess                     writes[kMaxPassWrites];
    u32                          writeCount = 0;
    FrameGraphBuilder::ExecuteFn execute;

    /// Indices of passes this pass depends on (must execute after them).
    u32 deps[kMaxPassDeps];
    u32 depCount = 0;

    bool culled    = false;
    bool executed  = false;
};

// ── Internal resource descriptor ─────────────────────────────────────────────

struct FGResource
{
    FGTextureDesc desc;
    u32           firstPassWrite = kInvalidIndex;  ///< First pass that writes to it.
    u32           lastPassRead   = 0;              ///< Last pass that reads from it.
    u32           poolSlot       = kInvalidIndex;  ///< Pool slot (set during Compile).
    bool          isBackbuffer   = false;
};

// ── Transient image pool entry ────────────────────────────────────────────────

struct FGPooledImage
{
    VulkanImage image;
    VkFormat    vkFormat = VK_FORMAT_UNDEFINED;
    u32         width    = 0;
    u32         height   = 0;
    bool        inUse    = false;
};

// ── FrameGraphBuilder::Impl ───────────────────────────────────────────────────

struct FrameGraphBuilder::Impl
{
    // ── Backend references (set at Initialize, read-only after) ──────────────
    VulkanDevice*    device    = nullptr;
    VulkanMemory*    memory    = nullptr;
    VulkanSwapchain* swapchain = nullptr;

    // ── Per-frame state (set in Reset) ───────────────────────────────────────
    u32             frameIndex = 0;
    VkCommandBuffer primaryCmd = VK_NULL_HANDLE;
    u32             imageIndex = 0;          ///< Current swapchain image index.

    // ── Declarations (filled during AddPass) ─────────────────────────────────
    FGPass     passes[kMaxFGPasses]         = {};
    u32        passCount                    = 0;
    FGResource resources[kMaxFGResources]   = {};
    u32        resourceCount                = 0;

    /// Last pass that wrote each resource (index into passes[]).
    /// kInvalidIndex = never written.
    u32 lastWriter[kMaxFGResources];
    u32 lastBackbufferWriter = kInvalidIndex;

    // ── Compile results ───────────────────────────────────────────────────────
    u32 sortedPasses[kMaxFGPasses] = {};  ///< Indices into passes[], execution order.
    u32 sortedPassCount            = 0;

    // ── Transient image pools (persist across frames, isolated by frame slot) ─
    FGPooledImage imagePools[kMaxFramesInFlight][kMaxTransientPool] = {};
    u32           poolSizes[kMaxFramesInFlight]                      = {};

    // ── Runtime layout tracking (used during Execute) ─────────────────────────
    VkImageLayout resourceLayouts[kMaxFGResources] = {};
    VkImageLayout backbufferLayout                 = VK_IMAGE_LAYOUT_UNDEFINED;
};

// ━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━
// Section 2 — Static helper functions
// ━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━

static VkFormat FormatToVk(Format format)
{
    switch (format)
    {
        case Format::R8_Unorm:              return VK_FORMAT_R8_UNORM;
        case Format::R8G8B8A8_Unorm:        return VK_FORMAT_R8G8B8A8_UNORM;
        case Format::R8G8B8A8_Srgb:         return VK_FORMAT_R8G8B8A8_SRGB;
        case Format::B8G8R8A8_Unorm:        return VK_FORMAT_B8G8R8A8_UNORM;
        case Format::B8G8R8A8_Srgb:         return VK_FORMAT_B8G8R8A8_SRGB;
        case Format::R16G16B16A16_Sfloat:   return VK_FORMAT_R16G16B16A16_SFLOAT;
        case Format::R32G32B32A32_Sfloat:   return VK_FORMAT_R32G32B32A32_SFLOAT;
        case Format::R32G32B32_Sfloat:      return VK_FORMAT_R32G32B32_SFLOAT;
        case Format::R32G32_Sfloat:         return VK_FORMAT_R32G32_SFLOAT;
        case Format::D32_Sfloat:            return VK_FORMAT_D32_SFLOAT;
        case Format::D24_Unorm_S8_Uint:     return VK_FORMAT_D24_UNORM_S8_UINT;
        default:                            return VK_FORMAT_UNDEFINED;
    }
}

static bool IsDepthFormat(VkFormat fmt)
{
    return fmt == VK_FORMAT_D32_SFLOAT       ||
           fmt == VK_FORMAT_D24_UNORM_S8_UINT ||
           fmt == VK_FORMAT_D16_UNORM;
}

/// @brief Emits a VkImageMemoryBarrier2 for a single image.
static void EmitBarrier(
    VkCommandBuffer       cmd,
    VkImage               image,
    VkImageLayout         oldLayout,
    VkImageLayout         newLayout,
    VkPipelineStageFlags2 srcStage,
    VkAccessFlags2        srcAccess,
    VkPipelineStageFlags2 dstStage,
    VkAccessFlags2        dstAccess,
    bool                  isDepth = false)
{
    if (oldLayout == newLayout) { return; }

    const VkImageAspectFlags aspect =
        isDepth ? (VK_IMAGE_ASPECT_DEPTH_BIT) : VK_IMAGE_ASPECT_COLOR_BIT;

    VkImageMemoryBarrier2 b{};
    b.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    b.srcStageMask        = srcStage;
    b.srcAccessMask       = srcAccess;
    b.dstStageMask        = dstStage;
    b.dstAccessMask       = dstAccess;
    b.oldLayout           = oldLayout;
    b.newLayout           = newLayout;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image               = image;
    b.subresourceRange    = { aspect, 0, 1, 0, 1 };

    VkDependencyInfo dep{};
    dep.sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers    = &b;

    vkCmdPipelineBarrier2(cmd, &dep);
}

/// @brief Returns the dst stage/access for the given target layout (for barriers into that layout).
static void DstForLayout(
    VkImageLayout          layout,
    VkPipelineStageFlags2& dstStage,
    VkAccessFlags2&        dstAccess)
{
    switch (layout)
    {
        case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
            dstStage  = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            dstAccess = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            break;
        case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:
            dstStage  = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                        VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
            dstAccess = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
            break;
        case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
            dstStage  = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
            dstAccess = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            break;
        case VK_IMAGE_LAYOUT_PRESENT_SRC_KHR:
            dstStage  = VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT;
            dstAccess = 0;
            break;
        case VK_IMAGE_LAYOUT_UNDEFINED:
            dstStage  = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT;
            dstAccess = 0;
            break;
        default:
            dstStage  = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
            dstAccess = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
            break;
    }
}

/// @brief Returns the src stage/access for the given current layout (what produced this layout).
static void SrcForLayout(
    VkImageLayout          layout,
    VkPipelineStageFlags2& srcStage,
    VkAccessFlags2&        srcAccess)
{
    switch (layout)
    {
        case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
            srcStage  = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            srcAccess = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            break;
        case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:
            srcStage  = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                        VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
            srcAccess = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
            break;
        case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
            srcStage  = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
            srcAccess = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
            break;
        case VK_IMAGE_LAYOUT_UNDEFINED:
            srcStage  = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT;
            srcAccess = 0;
            break;
        default:
            srcStage  = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
            srcAccess = VK_ACCESS_2_MEMORY_WRITE_BIT;
            break;
    }
}

/// @brief Emits a barrier transitioning @p image from @p oldLayout to @p newLayout.
static void TransitionTo(
    VkCommandBuffer cmd,
    VkImage         image,
    VkImageLayout&  currentLayout,   ///< Updated to newLayout on return.
    VkImageLayout   newLayout,
    bool            isDepth)
{
    if (currentLayout == newLayout) { return; }

    VkPipelineStageFlags2 srcStage, dstStage;
    VkAccessFlags2        srcAccess, dstAccess;
    SrcForLayout(currentLayout, srcStage, srcAccess);
    DstForLayout(newLayout,     dstStage, dstAccess);

    EmitBarrier(cmd, image, currentLayout, newLayout,
                srcStage, srcAccess, dstStage, dstAccess, isDepth);

    currentLayout = newLayout;
}

// ━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━
// Section 3 — PassResources method implementations
// ━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━

/// @brief Records a dependency from the current pass on the pass that last
///        wrote @p writerPassIndex, unless already recorded.
static void AddDependency(FGPass& pass, u32 writerPassIndex)
{
    if (writerPassIndex == kInvalidIndex) { return; }

    // Check for duplicate
    for (u32 i = 0; i < pass.depCount; ++i)
    {
        if (pass.deps[i] == writerPassIndex) { return; }
    }

    GEN_ASSERT(pass.depCount < kMaxPassDeps, "Too many pass dependencies");
    pass.deps[pass.depCount++] = writerPassIndex;
}

void PassResources::WriteColor(u32 slot, FGTextureId resource)
{
    auto* impl = static_cast<FrameGraphBuilder::Impl*>(m_impl);
    GEN_ASSERT(m_passIndex < impl->passCount, "Invalid pass index");

    FGPass& pass = impl->passes[m_passIndex];
    GEN_ASSERT(pass.writeCount < kMaxPassWrites, "Too many writes in pass");

    FGAccess& acc = pass.writes[pass.writeCount++];
    acc.resource  = resource;
    acc.type      = FGAccessType::ColorWrite;
    acc.slot      = slot;

    if (resource.IsBackbuffer())
    {
        // Write-after-write dependency on the previous backbuffer writer
        AddDependency(pass, impl->lastBackbufferWriter);
        impl->lastBackbufferWriter = m_passIndex;
    }
    else
    {
        GEN_ASSERT(resource.index < impl->resourceCount, "Resource index out of range");
        FGResource& res = impl->resources[resource.index];

        // Track first write
        if (res.firstPassWrite == kInvalidIndex) { res.firstPassWrite = m_passIndex; }

        // Write-after-write dependency
        AddDependency(pass, impl->lastWriter[resource.index]);
        impl->lastWriter[resource.index] = m_passIndex;
    }
}

void PassResources::WriteDepth(FGTextureId resource)
{
    auto* impl = static_cast<FrameGraphBuilder::Impl*>(m_impl);
    GEN_ASSERT(m_passIndex < impl->passCount, "Invalid pass index");

    FGPass& pass = impl->passes[m_passIndex];
    GEN_ASSERT(pass.writeCount < kMaxPassWrites, "Too many writes in pass");

    FGAccess& acc = pass.writes[pass.writeCount++];
    acc.resource  = resource;
    acc.type      = FGAccessType::DepthWrite;
    acc.slot      = 0;

    if (!resource.IsBackbuffer())
    {
        GEN_ASSERT(resource.index < impl->resourceCount, "Resource index out of range");
        FGResource& res = impl->resources[resource.index];
        if (res.firstPassWrite == kInvalidIndex) { res.firstPassWrite = m_passIndex; }
        AddDependency(pass, impl->lastWriter[resource.index]);
        impl->lastWriter[resource.index] = m_passIndex;
    }
}

void PassResources::ReadTexture(FGTextureId resource)
{
    auto* impl = static_cast<FrameGraphBuilder::Impl*>(m_impl);
    GEN_ASSERT(m_passIndex < impl->passCount, "Invalid pass index");

    FGPass& pass = impl->passes[m_passIndex];
    GEN_ASSERT(pass.readCount < kMaxPassReads, "Too many reads in pass");

    FGAccess& acc = pass.reads[pass.readCount++];
    acc.resource  = resource;
    acc.type      = FGAccessType::ShaderRead;
    acc.slot      = 0;

    if (!resource.IsBackbuffer())
    {
        GEN_ASSERT(resource.index < impl->resourceCount, "Resource index out of range");
        FGResource& res = impl->resources[resource.index];

        // Track last read for lifetime
        res.lastPassRead = m_passIndex;

        // Read-after-write dependency: this pass must execute after the writer
        AddDependency(pass, impl->lastWriter[resource.index]);
    }
}

// ━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━
// Section 4 — FrameGraphBuilder lifecycle
// ━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━

FrameGraphBuilder::~FrameGraphBuilder()
{
    Shutdown();
}

bool FrameGraphBuilder::Initialize(void* device, void* memory, void* swapchain)
{
    GEN_ASSERT(device    != nullptr, "FrameGraphBuilder: null device");
    GEN_ASSERT(memory    != nullptr, "FrameGraphBuilder: null memory");
    GEN_ASSERT(swapchain != nullptr, "FrameGraphBuilder: null swapchain");

    m_impl = new Impl();
    m_impl->device    = static_cast<VulkanDevice*>(device);
    m_impl->memory    = static_cast<VulkanMemory*>(memory);
    m_impl->swapchain = static_cast<VulkanSwapchain*>(swapchain);

    // Initialise lastWriter sentinel array
    for (u32 i = 0; i < kMaxFGResources; ++i)
    {
        m_impl->lastWriter[i] = kInvalidIndex;
    }

    GEN_LOG_INFO(Core::Log::Category::Renderer, "FrameGraph: initialized");
    return true;
}

void FrameGraphBuilder::Shutdown()
{
    if (m_impl == nullptr) { return; }

    // Destroy all pooled transient images for every frame slot.
    for (u32 frame = 0; frame < kMaxFramesInFlight; ++frame)
    {
        for (u32 i = 0; i < m_impl->poolSizes[frame]; ++i)
        {
            VulkanImage& img = m_impl->imagePools[frame][i].image;
            if (img.image != VK_NULL_HANDLE)
            {
                m_impl->memory->DestroyImage(img);
            }
        }
        m_impl->poolSizes[frame] = 0;
    }

    delete m_impl;
    m_impl = nullptr;

    GEN_LOG_INFO(Core::Log::Category::Renderer, "FrameGraph: shut down");
}

void FrameGraphBuilder::Reset(u32 frameIndex, void* primaryCmd, u32 imageIndex)
{
    GEN_ASSERT(m_impl != nullptr, "FrameGraphBuilder not initialized");

    m_impl->frameIndex = frameIndex;
    m_impl->primaryCmd = static_cast<VkCommandBuffer>(primaryCmd);
    m_impl->imageIndex = imageIndex;

    m_impl->passCount       = 0;
    m_impl->resourceCount   = 0;
    m_impl->sortedPassCount = 0;

    m_impl->backbufferLayout      = VK_IMAGE_LAYOUT_UNDEFINED;
    m_impl->lastBackbufferWriter  = kInvalidIndex;

    for (u32 i = 0; i < kMaxFGResources; ++i)
    {
        m_impl->lastWriter[i]        = kInvalidIndex;
        m_impl->resourceLayouts[i]   = VK_IMAGE_LAYOUT_UNDEFINED;
    }

    // Mark only this frame slot's pooled images as available.
    for (u32 i = 0; i < m_impl->poolSizes[frameIndex]; ++i)
    {
        m_impl->imagePools[frameIndex][i].inUse = false;
    }
}

// ━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━
// Section 5 — CreateTexture / AddPass
// ━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━

FGTextureId FrameGraphBuilder::CreateTexture(const FGTextureDesc& desc)
{
    GEN_ASSERT(m_impl != nullptr,                         "FrameGraphBuilder not initialized");
    GEN_ASSERT(m_impl->resourceCount < kMaxFGResources,   "kMaxFGResources exceeded");

    const u32 idx = m_impl->resourceCount++;
    FGResource& res = m_impl->resources[idx];
    res.desc           = desc;
    res.firstPassWrite = kInvalidIndex;
    res.lastPassRead   = 0;
    res.poolSlot       = kInvalidIndex;
    res.isBackbuffer   = false;

    return FGTextureId{ static_cast<u16>(idx) };
}

void* FrameGraphBuilder::GetTextureNativeImage(FGTextureId resource) const
{
    if (m_impl == nullptr)
    {
        return nullptr;
    }

    if (resource.IsBackbuffer())
    {
        return static_cast<void*>(m_impl->swapchain->GetImage(m_impl->imageIndex));
    }

    if (resource.index >= m_impl->resourceCount)
    {
        return nullptr;
    }

    const FGResource& res = m_impl->resources[resource.index];
    const u32 poolSize = m_impl->poolSizes[m_impl->frameIndex];
    if (res.poolSlot == kInvalidIndex || res.poolSlot >= poolSize)
    {
        return nullptr;
    }

    return static_cast<void*>(m_impl->imagePools[m_impl->frameIndex][res.poolSlot].image.image);
}

void* FrameGraphBuilder::GetTextureNativeImageView(FGTextureId resource) const
{
    if (m_impl == nullptr)
    {
        return nullptr;
    }

    if (resource.IsBackbuffer())
    {
        return static_cast<void*>(m_impl->swapchain->GetImageView(m_impl->imageIndex));
    }

    if (resource.index >= m_impl->resourceCount)
    {
        return nullptr;
    }

    const FGResource& res = m_impl->resources[resource.index];
    const u32 poolSize = m_impl->poolSizes[m_impl->frameIndex];
    if (res.poolSlot == kInvalidIndex || res.poolSlot >= poolSize)
    {
        return nullptr;
    }

    return static_cast<void*>(m_impl->imagePools[m_impl->frameIndex][res.poolSlot].image.view);
}

void FrameGraphBuilder::AddPass(const char* name, SetupFn setup)
{
    GEN_ASSERT(m_impl != nullptr,                     "FrameGraphBuilder not initialized");
    GEN_ASSERT(m_impl->passCount < kMaxFGPasses,      "kMaxFGPasses exceeded");
    GEN_ASSERT(name   != nullptr,                     "Pass name must not be null");
    GEN_ASSERT(setup,                                 "Pass setup lambda must not be null");

    const u32 passIdx = m_impl->passCount++;
    FGPass& pass = m_impl->passes[passIdx];

    pass.name       = name;
    pass.readCount  = 0;
    pass.writeCount = 0;
    pass.depCount   = 0;
    pass.culled     = false;
    pass.executed   = false;

    // Invoke setup lambda: collects resource accesses and returns the execute lambda.
    PassResources res(passIdx, static_cast<void*>(m_impl));
    pass.execute = setup(res);

    //GEN_LOG_DEBUG(Core::Log::Category::Renderer,
       // "FrameGraph: pass[%u] '%s' declared (%u reads, %u writes, %u deps)",
       // passIdx, name, pass.readCount, pass.writeCount, pass.depCount);
}

// ━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━
// Section 6 — Compile
// ━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━

void FrameGraphBuilder::Compile()
{
    GEN_ASSERT(m_impl != nullptr, "FrameGraphBuilder not initialized");
    Impl* impl = m_impl;
    FGPooledImage* imagePool = impl->imagePools[impl->frameIndex];
    u32&           poolSize  = impl->poolSizes[impl->frameIndex];

    const u32 passCount = impl->passCount;
    if (passCount == 0) { return; }

    // ── Step 1: Build in-degree + adjacency list from pass.deps ──────────────
    //
    // pass.deps[i] = "I depend on pass deps[i]"
    // So edge: deps[i] → me  (deps[i] must execute first)
    // In-degree of 'me' is incremented for each dependency.
    // Adjacency list: for each pass A, adjacent[A] = passes that depend on A.

    u32 inDegree[kMaxFGPasses] = {};
    u32 adjList[kMaxFGPasses][kMaxFGPasses];
    u32 adjCount[kMaxFGPasses] = {};

    for (u32 passIdx = 0; passIdx < passCount; ++passIdx)
    {
        const FGPass& pass = impl->passes[passIdx];
        for (u32 d = 0; d < pass.depCount; ++d)
        {
            const u32 depIdx = pass.deps[d];
            // Edge: depIdx → passIdx
            bool dup = false;
            for (u32 k = 0; k < adjCount[depIdx]; ++k)
            {
                if (adjList[depIdx][k] == passIdx) { dup = true; break; }
            }
            if (!dup)
            {
                adjList[depIdx][adjCount[depIdx]++] = passIdx;
                inDegree[passIdx]++;
            }
        }
    }

    // ── Step 2: Topological sort — Kahn's algorithm (FIFO preserves decl. order) ──

    u32 queue[kMaxFGPasses] = {};
    u32 qHead = 0;
    u32 qTail = 0;

    for (u32 i = 0; i < passCount; ++i)
    {
        if (!impl->passes[i].culled && inDegree[i] == 0)
        {
            queue[qTail++] = i;
        }
    }

    impl->sortedPassCount = 0;
    while (qHead < qTail)
    {
        const u32 cur = queue[qHead++];
        impl->sortedPasses[impl->sortedPassCount++] = cur;

        for (u32 j = 0; j < adjCount[cur]; ++j)
        {
            const u32 dep = adjList[cur][j];
            if (--inDegree[dep] == 0)
            {
                queue[qTail++] = dep;
            }
        }
    }

    if (impl->sortedPassCount != passCount)
    {
        GEN_LOG_ERROR(Core::Log::Category::Renderer,
            "FrameGraph: dependency cycle detected! Sorted %u / %u passes.",
            impl->sortedPassCount, passCount);
        // Fall back to declaration order to avoid a crash
        impl->sortedPassCount = passCount;
        for (u32 i = 0; i < passCount; ++i) { impl->sortedPasses[i] = i; }
    }

    // ── Step 3: Resource lifetime computation ─────────────────────────────────
    //
    // FGResource::firstPassWrite and ::lastPassRead are updated during AddPass()
    // via WriteColor/WriteDepth/ReadTexture.  The only remaining task here is to
    // ensure lastPassRead >= firstPassWrite for resources that are never read
    // (write-only, e.g. backbuffer outputs).  We set lastPassRead = firstPassWrite
    // so they still get a pool slot.

    for (u32 r = 0; r < impl->resourceCount; ++r)
    {
        FGResource& res = impl->resources[r];
        if (res.firstPassWrite != kInvalidIndex && res.lastPassRead < res.firstPassWrite)
        {
            res.lastPassRead = res.firstPassWrite;
        }
    }

    // ── Step 4: Allocate transient VkImages (with pool reuse / aliasing) ──────
    //
    // For each transient resource (non-backbuffer), find a pooled image slot
    // with matching format + dimensions that is not already assigned to a resource
    // whose lifetime overlaps with this one.
    //
    // This is classical interval scheduling: two resources can share a pool slot
    // if and only if their execution intervals [firstPassWrite, lastPassRead] do
    // not overlap.  Because we process resources in declaration order and the pool
    // free-list is first-fit, the aliasing is greedy (not optimal) but correct.

    for (u32 r = 0; r < impl->resourceCount; ++r)
    {
        FGResource& res = impl->resources[r];
        if (res.isBackbuffer) { continue; }

        const VkFormat vkFmt = FormatToVk(res.desc.format);
        const bool     depth = IsDepthFormat(vkFmt);

        const u32 w = (res.desc.width  > 0) ? res.desc.width  : impl->swapchain->Extent().width;
        const u32 h = (res.desc.height > 0) ? res.desc.height : impl->swapchain->Extent().height;

        // Try to find an existing pool entry:  same format/size AND not in use
        // In-use means a previously assigned resource whose lifetime overlaps this one.
        u32 foundSlot = kInvalidIndex;
        for (u32 p = 0; p < poolSize; ++p)
        {
            FGPooledImage& entry = imagePool[p];
            if (!entry.inUse                &&
                entry.vkFormat == vkFmt     &&
                entry.width    == w         &&
                entry.height   == h)
            {
                foundSlot = p;
                break;
            }
        }

        if (foundSlot == kInvalidIndex)
        {
            // Create a new pooled image
            GEN_ASSERT(poolSize < kMaxTransientPool, "kMaxTransientPool exceeded");
            foundSlot = poolSize++;

            FGPooledImage& entry = imagePool[foundSlot];
            entry.vkFormat = vkFmt;
            entry.width    = w;
            entry.height   = h;
            entry.inUse    = false;

            VkImageUsageFlags usageFlags =
                VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                VK_IMAGE_USAGE_TRANSFER_DST_BIT;

            if (depth)
            {
                usageFlags |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                              VK_IMAGE_USAGE_SAMPLED_BIT;
            }
            else
            {
                usageFlags |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                              VK_IMAGE_USAGE_SAMPLED_BIT;
            }

            entry.image = impl->memory->CreateImage({w, h, 1}, vkFmt, usageFlags);
            if (entry.image.image == VK_NULL_HANDLE)
            {
                GEN_LOG_ERROR(Core::Log::Category::Renderer,
                    "FrameGraph: failed to create transient image (slot %u, %ux%u)",
                    foundSlot, w, h);
                continue;
            }

            // Create image view
            const VkImageAspectFlags aspect =
                depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
            entry.image.view = impl->memory->CreateImageView(
                entry.image.image, vkFmt, aspect);

            if (entry.image.view == VK_NULL_HANDLE)
            {
                GEN_LOG_ERROR(Core::Log::Category::Renderer,
                    "FrameGraph: failed to create transient image view (slot %u)", foundSlot);
                impl->memory->DestroyImage(entry.image);
                continue;
            }

            GEN_LOG_DEBUG(Core::Log::Category::Renderer,
                "FrameGraph: new pool entry %u — %ux%u fmt=%u",
                foundSlot, w, h, static_cast<u32>(vkFmt));
        }

        imagePool[foundSlot].inUse = true;
        res.poolSlot = foundSlot;

       // GEN_LOG_DEBUG(Core::Log::Category::Renderer,
       //     "FrameGraph: resource[%u] '%s' → pool slot %u (aliasing=%s)",
       //     r, res.desc.debugName ? res.desc.debugName : "?",
       //     foundSlot, impl->imagePool[foundSlot].inUse ? "no" : "yes");
    }

    //GEN_LOG_DEBUG(Core::Log::Category::Renderer,
     //   "FrameGraph: compile complete — %u passes, %u resources, %u pool slots",
    //  passCount, impl->resourceCount, impl->poolSize);
}

// ━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━
// Section 7 — Execute
// ━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━

void FrameGraphBuilder::Execute()
{
    GEN_ASSERT(m_impl != nullptr, "FrameGraphBuilder not initialized");
    Impl*           impl = m_impl;
    VkCommandBuffer cmd  = impl->primaryCmd;
    FGPooledImage*  imagePool = impl->imagePools[impl->frameIndex];

    for (u32 order = 0; order < impl->sortedPassCount; ++order)
    {
        const u32 passIdx  = impl->sortedPasses[order];
        FGPass&   pass     = impl->passes[passIdx];

        if (pass.culled) { continue; }

       // GEN_LOG_DEBUG(Core::Log::Category::Renderer,
       //     "FrameGraph: execute pass[%u] '%s'", passIdx, pass.name);

        // ── Pre-pass barrier: reads ────────────────────────────────────────────
        //
        // Transition each read resource → SHADER_READ_ONLY_OPTIMAL before
        // starting the render pass.

        for (u32 r = 0; r < pass.readCount; ++r)
        {
            const FGAccess& acc = pass.reads[r];
            if (acc.resource.IsBackbuffer()) { continue; }

            const u32   rIdx = acc.resource.index;
            FGResource& res  = impl->resources[rIdx];
            if (res.poolSlot == kInvalidIndex) { continue; }

            FGPooledImage& pool = imagePool[res.poolSlot];
            TransitionTo(cmd, pool.image.image,
                         impl->resourceLayouts[rIdx],
                         VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                         IsDepthFormat(pool.vkFormat));
        }

        // ── Pre-pass barrier: writes — gather attachment info ─────────────────
        //
        // Each write resource is transitioned to the correct attachment layout.
        // Attachment info structs are accumulated for vkCmdBeginRendering.

        VkRenderingAttachmentInfo colorAttachments[8] = {};
        u32                       colorAttachmentCount = 0;
        VkRenderingAttachmentInfo depthAttachment      = {};
        bool                      hasDepth             = false;

        for (u32 w = 0; w < pass.writeCount; ++w)
        {
            const FGAccess& acc = pass.writes[w];

            if (acc.resource.IsBackbuffer())
            {
                // Transition backbuffer if needed
                VkImage       bbImage  = impl->swapchain->GetImage(impl->imageIndex);
                VkImageLayout target   = (acc.type == FGAccessType::DepthWrite)
                                         ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
                                         : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

                TransitionTo(cmd, bbImage, impl->backbufferLayout, target, false);

                // Determine load op — CLEAR for the first write, LOAD for subsequent.
                // We can tell by checking if backbufferLayout was UNDEFINED before
                // TransitionTo() changed it; instead, check if this is the first time
                // any pass writes the backbuffer during Execute() by whether
                // sortedPassCount order is 0 for the write.
                //
                // Simpler heuristic: if any earlier pass in the execution list also
                // had a write to the backbuffer, use LOAD.  We track this via a flag.
                bool wasWrittenBefore = false;
                for (u32 prev = 0; prev < order; ++prev)
                {
                    const FGPass& prevPass = impl->passes[impl->sortedPasses[prev]];
                    for (u32 pw = 0; pw < prevPass.writeCount; ++pw)
                    {
                        if (prevPass.writes[pw].resource.IsBackbuffer())
                        {
                            wasWrittenBefore = true;
                            break;
                        }
                    }
                    if (wasWrittenBefore) { break; }
                }

                if (acc.type == FGAccessType::ColorWrite)
                {
                    GEN_ASSERT(acc.slot < 8, "Color slot out of range");
                    VkRenderingAttachmentInfo& attach = colorAttachments[acc.slot];
                    attach.sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                    attach.imageView   = impl->swapchain->GetImageView(impl->imageIndex);
                    attach.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                    attach.loadOp      = wasWrittenBefore
                                          ? VK_ATTACHMENT_LOAD_OP_LOAD
                                          : VK_ATTACHMENT_LOAD_OP_CLEAR;
                    attach.storeOp     = VK_ATTACHMENT_STORE_OP_STORE;
                    attach.clearValue.color = {{0.02f, 0.02f, 0.04f, 1.0f}};  // Dark near-black

                    if (acc.slot + 1 > colorAttachmentCount)
                    {
                        colorAttachmentCount = acc.slot + 1;
                    }
                }
            }
            else
            {
                const u32      rIdx = acc.resource.index;
                FGResource&    res  = impl->resources[rIdx];
                if (res.poolSlot == kInvalidIndex) { continue; }

                FGPooledImage& pool   = imagePool[res.poolSlot];
                const bool     depth  = IsDepthFormat(pool.vkFormat);

                VkImageLayout target = depth
                    ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
                    : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

                TransitionTo(cmd, pool.image.image,
                             impl->resourceLayouts[rIdx],
                             target, depth);

                if (acc.type == FGAccessType::ColorWrite)
                {
                    GEN_ASSERT(acc.slot < 8, "Color slot out of range");
                    VkRenderingAttachmentInfo& attach = colorAttachments[acc.slot];
                    attach.sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                    attach.imageView   = pool.image.view;
                    attach.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                    attach.loadOp      = (impl->resourceLayouts[rIdx] ==
                                          VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL &&
                                          res.firstPassWrite != passIdx)
                                          ? VK_ATTACHMENT_LOAD_OP_LOAD
                                          : VK_ATTACHMENT_LOAD_OP_CLEAR;
                    attach.storeOp     = VK_ATTACHMENT_STORE_OP_STORE;
                    attach.clearValue.color = {{0.0f, 0.0f, 0.0f, 1.0f}};

                    if (acc.slot + 1 > colorAttachmentCount)
                    {
                        colorAttachmentCount = acc.slot + 1;
                    }
                }
                else if (acc.type == FGAccessType::DepthWrite)
                {
                    depthAttachment.sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
                    depthAttachment.imageView   = pool.image.view;
                    depthAttachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
                    depthAttachment.loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR;
                    depthAttachment.storeOp     = VK_ATTACHMENT_STORE_OP_STORE;
                    depthAttachment.clearValue.depthStencil = {1.0f, 0};
                    hasDepth = true;
                }
            }
        }

        // ── Begin dynamic rendering ────────────────────────────────────────────

        const bool hasColorWrites = (colorAttachmentCount > 0);

        if (hasColorWrites || hasDepth)
        {
            VkRenderingInfo renderInfo{};
            renderInfo.sType             = VK_STRUCTURE_TYPE_RENDERING_INFO;
            renderInfo.renderArea.offset = {0, 0};
            renderInfo.renderArea.extent = impl->swapchain->Extent();
            renderInfo.layerCount        = 1;

            if (hasColorWrites)
            {
                renderInfo.colorAttachmentCount = colorAttachmentCount;
                renderInfo.pColorAttachments    = colorAttachments;
            }
            if (hasDepth)
            {
                renderInfo.pDepthAttachment = &depthAttachment;
            }

            vkCmdBeginRendering(cmd, &renderInfo);

            // Dynamic viewport + scissor (full swapchain extent)
            VkViewport viewport{};
            viewport.x        = 0.0f;
            viewport.y        = 0.0f;
            viewport.width    = static_cast<f32>(impl->swapchain->Extent().width);
            viewport.height   = static_cast<f32>(impl->swapchain->Extent().height);
            viewport.minDepth = 0.0f;
            viewport.maxDepth = 1.0f;
            vkCmdSetViewport(cmd, 0, 1, &viewport);

            VkRect2D scissor{};
            scissor.offset = {0, 0};
            scissor.extent = impl->swapchain->Extent();
            vkCmdSetScissor(cmd, 0, 1, &scissor);
        }

        // ── Execute pass lambda ────────────────────────────────────────────────

        if (pass.execute)
        {
            CommandList cmdList(static_cast<void*>(cmd));
            pass.execute(cmdList);
        }

        // ── End dynamic rendering ──────────────────────────────────────────────

        if (hasColorWrites || hasDepth)
        {
            vkCmdEndRendering(cmd);
        }

        pass.executed = true;

    } // end pass loop

    // ── Transition backbuffer → PRESENT_SRC_KHR ───────────────────────────────
    //
    // If any pass wrote to the backbuffer, we need a final barrier so the
    // presentation engine can read it.

    if (impl->backbufferLayout != VK_IMAGE_LAYOUT_UNDEFINED &&
        impl->backbufferLayout != VK_IMAGE_LAYOUT_PRESENT_SRC_KHR)
    {
        VkImage bbImage = impl->swapchain->GetImage(impl->imageIndex);
        TransitionTo(cmd, bbImage, impl->backbufferLayout,
                     VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, false);
    }

    // ── No backbuffer write at all — clear screen as a safe fallback ──────────
    //
    // If no pass declared a write to the backbuffer, do a minimal clear so
    // the validation layers don't complain about UNDEFINED layout at present.

    if (impl->backbufferLayout == VK_IMAGE_LAYOUT_UNDEFINED)
    {
        VkImage bbImage = impl->swapchain->GetImage(impl->imageIndex);

        TransitionTo(cmd, bbImage, impl->backbufferLayout,
                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, false);

        VkRenderingAttachmentInfo clearAttach{};
        clearAttach.sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        clearAttach.imageView   = impl->swapchain->GetImageView(impl->imageIndex);
        clearAttach.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        clearAttach.loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR;
        clearAttach.storeOp     = VK_ATTACHMENT_STORE_OP_STORE;
        clearAttach.clearValue.color = {{0.02f, 0.02f, 0.04f, 1.0f}};

        VkRenderingInfo clearInfo{};
        clearInfo.sType                = VK_STRUCTURE_TYPE_RENDERING_INFO;
        clearInfo.renderArea.offset    = {0, 0};
        clearInfo.renderArea.extent    = impl->swapchain->Extent();
        clearInfo.layerCount           = 1;
        clearInfo.colorAttachmentCount = 1;
        clearInfo.pColorAttachments    = &clearAttach;

        vkCmdBeginRendering(cmd, &clearInfo);
        vkCmdEndRendering(cmd);

        TransitionTo(cmd, bbImage, impl->backbufferLayout,
                     VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, false);
    }
}

} // namespace Genesis::Render
