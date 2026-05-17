# Renderer System Context

Use this file for renderer, Vulkan, GPU resources, frame lifecycle, materials, shaders, shadows, terrain rendering, and render performance tasks.

## Core Constraints

- Follow `AI/VULKAN_RULES.md` for all Vulkan-specific work.
- Preserve swapchain, synchronization, descriptor, and command buffer invariants.
- Avoid per-frame allocation of persistent rendering resources.
- Do not hide GPU lifetime issues with broad `vkDeviceWaitIdle` usage except for temporary debugging evidence.

## Common Renderer Work

Use this context for:

- swapchain and presentation
- command buffers
- fences and semaphores
- descriptor allocation
- render passes / pipelines
- terrain rendering
- material rendering
- shadow rendering
- GPU resource lifetime
- render performance regressions

## Verification

Renderer work must verify:

- validation layers pass
- no repeated swapchain recreation
- no per-frame descriptor pool recreation
- command buffers are reset rather than recreated
- fences are waited before reuse
- frame time/FPS behavior is not unexpectedly degraded
