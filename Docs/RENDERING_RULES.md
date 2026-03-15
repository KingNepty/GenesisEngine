# Genesis Engine — Rendering & Vulkan Architecture

> Version: 1.0.0  
> Status: Foundation Design  
> Last Updated: 2026-02-28

---

## 1. Renderer Abstraction — RHI Layer

Genesis uses a **Render Hardware Interface (RHI)** to abstract GPU operations. The public renderer API exposes zero Vulkan types. This allows:
- Clean engine/renderer boundary.
- Future API backends (though Vulkan is the sole target).
- Testability via mock/null renderer.

### 1.1 RHI Type Hierarchy

```
Public API (Engine/Renderer/Include/Genesis/Renderer/)
├── Renderer.h          — Top-level interface: Init, BeginFrame, Render, EndFrame, Present
├── RHI.h               — Enums: Format, BufferUsage, TextureUsage, ShaderStage, etc.
├── RHIResources.h      — Opaque handles: GPUBufferHandle, TextureHandle, PipelineHandle
├── FrameGraph.h         — Render pass declaration, resource declaration, graph compilation
├── ShaderSystem.h       — Shader module loading, reflection data access
├── MaterialSystem.h     — Material definition, parameter binding
└── MeshSystem.h         — Vertex/index buffer management, mesh handle

Private Implementation (Engine/Renderer/Private/Vulkan/)
├── VulkanDevice.h/.cpp         — Instance, physical device, logical device, queues
├── VulkanSwapchain.h/.cpp      — Swapchain creation, resize, image acquisition
├── VulkanPipeline.h/.cpp       — Graphics/compute pipeline creation, caching
├── VulkanDescriptors.h/.cpp    — Descriptor pool/set/layout management
├── VulkanCommands.h/.cpp       — Command pool/buffer allocation, recording
├── VulkanMemory.h/.cpp         — VMA integration, buffer/image allocation
├── VulkanSync.h/.cpp           — Fences, semaphores, timeline semaphores
└── VulkanBarrier.h/.cpp        — Pipeline barrier helpers, layout transitions
```

### 1.2 Opaque Handle Model

```cpp
// All GPU resources are accessed through type-safe handles
// Handles are 64-bit: 32-bit index + 32-bit generation
struct GPUBufferHandle  { u32 index; u32 generation; };
struct TextureHandle    { u32 index; u32 generation; };
struct ShaderHandle     { u32 index; u32 generation; };
struct PipelineHandle   { u32 index; u32 generation; };
struct RenderPassHandle { u32 index; u32 generation; };

// The Renderer owns all actual Vulkan objects in internal pools.
// External code only holds handles. Never VkBuffer, VkImage, etc.
```

---

## 2. Frame Graph Architecture

### 2.1 Concept

The frame graph is a **declarative render pass system**. Each frame:
1. **Declare** render passes and their resource inputs/outputs.
2. **Compile** the graph: determine execution order, insert barriers, allocate transient resources.
3. **Execute** passes in order, recording Vulkan commands.

This approach:
- Automatically handles resource transitions (image layout, access flags).
- Enables transient resource aliasing (memory reuse for non-overlapping lifetimes).
- Makes render pipeline self-documenting.
- Allows pass culling (unused passes auto-removed).

### 2.2 API Design

```cpp
// Step 1: Declare passes (each frame)
void BuildFrameGraph(FrameGraphBuilder& builder, const RenderList& renderList)
{
    // Shadow pass
    auto shadowMap = builder.CreateTexture({
        .width = 2048, .height = 2048,
        .format = Format::D32_Float,
        .usage = TextureUsage::DepthAttachment | TextureUsage::Sampled,
    });
    
    builder.AddPass("ShadowPass", [&](PassResources& res) {
        res.WriteDepth(shadowMap);
        return [=](CommandList& cmd, const PassResources& r) {
            // Record shadow draw calls
            cmd.BindPipeline(shadowPipeline);
            for (const auto& draw : renderList.shadowCasters) {
                cmd.DrawIndexed(draw);
            }
        };
    });
    
    // GBuffer pass
    auto albedo = builder.CreateTexture({...});
    auto normal = builder.CreateTexture({...});
    auto depth  = builder.CreateTexture({...});
    
    builder.AddPass("GBufferPass", [&](PassResources& res) {
        res.WriteColor(0, albedo);
        res.WriteColor(1, normal);
        res.WriteDepth(depth);
        return [=](CommandList& cmd, const PassResources& r) {
            // Record GBuffer draw calls
        };
    });
    
    // Lighting pass
    auto hdrTarget = builder.CreateTexture({...});
    
    builder.AddPass("LightingPass", [&](PassResources& res) {
        res.ReadTexture(albedo);
        res.ReadTexture(normal);
        res.ReadTexture(depth);
        res.ReadTexture(shadowMap);
        res.WriteColor(0, hdrTarget);
        return [=](CommandList& cmd, const PassResources& r) {
            // Full-screen lighting dispatch
        };
    });
    
    // Tonemap + present
    builder.AddPass("TonemapPass", [&](PassResources& res) {
        res.ReadTexture(hdrTarget);
        res.WriteColor(0, builder.GetBackbuffer());
        return [=](CommandList& cmd, const PassResources& r) {
            // Tonemap + output
        };
    });
}
```

### 2.3 Compilation Phase

```
Input: DAG of passes with resource read/write declarations

Compiler performs:
1. Topological sort → execution order
2. Reference counting → cull unused passes
3. Lifetime analysis → determine resource creation/destruction points
4. Barrier insertion → VkImageMemoryBarrier2 / VkBufferMemoryBarrier2
5. Memory aliasing → transient resources share VkDeviceMemory
6. Render pass merging → adjacent compatible passes become subpasses (optional)

Output: Linear array of PassExecution descriptors
```

### 2.4 Resource Lifetime

```
Frame N:
  ShadowPass:   shadowMap [CREATE ──── WRITE ────┐
  GBufferPass:  albedo    [CREATE ──── WRITE ─────┤
                normal    [CREATE ──── WRITE ─────┤
                depth     [CREATE ──── WRITE ─────┤
  LightingPass:           READ ──── READ ──── READ│── hdrTarget [CREATE ── WRITE ──┐
  TonemapPass:                                     READ ── WRITE backbuffer        │
                                                   [shadowMap DESTROYED]            │
                                                   [albedo DESTROYED]               │
                                                   [normal DESTROYED]               │
                                                   [depth DESTROYED]                │
                                                   [hdrTarget DESTROYED]────────────┘
```

Transient resources (shadowMap, albedo, normal, depth, hdrTarget) are allocated from a transient heap and reuse memory across non-overlapping lifetimes.

---

## 3. Command Buffer Lifecycle

### 3.1 Per-Frame Command Buffer Pool

```
Frame 0                    Frame 1                    Frame 2
┌─────────────────┐       ┌─────────────────┐       ┌─────────────────┐
│ CmdPool[0]      │       │ CmdPool[1]      │       │ CmdPool[2]      │
│ ├─ Primary CB   │       │ ├─ Primary CB   │       │ ├─ Primary CB   │
│ ├─ Secondary[0] │       │ ├─ Secondary[0] │       │ ├─ Secondary[0] │
│ ├─ Secondary[1] │       │ ├─ Secondary[1] │       │ ├─ Secondary[1] │
│ └─ Secondary[N] │       │ └─ Secondary[N] │       │ └─ Secondary[N] │
└─────────────────┘       └─────────────────┘       └─────────────────┘
        │                                                    │
        └──── GPU executing ─────────────────────────────────┘
                              CPU recording Frame 1
```

- **3 command pools** (one per frame in flight).
- Each pool has **1 primary command buffer** for submission.
- **N secondary command buffers** for parallel render pass recording.
- Pool is **reset** (not freed) when frame fence signals.

### 3.2 Recording Strategy

```
Main Thread:
1. Acquire swapchain image
2. Wait for frame N-2 fence (ensure CmdPool[frameIndex] is free)
3. Reset CmdPool[frameIndex]
4. For each frame graph pass:
   a. Allocate or reuse secondary command buffer from pool
   b. Record pass commands (can be parallelized via JobSystem)
5. Record primary command buffer:
   - Begin
   - For each pass: ExecuteCommands(secondaryCB)
   - End
6. Submit primary CB to graphics queue
7. Present
```

### 3.3 Parallel Recording

```
Pass 0 (ShadowPass)    → Worker Thread 0 records Secondary CB 0
Pass 1 (GBufferPass)   → Worker Thread 1 records Secondary CB 1
Pass 2 (LightingPass)  → Worker Thread 2 records Secondary CB 2
Pass 3 (TonemapPass)   → Main thread records Secondary CB 3

[Barrier: all workers complete]

Main Thread: Record primary CB, execute secondary CBs in order, submit
```

Each worker thread has its own command pool to avoid synchronization.

---

## 4. Synchronization Strategy

### 4.1 Frame Synchronization

```
                Frame 0          Frame 1          Frame 2
CPU:    [Record & Submit] [Record & Submit] [Record & Submit]
GPU:            [────Execute────] [────Execute────] [────Execute────]

Synchronization:
  imageAvailable[i]: Semaphore signaled when swapchain image acquired
  renderFinished[i]: Semaphore signaled when GPU finishes rendering
  inFlightFence[i]:  Fence signaled when GPU completes frame i

Submit:
  Wait:   imageAvailable[frameIndex]     (semaphore)
  Signal: renderFinished[frameIndex]     (semaphore)
  Fence:  inFlightFence[frameIndex]      (CPU wait at frame start)

Present:
  Wait:   renderFinished[frameIndex]     (semaphore)
```

### 4.2 Resource Upload Synchronization

```
Transfer Queue                    Graphics Queue
┌──────────────┐                 ┌──────────────┐
│ Upload buf → │ transferDone    │ Wait for     │
│ staging →    │───semaphore───→ │ transferDone │
│ GPU memory   │                 │ then use     │
└──────────────┘                 └──────────────┘
```

- **Staging buffers** are persistent mapped (host-visible).
- **Transfer queue** is separate from graphics queue (async DMA).
- **Timeline semaphores** for fine-grained transfer→graphics dependency.

### 4.3 Barrier Strategy

All barriers are auto-generated by the frame graph compiler:

```cpp
// Frame graph automatically inserts this between passes:
VkImageMemoryBarrier2 barrier{
    .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
    .srcStageMask  = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
    .srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
    .dstStageMask  = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
    .dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
    .oldLayout     = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
    .newLayout     = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
    .image         = albedoImage,
    .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1},
};
```

**Rules:**
- Never manually insert barriers in pass recording code.
- Frame graph + barrier manager handles all transitions.
- Use `VK_KHR_synchronization2` (Vulkan 1.3) for cleaner barrier API.

---

## 5. Resource Management

### 5.1 GPU Memory (VMA Integration)

```
VulkanMemoryAllocator (VMA)
├── Device-Local Pool          — GPU textures, vertex/index buffers
├── Host-Visible Pool          — Staging buffers, uniform buffers
├── Host-Visible-Coherent Pool — Per-frame upload buffers (persistent mapped)
└── Transient Pool             — Frame graph transient resources (aliased)
```

**Rules:**
- **All GPU allocations through VMA.** No raw `vkAllocateMemory`.
- **Staging buffers** are double or triple buffered, persistently mapped.
- **Per-frame uniform data** uses persistent mapped coherent memory. No explicit flush.
- **Large textures** streamed via transfer queue with mip-by-mip upload.

### 5.2 Buffer Management

```cpp
// Buffer creation through Renderer API (opaque)
struct BufferDesc
{
    usize           size;
    BufferUsage     usage;      // Vertex, Index, Uniform, Storage, Staging
    MemoryLocation  location;   // DeviceLocal, HostVisible, HostCoherent
    StringView      debugName;
};

[[nodiscard]] GPUBufferHandle CreateBuffer(const BufferDesc& desc);
void DestroyBuffer(GPUBufferHandle handle);

// Deferred destruction: buffers used by in-flight frames are queued for
// deletion after their frame fence signals.
```

### 5.3 Deferred Deletion Queue

```
Frame N submits to GPU, then CPU moves to Frame N+1.
Frame N's resources can't be destroyed until GPU finishes Frame N.

DeletionQueue:
  Frame 0: [Buffer A, Image B, Pipeline C]
  Frame 1: [Buffer D]
  Frame 2: [Image E, Image F]

When Frame 0 fence signals → delete all Frame 0 entries.
```

This ensures NO resource is destroyed while the GPU is reading it.

---

## 6. Descriptor Management Strategy

### 6.1 Bindless Architecture

Genesis uses a **bindless descriptor model**:

```
One global descriptor set per frame containing ALL textures and buffers:

Set 0 (Global, per-frame):
  Binding 0: uniform buffer (global data: camera, time, etc.)
  Binding 1: storage buffer array (transforms)
  Binding 2: sampled image array (all textures — bindless)
  Binding 3: sampler array (all samplers)
  Binding 4: storage buffer array (material data)

Set 1 (Per-pass, rarely changed):
  Binding 0: pass-specific uniform (shadow matrices, light data)

No per-material descriptor sets. Materials are indices into the bindless arrays.
```

**Why bindless:**
- Minimal descriptor set changes per frame (1-2 binds total).
- Materials become a simple struct with texture indices.
- Enables GPU-driven rendering (indirect draws with material index).
- Eliminates descriptor set allocation/fragmentation headaches.

### 6.2 Descriptor Pool Strategy

```cpp
// Pre-allocate descriptor pools at startup
struct DescriptorPoolConfig
{
    u32 maxSets = 64;
    u32 maxUniformBuffers = 128;
    u32 maxStorageBuffers = 256;
    u32 maxSampledImages = 4096;   // Bindless texture array
    u32 maxSamplers = 32;
};

// One pool per frame in flight (3 pools)
// Pools are reset each frame (not individual sets)
```

### 6.3 Descriptor Update Flow

```
Frame Start:
1. Update global uniform buffer (camera, time)
2. Update transform SSBO (all visible entity matrices)
3. Update bindless texture array (only if new textures loaded)
4. Update material SSBO (only if materials changed)
5. Bind Set 0 once
6. For each pass: optionally bind Set 1
7. Draw commands reference material index → shader looks up textures by index
```

---

## 7. Pipeline Creation Strategy

### 7.1 Pipeline State Hashing

```cpp
struct PipelineStateDesc
{
    ShaderHandle        vertexShader;
    ShaderHandle        fragmentShader;
    VertexInputLayout   vertexLayout;
    RasterizationState  rasterization;
    DepthStencilState   depthStencil;
    BlendState          blend;
    PrimitiveTopology   topology;
    Format              colorFormats[8];    // MRT
    Format              depthFormat;
    u32                 sampleCount;
};

// Hash the entire desc for cache lookup
u64 hash = HashPipelineState(desc);
```

### 7.2 Pipeline Cache

```
┌──────────────────────────────────────────┐
│ PipelineCache                             │
│                                           │
│ HashMap<u64, VkPipeline> m_cache;         │
│ VkPipelineCache m_vkCache;    ← disk      │
│                                           │
│ GetOrCreate(desc) {                       │
│   hash = Hash(desc);                      │
│   if (m_cache.Contains(hash))             │
│     return m_cache[hash];                 │
│   pipeline = CreatePipeline(desc);        │
│   m_cache.Insert(hash, pipeline);         │
│   return pipeline;                        │
│ }                                         │
│                                           │
│ SaveToDisk() → pipeline_cache.bin         │
│ LoadFromDisk() ← pipeline_cache.bin       │
└──────────────────────────────────────────┘
```

### 7.3 Async Pipeline Compilation

- On first load: compile all known pipelines in background (JobSystem).
- Use **pipeline derivatives** for faster compilation of related PSOs.
- **VkPipelineCache** serialized to disk for cross-session reuse.
- **Fallback pipeline** (wireframe or placeholder) used while async compilation in progress.

---

## 8. Shader System

### 8.1 Shader Pipeline

```
Source (.glsl)
    │
    ▼
glslangValidator / DXC
    │
    ▼
SPIR-V (.spv)
    │
    ▼
SPIRV-Reflect
    │
    ▼
ReflectionData (descriptor layouts, push constants, vertex inputs)
    │
    ▼
Auto-generated PipelineLayout + DescriptorSetLayout
```

### 8.2 Shader Conventions

```glsl
// All shaders follow this convention:

// Set 0: Global bindless descriptors (bound once per frame)
layout(set = 0, binding = 0) uniform GlobalUBO {
    mat4  viewProjection;
    mat4  invViewProjection;
    vec4  cameraPosition;
    vec4  sunDirection;
    float time;
    float deltaTime;
    uint  frameIndex;
};

layout(set = 0, binding = 1) readonly buffer TransformSSBO {
    mat4 transforms[];
};

layout(set = 0, binding = 2) uniform sampler2D globalTextures[];  // Bindless

layout(set = 0, binding = 3) readonly buffer MaterialSSBO {
    MaterialData materials[];
};

// Per-draw data via push constants (fastest path)
layout(push_constant) uniform PushConstants {
    uint transformIndex;
    uint materialIndex;
};

// Vertex shader fetches:
//   mat4 model = transforms[transformIndex];
//   MaterialData mat = materials[materialIndex];
//   vec4 albedo = texture(globalTextures[mat.albedoTextureIndex], uv);
```

---

## 9. Render List — ECS to Renderer Bridge

The Runtime extracts render-relevant data from ECS and builds a `RenderList`:

```cpp
struct DrawCommand
{
    GPUBufferHandle vertexBuffer;
    GPUBufferHandle indexBuffer;
    u32             indexCount;
    u32             firstIndex;
    u32             vertexOffset;
    u32             transformIndex;     // Index into transform SSBO
    u32             materialIndex;      // Index into material SSBO
    f32             sortKey;            // Distance for sorting
};

struct RenderList
{
    // Allocated from FrameAllocator — zero-cost at end of frame
    Span<DrawCommand> opaqueDraws;          // Front-to-back sorted
    Span<DrawCommand> transparentDraws;     // Back-to-front sorted
    Span<DrawCommand> shadowCasterDraws;
    
    // Per-frame GPU data to upload
    Span<Mat4x4>      transformData;        // All visible entity matrices
    Span<MaterialGPU> materialData;         // All referenced materials
    
    // Camera data
    Mat4x4  viewMatrix;
    Mat4x4  projectionMatrix;
    Vec3    cameraPosition;
    Frustum viewFrustum;
};
```

The Renderer receives this `RenderList` and knows nothing about entities, components, or the ECS.

---

## 10. Vulkan Initialization Checklist

### Required Vulkan Features

| Feature | Vulkan Version | Why |
|---------|---------------|-----|
| `VK_KHR_synchronization2` | 1.3 | Clean barrier API |
| `VK_KHR_dynamic_rendering` | 1.3 | No VkRenderPass objects needed |
| `VK_EXT_descriptor_indexing` | 1.2 | Bindless descriptors |
| `VK_KHR_buffer_device_address` | 1.2 | GPU pointers for advanced techniques |
| `VK_KHR_timeline_semaphore` | 1.2 | Transfer queue sync |
| `VK_KHR_swapchain` | Extension | Present to screen |
| `VK_EXT_debug_utils` | Extension | Debug markers, validation |

### Minimum Vulkan Version: **1.3**

### Device Selection Priority
1. Discrete GPU preferred.
2. Highest VRAM.
3. Queue family with graphics + compute + transfer (combined).
4. Separate transfer queue family (for async uploads).

---

## 11. Performance Targets

| Metric | Target |
|--------|--------|
| Draw call submission | < 0.5ms for 10,000 draws |
| Frame graph compile | < 0.1ms |
| Barrier insertion | Zero manual barriers |
| Descriptor binds | 1-2 per frame (bindless) |
| Pipeline switches | Minimized via sort key |
| GPU memory fragmentation | < 5% (VMA handles) |
| Shader compilation | Async, non-blocking |
| Swapchain recreate | < 16ms (on resize) |

---

*The renderer is the most complex system in Genesis. Every decision here is driven by: minimize CPU overhead, maximize GPU throughput, zero allocations per frame, and keep Vulkan details behind the RHI wall.*
