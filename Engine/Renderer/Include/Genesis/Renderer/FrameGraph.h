#pragma once

/// @file FrameGraph.h
/// @brief Declarative render pass and transient resource management — Phase 9.
///
/// The frame graph replaces ad-hoc barrier management with a structured,
/// declarative API.  Each frame:
///   1. **Declare** render passes and their resource read/write accesses.
///   2. **Compile** the graph: topological sort, pass culling, resource lifetime
///      analysis, barrier schedule generation, transient resource allocation.
///   3. **Execute** passes in compiled order; barriers and layout transitions are
///      auto-inserted at pass boundaries.
///
/// Usage:
/// @code
///   // In BeginFrame():  builder.Reset(frameIndex, cmd, imageIndex);
///
///   // Between BeginFrame / EndFrame:
///   auto hdrTex = builder.CreateTexture({.width=w, .height=h, .format=Format::R16G16B16A16_Sfloat});
///
///   builder.AddPass("OpaquePass", [&](PassResources& res) {
///       res.WriteColor(0, hdrTex);
///       res.WriteDepth(depthTex);
///       return [](CommandList& cmd) {
///           // Record draw calls via cmd.GetNativeCommandBuffer()
///       };
///   });
///
///   builder.AddPass("PostProcessPass", [&](PassResources& res) {
///       res.ReadTexture(hdrTex);
///       res.WriteColor(0, res.GetBackbuffer());
///       return [](CommandList& cmd) { /* ... */ };
///   });
///
///   // In EndFrame():  builder.Compile();  builder.Execute();
/// @endcode
///
/// Rules:
///   - Pass lambdas must NOT call vkCmdPipelineBarrier directly.
///   - Pass lambdas must NOT begin/end dynamic rendering.
///   - All barriers, transitions, and dynamic rendering are managed by Execute().

#include <Genesis/Core/Types.h>
#include <Genesis/Renderer/RHI.h>
#include <functional>

namespace Genesis::Render
{

// ── Constants ────────────────────────────────────────────────────────────────

/// @brief Maximum number of render passes declared per frame.
static constexpr u32 kMaxFGPasses = 64;

/// @brief Maximum number of transient texture resources declared per frame.
static constexpr u32 kMaxFGResources = 128;

// ── FGTextureId ───────────────────────────────────────────────────────────────

/// @brief Opaque handle to a frame graph managed texture resource.
///
/// Returned by FrameGraphBuilder::CreateTexture().  Pass to PassResources
/// read/write methods to declare resource access within a pass.
///
/// Special sentinel values:
///   - Default-constructed (IsValid()==false): no resource.
///   - kFGBackbuffer: the swapchain backbuffer (returned by GetBackbuffer()).
struct FGTextureId
{
    static constexpr u16 kInvalidSentinel    = 0xFFFF;
    static constexpr u16 kBackbufferSentinel = 0xFFFE;

    u16 index = kInvalidSentinel;

    [[nodiscard]] bool IsValid()      const { return index != kInvalidSentinel; }
    [[nodiscard]] bool IsBackbuffer() const { return index == kBackbufferSentinel; }

    bool operator==(const FGTextureId&) const = default;
};

/// @brief Sentinel handle representing the swapchain backbuffer.
inline constexpr FGTextureId kFGBackbuffer{ FGTextureId::kBackbufferSentinel };

// ── FGTextureDesc ────────────────────────────────────────────────────────────

/// @brief Description for a transient (single-frame lifetime) texture resource.
///
/// Pass to FrameGraphBuilder::CreateTexture() to declare a transient texture.
/// The frame graph allocates a physical VkImage during Compile() — possibly
/// reusing a pooled image from a previous frame (memory aliasing).
///
/// @note Set width/height to 0 to inherit swapchain dimensions.
struct FGTextureDesc
{
    u32         width     = 0;           ///< Width in pixels  (0 = swapchain width).
    u32         height    = 0;           ///< Height in pixels (0 = swapchain height).
    Format      format    = Format::Undefined;
    const char* debugName = nullptr;     ///< Optional label for GPU debug tools.
};

// ── CommandList ──────────────────────────────────────────────────────────────

/// @brief Command recording handle provided to pass execute lambdas.
///
/// Wraps the underlying VkCommandBuffer (opaque in the public header).  Pass
/// execute lambdas receive a CommandList and record draw/dispatch commands.
///
/// @warning Do NOT insert manual pipeline barriers or call vkCmdBeginRendering
///          from within an execute lambda.  The frame graph manages all
///          synchronization and dynamic rendering begin/end automatically.
class CommandList
{
public:
    explicit CommandList(void* nativeCmdBuffer) : m_native(nativeCmdBuffer) {}

    /// @brief Returns the native VkCommandBuffer for direct Vulkan API calls.
    ///
    /// Required until higher-level draw abstractions exist.  The returned value
    /// is a @c VkCommandBuffer; cast with @c static_cast<VkCommandBuffer>().
    [[nodiscard]] void* GetNativeCommandBuffer() const { return m_native; }

private:
    void* m_native = nullptr;
};

// ── PassResources ─────────────────────────────────────────────────────────────

/// @brief Resource access declaration context provided to pass setup lambdas.
///
/// The frame graph compiler inspects these declarations to:
///   - Build the DAG of pass dependencies (execution ordering).
///   - Compute per-resource lifetimes (creation / destruction points).
///   - Schedule Vulkan image memory barriers at pass boundaries.
///   - Determine load operations (CLEAR vs LOAD) for attachments.
///
/// Call WriteColor, WriteDepth, and ReadTexture during the setup phase only.
/// Do not call them from within the execute lambda.
class PassResources
{
public:
    /// @brief Declares this pass writes to a color attachment at @p slot.
    ///
    /// If this is the first write to @p resource in the graph, CLEAR is used.
    /// If @p resource was previously written by another pass, LOAD is used so
    /// the prior contents are preserved.
    ///
    /// @param slot     Color attachment index (0-7).
    /// @param resource Handle from CreateTexture() or GetBackbuffer().
    void WriteColor(u32 slot, FGTextureId resource);

    /// @brief Declares this pass writes to the depth/stencil attachment.
    /// @param resource Handle from CreateTexture() (depth/stencil format).
    void WriteDepth(FGTextureId resource);

    /// @brief Declares this pass reads @p resource as a sampled texture.
    ///
    /// The frame graph inserts a barrier that transitions the image
    /// from its write layout to VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
    /// before the pass executes.
    ///
    /// @param resource Handle from CreateTexture().
    void ReadTexture(FGTextureId resource);

    /// @brief Returns the special handle for the current swapchain backbuffer.
    [[nodiscard]] FGTextureId GetBackbuffer() const { return kFGBackbuffer; }

    // ── Construction (internal) ──────────────────────────────────────────────

    /// @private  Constructed by FrameGraphBuilder — not for external use.
    PassResources(u32 passIndex, void* graphImpl)
        : m_passIndex(passIndex), m_impl(graphImpl) {}

private:
    u32   m_passIndex = 0;
    void* m_impl      = nullptr;   ///< Actually FrameGraphImpl*, opaque in public header.

    friend class FrameGraphBuilder;
};

// ── FrameGraphBuilder ────────────────────────────────────────────────────────

/// @brief Per-frame frame graph declaration and execution interface.
///
/// Lifecycle (called by Renderer each frame):
///   1. Initialize() — once at startup.
///   2. Reset()      — at BeginFrame, clears previous frame's declarations.
///   3. CreateTexture() / AddPass() — declare resources and passes.
///   4. Compile()    — sort, cull, schedule barriers, allocate transient images.
///   5. Execute()    — record all passes with auto barriers into the command buffer.
///   6. Shutdown()   — once at shutdown, destroys pooled VkImages.
class FrameGraphBuilder
{
public:
    /// @brief Type-erased execute callback returned by a pass setup lambda.
    using ExecuteFn = std::function<void(CommandList&)>;

    /// @brief Pass setup callback: declares resource accesses, returns execute callback.
    using SetupFn = std::function<ExecuteFn(PassResources&)>;

    FrameGraphBuilder() = default;
    ~FrameGraphBuilder();

    FrameGraphBuilder(const FrameGraphBuilder&)            = delete;
    FrameGraphBuilder& operator=(const FrameGraphBuilder&) = delete;

    // PassResources needs access to FrameGraphBuilder::Impl to record
    // resource accesses during the setup lambda.
    friend class PassResources;

    // ── Lifecycle ────────────────────────────────────────────────────────────

    /// @brief Initializes the frame graph backend references.
    ///        Must be called once before any other method.
    /// @param device    Vulkan device (opaque to public header — void*).
    /// @param memory    GPU memory allocator (opaque — void*).
    /// @param swapchain Swapchain for backbuffer image / extent queries (opaque — void*).
    /// @return true on success.
    [[nodiscard]] bool Initialize(void* device, void* memory, void* swapchain);

    /// @brief Destroys the frame graph and all pooled transient VkImages.
    void Shutdown();

    // ── Per-frame API ────────────────────────────────────────────────────────

    /// @brief Resets internal state for a new frame.  Must be called before
    ///        declaring any passes for the frame.
    ///
    /// @param frameIndex   Current frame-in-flight index (0..kMaxFramesInFlight-1).
    /// @param primaryCmd   Primary VkCommandBuffer for this frame (void* = VkCommandBuffer).
    /// @param imageIndex   Swapchain image index acquired for this frame.
    void Reset(u32 frameIndex, void* primaryCmd, u32 imageIndex);

    /// @brief Creates a transient texture resource.
    ///
    /// The returned handle is valid until the next call to Reset().
    /// The physical VkImage is allocated (or reused from pool) during Compile().
    ///
    /// @param desc  Width, height, format, and optional debug name.
    /// @return Opaque handle to pass to PassResources::WriteColor / ReadTexture.
    [[nodiscard]] FGTextureId CreateTexture(const FGTextureDesc& desc);

    /// @brief Returns the swapchain backbuffer handle for the current frame.
    [[nodiscard]] FGTextureId GetBackbuffer() const { return kFGBackbuffer; }

    /// @brief Returns the native VkImage for a texture handle as an opaque pointer.
    ///
    /// Valid after Compile() and during Execute() for textures declared in the
    /// current frame. Returns nullptr if the handle is invalid.
    [[nodiscard]] void* GetTextureNativeImage(FGTextureId resource) const;

    /// @brief Returns the native VkImageView for a texture handle as an opaque pointer.
    ///
    /// Valid after Compile() and during Execute() for textures declared in the
    /// current frame. Returns nullptr if the handle is invalid.
    [[nodiscard]] void* GetTextureNativeImageView(FGTextureId resource) const;

    /// @brief Declares a render pass.
    ///
    /// @p setup is invoked immediately to collect resource access declarations.
    /// The execute callback returned by @p setup is stored for Execute().
    ///
    /// @param name   Debug name shown in GPU profilers.
    /// @param setup  Lambda: `[&](PassResources& res) -> ExecuteFn { ... }`.
    void AddPass(const char* name, SetupFn setup);

    /// @brief Compiles the declared passes.
    ///
    /// Steps performed:
    ///   1. Build dependency DAG from write→read and write→write edges.
    ///   2. Topological sort (Kahn's algorithm, FIFO queue preserves decl. order).
    ///   3. Pass culling: unused passes are marked but kept in the execution list.
    ///   4. Resource lifetime computation (first write → last read pass indices).
    ///   5. Transient VkImage allocation from pool (same-format/size images with
    ///      non-overlapping lifetimes share pool slots — memory aliasing).
    ///   6. Barrier schedule is computed lazily during Execute().
    void Compile();

    /// @brief Executes all compiled passes in topological order.
    ///
    /// For each pass:
    ///   - Pre-pass barrier batch transitions read resources to SHADER_READ_ONLY_OPTIMAL.
    ///   - Write resources are transitioned to COLOR/DEPTH_ATTACHMENT_OPTIMAL.
    ///   - vkCmdBeginRendering is called with the appropriate attachments.
    ///   - The pass execute lambda is invoked.
    ///   - vkCmdEndRendering is called.
    ///
    /// After all passes, the backbuffer is transitioned to PRESENT_SRC_KHR.
    void Execute();

private:
    struct Impl;       ///< Defined in FrameGraph.cpp — hides all Vulkan types.
    Impl* m_impl = nullptr;
};

} // namespace Genesis::Render
