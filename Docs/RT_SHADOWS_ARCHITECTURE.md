# Genesis Engine — Ray-Traced Shadows Architecture

> Version: 2.0.0  
> Status: Phase 15-RT — RT-primary shadow system (CSM retained as debug-only fallback)  
> Last Updated: 2026-03-15

---

## Table of Contents

1. [System Overview](#1-system-overview)
2. [Hardware Capability Detection](#2-hardware-capability-detection)
3. [Shadow Modes](#3-shadow-modes)
4. [Acceleration Structures](#4-acceleration-structures)
5. [RT Shadow Pipeline](#5-rt-shadow-pipeline)
6. [Denoising Strategy](#6-denoising-strategy)
7. [CSM Debug Fallback](#7-csm-debug-fallback)
8. [Quality Scaling](#8-quality-scaling)
9. [Memory Budget](#9-memory-budget)
10. [Performance Analysis](#10-performance-analysis)
11. [Data Flow & Render Passes](#11-data-flow--render-passes)
12. [Shader Architecture](#12-shader-architecture)
13. [Implementation Plan](#13-implementation-plan)
14. [Potential Pitfalls](#14-potential-pitfalls)

---

## 1. System Overview

### Architecture Diagram (Text)

```
┌─────────────────────────────────────────────────────────────────────────┐
│                         SHADOW SYSTEM ORCHESTRATOR                      │
│  (RT-Primary — ray-traced shadows are the default on all hardware)     │
├─────────────────────────────────────────────────────────────────────────┤
│                                                                         │
│  ┌─ PRIMARY: Ray-Traced Shadows (always active) ─────────────────────┐ │
│  │  BLAS/TLAS ─→ RT Shadow Compute ─→ Denoise ─→ Shadow Mask (R8)   │ │
│  │  [VK_KHR_ray_query + VK_KHR_acceleration_structure]               │ │
│  │  Quality scales by performance tier (HardwareRT / SoftwareRT)     │ │
│  └────────────────────────────────────────────────────────────────────┘ │
│                                                                         │
│  ┌─ DEBUG ONLY: CSM Fallback (ShadowMode::CSMDebug) ────────────────┐ │
│  │  Existing CSM pipeline (Phase 15), activated manually via API     │ │
│  │  NOT used in production rendering. For development/debug only.    │ │
│  └────────────────────────────────────────────────────────────────────┘ │
│                                                                         │
│  Output: Shadow Mask Texture (R8_UNORM, 1.0 = lit, 0.0 = shadow)      │
│  Consumed by: Bindless fragment shader (Bindless.frag.glsl)            │
└─────────────────────────────────────────────────────────────────────────┘
```

### Design Principles

1. **RT-primary**: Ray-traced shadows are the sole production shadow method
2. **Single output format**: All paths produce an `R8_UNORM` shadow mask texture
3. **Lighting pass is mode-agnostic**: samples shadow mask, doesn't care about generation method
4. **No hybrid blending**: No distance-based RT/CSM blend; RT covers the full range
5. **CSM is debug-only**: CSM exists for development comparison, never ships in production
6. **Quality scaling via performance tiers**: Resolution, ray budget, and denoise adapt to GPU class
7. **Zero-allocation per frame**: all resources pre-allocated at init/resize
8. **Frame graph integration**: all RT passes declared through the frame graph

---

## 2. Hardware Capability Detection

### Detection Flow

```
Initialize():
  1. Query VkPhysicalDeviceProperties2 + feature chains
  2. Check VK_KHR_acceleration_structure support
  3. Check VK_KHR_ray_query support
  4. Check VK_KHR_deferred_host_operations support (required by accel struct)
  5. Query VkPhysicalDeviceAccelerationStructurePropertiesKHR
  6. Query VkPhysicalDeviceRayTracingPipelinePropertiesKHR (optional)
  7. Determine if hardware RT cores exist (heuristic: vendor + device type)
  8. Profile a micro-benchmark (optional, first run only)
  9. Assign capability tier
```

### Feature Requirements Per Mode

| Feature | RayTraced (Default) | CSMDebug (Debug Only) |
|---------|:---:|:---:|
| Vulkan 1.3 | ✅ | ✅ |
| `VK_KHR_acceleration_structure` | ✅ | — |
| `VK_KHR_ray_query` | ✅ | — |
| `VK_KHR_deferred_host_operations` | ✅ | — |
| Hardware RT cores | Improves quality | — |
| Compute shader | ✅ | ✅ |

Note: Capability detection no longer selects between shadow techniques. It only
determines the `RTPerformanceTier` (HardwareRT / SoftwareRT) for quality scaling.
RT shadows are always the default regardless of hardware class.

### Hardware RT Core Detection Heuristic

```
IsHardwareRT():
  if vendor == NVIDIA:
    return architectureGeneration >= Turing (RTX 20xx+)
  if vendor == AMD:
    return architectureGeneration >= RDNA2 (RX 6000+)
  if vendor == Intel:
    return isArcGPU  (Alchemist+)
  return false
```

Note: All three vendors expose `VK_KHR_ray_query` on hardware without RT cores
too (software emulation via compute), but performance differs 10-100x. The tier
system accounts for this.

---

## 3. Shadow Modes

### ShadowMode::RayTraced (Default — Production)

- **When**: Always. This is the default and only production shadow method.
- **Method**: Ray-traced shadows via compute dispatch (`VK_KHR_ray_query`)
- **Quality**: Scales by `RTPerformanceTier` (HardwareRT or SoftwareRT)
- **Cost**: ~0.5-2.0ms depending on quality preset and hardware

### RTPerformanceTier — Quality Scaling (NOT shadow technique selection)

| Tier | When | Resolution | Rays | Denoise | Est. Cost |
|------|------|:---:|:---:|:---:|:---:|
| HardwareRT | HW RT cores detected (NVIDIA Turing+, AMD RDNA2+, Intel Arc) | Full | Full budget | Temporal + 2-3 spatial | ~0.5-1.5ms |
| SoftwareRT | RT extensions available, no HW cores | Half-Quarter | Reduced budget | Temporal + 1 spatial | ~1.0-2.0ms |

Note: `RTPerformanceTier` determines shadow **quality**, never shadow **technique**.
Ray-traced shadows execute on all hardware that supports `VK_KHR_ray_query`.

### ShadowMode::CSMDebug (Debug-Only Fallback)

- **When**: Explicitly activated by developer via `Renderer::SetShadowMode(ShadowMode::CSMDebug)`
- **Method**: Existing 4-cascade CSM (Phase 15) with PCF filtering
- **Cost**: ~0.5ms shadow pass (rasterization)
- **Quality**: PCF-filtered, cascade artifacts at transitions
- **WARNING**: NOT intended for production use. Logs a warning when activated.

### Legacy Tier System (Deprecated)

The old `ShadowTier` enum (Tier 0/1/2) is retained for backward compatibility
but no longer controls shadow technique selection. All tiers now map to RT with
varying quality settings. `ShadowTier::None` (Tier 0) maps to `SoftwareRT` at
quarter-resolution, not to CSM.

---

## 4. Acceleration Structures

### BLAS (Bottom-Level Acceleration Structure)

One BLAS per unique mesh geometry:

```
BLASDesc:
  vertexBuffer: GPUBufferHandle
  vertexStride: u32
  vertexCount:  u32
  vertexFormat: VK_FORMAT_R32G32B32_SFLOAT  (position only)
  indexBuffer:  GPUBufferHandle
  indexType:    VK_INDEX_TYPE_UINT32
  indexCount:   u32
  flags:        VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR
```

- Static meshes: build once, flag `FAST_TRACE`
- Dynamic meshes: flag `ALLOW_UPDATE`, refit each frame (cheaper than full rebuild)
- LOD: use simplified geometry for RT (fewer triangles in BLAS)

### TLAS (Top-Level Acceleration Structure)

One TLAS per scene, rebuilt each frame:

```
TLASInstance:
  blasReference:    VkDeviceAddress
  transform:        VkTransformMatrixKHR (3x4, row-major — converted from engine column-major)
  instanceCustomIndex: u24  (mesh ID for shader)
  mask:             u8      (shadow caster flag: 0xFF = casts, 0x00 = doesn't)
  flags:            VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR
```

### Build Pipeline

```
Per Frame:
  1. Check for new/removed meshes → build/destroy BLAS
  2. Collect all shadow-casting instances → write instance buffer
  3. Build TLAS (full rebuild — instances change each frame)
  4. Barrier: TLAS build → compute shader read

First Frame / Mesh Load:
  1. Allocate scratch buffer (max of all pending BLAS build sizes)
  2. Build all pending BLAS (batched, one vkCmdBuildAccelerationStructuresKHR)
  3. Barrier: BLAS build → TLAS build
  4. Build TLAS
```

### Memory Layout

```
┌──────────────────────────────┐
│ BLAS Pool (device-local)     │
│ ├─ BLAS[0]: Cube (1 KB)     │
│ ├─ BLAS[1]: Sphere (4 KB)   │
│ ├─ BLAS[2]: Character (64 KB)│
│ └─ ...                       │
├──────────────────────────────┤
│ TLAS (device-local)          │
│ ~128 bytes per instance      │
│ 1000 instances ≈ 128 KB      │
├──────────────────────────────┤
│ Scratch Buffer (device-local)│
│ Reused across builds         │
│ Sized to max single build    │
├──────────────────────────────┤
│ Instance Buffer (host-vis.)  │
│ 64 bytes per instance        │
│ Triple-buffered (3 frames)   │
└──────────────────────────────┘
```

### Update Strategy

| Object Type | BLAS Strategy | Frequency |
|-------------|--------------|-----------|
| Static mesh | Build once | On load |
| Skinned mesh | Refit (UPDATE) | Every frame |
| Destroyed mesh | Destroy BLAS | On destroy |
| New mesh | Build BLAS | On spawn |
| All instances | Rebuild TLAS | Every frame |

---

## 5. RT Shadow Pipeline

### Algorithm: Shadow Ray Casting (Compute Shader)

```
Input:
  - Depth buffer (from GBuffer pass or depth pre-pass)
  - Camera inverse view-projection matrix
  - Light direction (directional light)
  - TLAS (acceleration structure)
  - Shadow distance limit

Output:
  - Shadow mask (R8_UNORM): 1.0 = lit, 0.0 = shadowed

Per Pixel (compute dispatch):
  1. Read depth at (x, y)
  2. If depth == 1.0 (sky): write 1.0, return          ← early exit
  3. Reconstruct world position from depth + invViewProj
  4. Compute distance from camera
  5. If distance > shadowDistance: write 1.0, return     ← distance limit
  6. rayOrigin = worldPos + normal * normalBias          ← prevent self-shadowing
  7. rayDirection = -lightDirection                       ← toward light source
  8. tMin = shadowBias
  9. tMax = shadowRayMaxDistance (e.g., 500 units)
  10. Initialize ray query:
      rayQueryInitializeEXT(rq, tlas, gl_RayFlagsTerminateOnFirstHitEXT,
                            0xFF, rayOrigin, tMin, rayDir, tMax)
  11. Traverse:
      while (rayQueryProceedEXT(rq)) { }
  12. If rayQueryGetIntersectionTypeEXT(rq, true) == COMMITTED_TRIANGLE:
      write 0.0  (shadowed)
  else:
      write 1.0  (lit)
```

### Key Optimizations

1. **`gl_RayFlagsTerminateOnFirstHitEXT`**: Stop on first intersection (shadow test = binary)
2. **`gl_RayFlagsOpaqueEXT`**: Skip any-hit shaders (all geometry treated as opaque)
3. **Distance-limited rays**: `tMax` limits how far to search
4. **Early depth rejection**: Skip sky pixels immediately
5. **Normals for bias**: Offset ray origin along surface normal to avoid acne
6. **Workgroup size**: 8×8 = 64 threads (optimal for most GPUs)

### Dispatch

```
Dispatch:
  groupsX = ceil(shadowWidth / 8)
  groupsY = ceil(shadowHeight / 8)
  vkCmdDispatch(cmd, groupsX, groupsY, 1)
```

### Soft Shadows (Optional, Tier 2 Ultra)

For soft directional shadows with penumbra:

```
Per Pixel:
  jitteredDir = lightDir + blueNoiseOffset * penumbraAngle
  Cast ray with jitteredDir
  Accumulate over multiple frames via temporal accumulation
```

This gives 1 ray/pixel/frame but converges to soft shadows over ~8 frames.

---

## 6. Denoising Strategy

### Pipeline

```
RT Shadow (noisy, 1 spp) → Temporal Accumulation → Spatial Filter → Clean Shadow Mask
```

### 6.1 Temporal Accumulation

```
Input:
  - Current frame shadow mask (noisy)
  - Previous frame accumulated shadow
  - Motion vectors (screen-space)
  - Current + previous depth

Algorithm:
  1. Reproject current pixel to previous frame position using motion vectors
  2. Sample previous accumulated shadow at reprojected position
  3. Validate history:
     a. Check depth consistency: |prevDepth - reprojDepth| < threshold
     b. Check if reprojected UV is inside screen bounds
     c. Check for disocclusion (large depth delta → reject history)
  4. If history valid:
     accumulatedShadow = lerp(prevShadow, currentShadow, alpha)
     where alpha = 1/min(historyLength+1, maxHistory) ≈ 0.05-0.2
  5. If history invalid (disoccluded):
     accumulatedShadow = currentShadow
     historyLength = 0
  6. Increment historyLength for valid pixels
```

### 6.2 Spatial Filter (À Trous Wavelet)

Edge-preserving blur applied after temporal accumulation:

```
3 passes with increasing step size (1, 2, 4):

Per Pass:
  For each pixel in 5x5 kernel (with step size):
    sampleDepth = depth[samplePos]
    depthWeight = exp(-abs(centerDepth - sampleDepth) / depthSigma)
    
    sampleNormal = normal[samplePos]
    normalWeight = max(0, dot(centerNormal, sampleNormal))^normalPower
    
    weight = depthWeight * normalWeight * gaussianKernel[offset]
    
    accumColor += shadow[samplePos] * weight
    accumWeight += weight
  
  result = accumColor / accumWeight
```

### Resource Requirements

| Resource | Format | Resolution | Count | Purpose |
|----------|--------|------------|-------|---------|
| Shadow Mask (current) | R8_UNORM | Full or Half | 1 | RT output per frame |
| Shadow History | R8_UNORM | Full | 2 | Ping-pong temporal buffer |
| History Length | R8_UINT | Full | 1 | Frames accumulated per pixel |
| Denoised Shadow | R8_UNORM | Full | 1 | Final output |

---

## 7. CSM Debug Fallback

### Overview

CSM is retained in the codebase exclusively as a debug/development tool. It is
**never** used in production rendering. Developers can toggle CSM for visual
comparison via:

```cpp
renderer.SetShadowMode(ShadowMode::CSMDebug);  // Enable debug CSM
renderer.SetShadowMode(ShadowMode::RayTraced);  // Restore RT (default)
```

### When CSMDebug Is Active

- RT shadow compute dispatch is skipped
- CSM shadow pass is recorded (RecordShadowPass)
- CSM cascade data is uploaded to the scene SSBO
- Fragment shader falls through to the CSM + PCF code path
- A warning is logged: "DEBUG-ONLY mode. Not intended for production rendering."

### When RayTraced Is Active (Default)

- CSM shadow pass is NOT recorded
- CSM cascade data is NOT uploaded (zero cost)
- RT shadow compute dispatch runs every frame
- Denoiser runs (temporal + spatial)
- Fragment shader uses SampleRTShadow() exclusively

### No Hybrid Blending

The previous hybrid RT/CSM distance-based blending (Section 7 v1.0) has been
removed entirely. There is no per-pixel blending between RT and CSM shadows.
RT shadows cover the full shadow distance range. A smooth distance fade is
applied at the RT shadow distance boundary (fadeStart = 0.85 * maxDist) to
gracefully transition to fully-lit at the range limit.

---

## 8. Quality Scaling

### Quality Presets

| Preset | RT Resolution | Rays/pixel | Denoise | Est. Cost |
|--------|:---:|:---:|:---:|:---:|
| Ultra | Full | 1 + jitter | Temporal + 3-pass spatial | ~2.0ms |
| High | Full | 1 | Temporal + 2-pass spatial | ~1.5ms |
| Medium | Half | 1 (checkerboard) | Temporal + 1-pass spatial + upscale | ~1.0ms |
| Low | Quarter | 1 | Temporal + 1-pass spatial + upscale | ~0.7ms |

Note: All presets use ray-traced shadows. There is no "CSM only" quality preset.
Low quality runs RT at quarter resolution with reduced denoise passes.

### Checkerboard Rendering (Medium Quality)

```
Frame N:   Trace pixels where (x + y) % 2 == frameIndex % 2
Frame N+1: Trace the other half

Reconstruction:
  For pixels not traced this frame:
    Use temporal reprojection from previous frame
    If reprojection invalid: use bilinear from traced neighbors
```

### Shadow Resolution Scaling

```
RT shadow resolution = renderResolution * shadowResolutionScale

shadowResolutionScale:
  Ultra:  1.0
  High:   1.0
  Medium: 0.5
  Low:    0.25  (quarter-res RT, NOT CSM fallback)
```

### Dynamic Quality Fallback

```
AdaptiveQuality():
  shadowTimeMs = GPU timestamp query (RTShadowPass + DenoisePass)
  
  if shadowTimeMs > targetBudget * 1.2:
    overBudgetFrames++
    if overBudgetFrames > 5:
      if currentQuality > Low:
        currentQuality = currentQuality - 1
  elif shadowTimeMs < targetBudget * 0.7:
    underBudgetFrames++
    if underBudgetFrames > 10:
      if currentQuality < maxQuality:
        currentQuality = currentQuality + 1
  else:
    overBudgetFrames = 0
    underBudgetFrames = 0
```

---

## 9. Memory Budget

### Per-Resource Memory Costs (at 1920×1080)

| Resource | Format | Resolution | Size |
|----------|--------|:---:|---:|
| Shadow mask (current) | R8 | 1920×1080 | ~2.0 MB |
| Shadow mask (half-res) | R8 | 960×540 | ~0.5 MB |
| Shadow history A | R8 | 1920×1080 | ~2.0 MB |
| Shadow history B | R8 | 1920×1080 | ~2.0 MB |
| History length | R8 | 1920×1080 | ~2.0 MB |
| Denoised output | R8 | 1920×1080 | ~2.0 MB |
| **RT textures total** | | | **~10.5 MB** |

### Acceleration Structure Memory

| Component | Typical Size |
|-----------|---:|
| BLAS per simple mesh (< 1K tris) | ~2 KB |
| BLAS per complex mesh (10K tris) | ~100 KB |
| BLAS per detailed mesh (100K tris) | ~1 MB |
| TLAS (1000 instances) | ~128 KB |
| Instance buffer (1000 instances) | ~64 KB |
| Scratch buffer (reused) | ~1-4 MB |
| **Accel struct total (typical scene)** | **~5-20 MB** |

### Total RT Shadow Memory Budget

| Scenario | Memory |
|----------|---:|
| CSM only (Tier 0) | 64 MB (shadow atlas) |
| Hybrid (Tier 1) | 64 MB + ~15 MB = ~79 MB |
| Full RT (Tier 2) | ~25 MB (no atlas needed) |

---

## 10. Performance Analysis

### GPU Timing Breakdown (Estimated)

**Tier 2 — Full RT (RTX 3070 @ 1080p):**

| Pass | Time |
|------|---:|
| TLAS build (1000 instances) | 0.1 ms |
| RT shadow dispatch | 0.4 ms |
| Temporal accumulation | 0.1 ms |
| Spatial denoise (2 passes) | 0.2 ms |
| **Total** | **~0.8 ms** |

**Tier 1 — Hybrid (GTX 1060 @ 1080p, half-res RT):**

| Pass | Time |
|------|---:|
| CSM rasterization | 0.5 ms |
| TLAS build | 0.1 ms |
| RT shadow dispatch (half-res) | 1.0 ms |
| Temporal + spatial denoise | 0.3 ms |
| Upscale | 0.1 ms |
| **Total** | **~2.0 ms** |

### Bottleneck Analysis

| Factor | Impact | Mitigation |
|--------|--------|-----------|
| Ray traversal | Primary cost | `TerminateOnFirstHit`, distance limit |
| TLAS build | Linear in instance count | Rebuild only, no update |
| Denoise spatial | Bandwidth-bound | Reduce pass count, smaller kernel |
| Memory bandwidth | Texture reads (depth, normal) | Half-res reduces by 4x |
| BLAS build | One-time per mesh | Build async, cache results |

---

## 11. Data Flow & Render Passes

### Complete Frame Data Flow (Tier 1 Hybrid)

```
┌────────────┐    ┌──────────────┐    ┌──────────────┐
│DepthPrePass│───→│ Depth Buffer │───→│ RT Shadow    │
│(rasterize) │    │ (D32_SFLOAT) │    │ Compute      │
└────────────┘    └──────────────┘    │ Dispatch     │
                                       │              │
┌────────────┐    ┌──────────────┐    │ Reads:       │
│ TLAS Build │───→│ TLAS         │───→│  - depth     │
│ (compute)  │    │ (accel.str.) │    │  - TLAS      │
└────────────┘    └──────────────┘    │  - light dir │
                                       │              │
                                       │ Writes:      │
         ┌────────────────────────────│  - shadow    │
         │                             │    mask (R8) │
         ▼                             └──────────────┘
┌──────────────┐    ┌──────────────┐
│ Temporal     │───→│ Spatial      │
│ Accumulate   │    │ Denoise      │
│ (compute)    │    │ (compute)    │
│              │    │              │
│ Reads:       │    │ Reads:       │
│  - shadow    │    │  - accum.    │
│  - history   │    │  - depth     │
│  - depth     │    │  - normal    │
│  - motion    │    │              │
│              │    │ Writes:      │
│ Writes:      │    │  - denoised  │
│  - accum.    │    │    shadow    │
│  - history   │    └──────┬───────┘
│    length    │           │
└──────────────┘           │
                            ▼
┌──────────────┐    ┌──────────────┐    ┌──────────────┐
│ CSM Pass     │───→│ Shadow Atlas │───→│ Lighting     │
│ (rasterize)  │    │ (D32_SFLOAT) │    │ Pass         │
└──────────────┘    └──────────────┘    │ (fullscreen) │
                                         │              │
                            ┌───────────→│ Reads:       │
                            │            │  - denoised  │
                    denoised shadow      │    RT shadow │
                                         │  - CSM atlas │
                                         │  - depth     │
                                         │  - GBuffer   │
                                         │              │
                                         │ Blends RT/CSM│
                                         │ by distance  │
                                         └──────────────┘
```

### Resource Lifetimes

```
Frame N:
  DepthPrePass:    depth        [CREATE ──── WRITE ──────────── READ ... READ]
  TLASBuild:       tlas         [BUILD ──────────── READ]
  CSMPass:         shadowAtlas  [WRITE ──────────────────────── READ]
  RTShadowPass:    rawShadow    [CREATE ──── WRITE ─── READ]
  TemporalAccum:   accumShadow  [READ prev + WRITE curr ─── READ]
  SpatialDenoise:  denoisedShad [CREATE ──── WRITE ─────────── READ]
  LightingPass:    reads all shadow data
  
  Persistent across frames:
    - Shadow history A/B (ping-pong)
    - History length buffer
    - All BLAS structures
    - TLAS (rebuilt each frame but same memory)
```

---

## 12. Shader Architecture

### Shader Files

| Shader | Stage | Purpose |
|--------|-------|---------|
| `RTShadow.comp.glsl` | Compute | Cast shadow rays via ray query |
| `ShadowTemporalAccum.comp.glsl` | Compute | Temporal accumulation + reprojection |
| `ShadowSpatialDenoise.comp.glsl` | Compute | Edge-aware spatial blur |
| `ShadowUpscale.comp.glsl` | Compute | Bilateral upscale from half-res |

### Shader Binding Model

All RT shadow shaders follow the engine's bindless convention:

```glsl
// Set 0: Global bindless (already bound by engine)
layout(set = 0, binding = 0) uniform GlobalUBO { ... };

// Set 1: RT Shadow pass-specific
layout(set = 1, binding = 0) uniform accelerationStructureEXT tlas;
layout(set = 1, binding = 1, r8) uniform image2D shadowMaskOut;
layout(set = 1, binding = 2) uniform sampler2D depthTexture;
layout(set = 1, binding = 3) uniform sampler2D normalTexture;

// Push constants for per-dispatch parameters
layout(push_constant) uniform RTShadowPushConstants {
    vec4 lightDirection;
    vec2 texelSize;
    float shadowBias;
    float normalBias;
    float maxRayDistance;
    float shadowDistance;
    uint  frameIndex;
    uint  checkerboardPhase;
};
```

### Extension Requirements

```glsl
#version 460
#extension GL_EXT_ray_query : require
#extension GL_EXT_scalar_block_layout : enable
```

---

## 13. Implementation Plan

### Step 1: Minimal Working RT Shadows (1-2 days)

1. Add RT extension detection in `VulkanDevice`
2. Enable `VK_KHR_acceleration_structure` + `VK_KHR_ray_query` + `VK_KHR_deferred_host_operations`
3. Implement simple BLAS build for scene meshes
4. Implement TLAS build
5. Write basic `RTShadow.comp.glsl` — 1 ray/pixel, binary shadow, no denoise
6. Add compute pipeline for RT shadow dispatch
7. Render raw shadow mask to screen (debug view)

### Step 2: Hybrid Integration (1 day)

1. Wire RT shadow mask into lighting pass
2. Add distance-based RT/CSM blending
3. Keep existing CSM as far-field fallback
4. Implement tier selection logic

### Step 3: Denoising (1-2 days)

1. Implement temporal accumulation pass
2. Implement spatial denoise pass (à trous)
3. Add history buffer management (ping-pong)
4. Implement history validation (depth-based rejection)

### Step 4: Optimization Layers (1 day)

1. Half-resolution rendering mode
2. Checkerboard rendering
3. Bilateral upscale shader
4. Distance-limited ray termination (already in base shader)

### Step 5: Quality Scaling (1 day)

1. Quality presets (Low/Medium/High/Ultra)
2. GPU timing queries for shadow passes
3. Adaptive quality fallback
4. Per-light shadow settings

### Step 6: Fallback Logic (0.5 days)

1. Full capability detection and tier assignment
2. Runtime tier switching
3. Graceful degradation path
4. User-facing quality settings API

---

## 14. Potential Pitfalls

### 1. BLAS Memory Fragmentation
- **Problem**: Creating/destroying BLAS over time fragments device memory
- **Solution**: Pool BLAS allocations with VMA custom pools, reuse freed slots

### 2. TLAS Rebuild Cost with Many Instances
- **Problem**: 10K+ instances = expensive TLAS build
- **Solution**: Instance culling before TLAS build (frustum cull, distance cull)

### 3. Self-Shadowing Artifacts (Shadow Acne)
- **Problem**: Ray origin on surface intersects the surface itself
- **Solution**: Normal-based bias + `tMin` offset + backface culling in ray query

### 4. Temporal Ghosting Under Fast Motion
- **Problem**: History reprojection lags behind fast-moving shadows
- **Solution**: Aggressive history rejection via depth/normal discontinuity detection

### 5. Driver Incompatibilities
- **Problem**: Some drivers have buggy `VK_KHR_ray_query` support
- **Solution**: Tier 0 CSM always available, blacklist known bad driver versions

### 6. Translucent Geometry
- **Problem**: Ray queries skip alpha-tested geometry by default
- **Solution**: Phase 1: all opaque. Phase 2: any-hit shader for alpha test (requires ray pipeline)

### 7. Memory Pressure on Low-End GPUs
- **Problem**: BLAS + TLAS + denoise buffers exceed available VRAM
- **Solution**: Automatic LOD for BLAS, distance-limited instance inclusion, half-res RT

### 8. Denoiser Artifacts at Edges
- **Problem**: Spatial filter bleeds shadow across depth discontinuities
- **Solution**: Edge-stopping functions (depth weight + normal weight in bilateral filter)

---

*This architecture is designed for incremental, testable implementation. Each step produces a
visible, working result. The tier system ensures every hardware class is supported.*
