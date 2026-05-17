# Genesis Vulkan Rules

Use this file for renderer, Vulkan, GPU resource, swapchain, synchronization, descriptor, command buffer, and frame lifecycle work.

## Swapchain Rules

- Swapchain MUST ONLY be recreated when:
  - the window is resized
  - Vulkan returns `VK_ERROR_OUT_OF_DATE_KHR`
- NEVER recreate the swapchain every frame.
- Do not rebuild swapchain-dependent resources unless swapchain recreation is actually required.

## Command Buffer Rules

- Command buffers are RESET, not destroyed/recreated per frame.
- Command buffer lifecycle must be stable and deterministic.
- Avoid per-frame persistent command buffer allocation.

## Synchronization Rules

- Fences MUST be waited before reuse.
- Semaphores and fences must match the frame lifecycle.
- Do not remove synchronization without proving it is redundant.
- Never hide synchronization bugs with sleeps or forced device idle calls except as temporary debugging evidence.

## Descriptor Rules

- Descriptor pools MUST NOT be recreated per frame.
- Descriptor allocation must be stable.
- Avoid per-frame descriptor churn for persistent resources.

## Memory / Resource Lifetime

- No per-frame allocation of persistent GPU resources.
- GPU resource ownership must be explicit.
- Resource destruction must respect GPU usage and frame-in-flight safety.

## Fragile Rendering Systems

Handle with extreme care:

- swapchain & presentation
- synchronization
- descriptor allocation
- command buffer lifecycle

## Before Changing Vulkan Code

- Check relevant `tasks/lessons.md` entries.
- Identify whether the touched system is fragile.
- Preserve existing invariants.
- Do not refactor blindly.

## Verification

Before marking renderer work complete:

- Check validation layers.
- Compare behavior before vs after.
- Verify no per-frame swapchain recreation.
- Verify no per-frame descriptor pool recreation.
- Verify fences are waited before reuse.
- Verify command buffers are reset, not repeatedly recreated.
