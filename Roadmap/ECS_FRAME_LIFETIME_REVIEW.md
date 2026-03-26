# ECS + Frame Lifetime Review

Date: 2026-03-26

This review would be rejected in a professional engine review.

The renderer-side frame-in-flight discipline is mostly recognizable, but the ECS mutation path has correctness holes severe enough that I would not sign off on it.

## Critical Flaws

1. Deferred entity creation is not actually implemented correctly.

   The API explicitly says the placeholder returned by [Engine/ECS/Include/Genesis/ECS/CommandBuffer.h](Engine/ECS/Include/Genesis/ECS/CommandBuffer.h#L84) will be resolved during playback, but playback only appends real entities to a local array in [Engine/ECS/Private/CommandBuffer.cpp](Engine/ECS/Private/CommandBuffer.cpp#L96) and never remaps later `AddComponent` / `RemoveComponent` / `DestroyEntity` commands, which still test `registry.IsAlive(target)` on the placeholder handle in [Engine/ECS/Private/CommandBuffer.cpp](Engine/ECS/Private/CommandBuffer.cpp#L104), [Engine/ECS/Private/CommandBuffer.cpp](Engine/ECS/Private/CommandBuffer.cpp#L115), and [Engine/ECS/Private/CommandBuffer.cpp](Engine/ECS/Private/CommandBuffer.cpp#L127).

   Result: spawned entities cannot be safely built through the deferred path, and the API contract is lying about ownership and lifetime semantics.

2. `AddComponentRaw` writes bytes into an already-constructed component with `memcpy`.

   The raw overwrite happens in [Engine/ECS/Private/Registry.cpp](Engine/ECS/Private/Registry.cpp#L281). That is only valid for trivially copyable types, but the ECS explicitly supports non-trivial construct/destruct hooks. For any component that owns memory, strings, handles, vectors, Lua refs, or other resources, this is undefined behavior and can create double-destroys, leaked ownership, or invalid moved/copied state.

   In a core ECS, that is a hard correctness failure.

3. The deferred-create path has a hard-coded 4096 entity cap.

   The assert in [Engine/ECS/Private/CommandBuffer.cpp](Engine/ECS/Private/CommandBuffer.cpp#L97) makes the mutation pipeline fail on a fixed local array. For gameplay spawning or streaming bursts, that is not a production-ready design. Core mutation infrastructure should degrade predictably, not explode on an arbitrary stack limit.

## Medium-Risk Issues

1. Archetype identity is keyed by hash only, with no equality verification.

   Lookup and insertion happen in [Engine/ECS/Private/Registry.cpp](Engine/ECS/Private/Registry.cpp#L136) and [Engine/ECS/Private/Registry.cpp](Engine/ECS/Private/Registry.cpp#L170). A hash collision aliases two distinct type sets to the same archetype. The probability is low with 64-bit FNV, but the failure mode is catastrophic: wrong column layout, wrong component interpretation, silent memory corruption.

2. The scheduler's correctness model is trust-based and already leaky.

   `System` says structural changes must go through the command buffer in [Engine/ECS/Include/Genesis/ECS/System.h](Engine/ECS/Include/Genesis/ECS/System.h#L40), but systems still receive a mutable `Registry&`, so nothing enforces that rule.

   Separately, `PhysicsSystem` declares only transform/collider/body access in [Engine/Physics/Private/PhysicsSystem.cpp](Engine/Physics/Private/PhysicsSystem.cpp#L136), yet reads `CharacterControllerComponent` in [Engine/Physics/Private/PhysicsSystem.cpp](Engine/Physics/Private/PhysicsSystem.cpp#L293). That means the scheduler's dependency graph is not a proof of safety, only a hope that declarations stay honest forever.

3. Fence reuse recovery is brittle.

   The frame fence is reset in [Engine/Renderer/Private/Vulkan/Renderer.cpp](Engine/Renderer/Private/Vulkan/Renderer.cpp#L1366) before `vkQueueSubmit` in [Engine/Renderer/Private/Vulkan/Renderer.cpp](Engine/Renderer/Private/Vulkan/Renderer.cpp#L1479). If submit fails, that frame slot now owns an unsignaled fence and next `BeginFrame` will keep failing or timing out from [Engine/Renderer/Private/Vulkan/Renderer.cpp](Engine/Renderer/Private/Vulkan/Renderer.cpp#L1320).

4. The global CPU frame allocator is only double-buffered while renderer GPU work is triple-buffered.

   The allocator is documented as double-buffered in [Engine/Core/Include/Genesis/Core/Memory/FrameAllocator.h](Engine/Core/Include/Genesis/Core/Memory/FrameAllocator.h#L18) and reset-on-next-use in [Engine/Core/Private/Memory/FrameAllocator.cpp](Engine/Core/Private/Memory/FrameAllocator.cpp#L45), while renderer GPU work is explicitly triple-buffered in [Engine/Renderer/Include/Genesis/Renderer/RHI.h](Engine/Renderer/Include/Genesis/Renderer/RHI.h#L233).

   That mismatch is survivable only if nobody ever relies on frame-allocator memory surviving across the full GPU latency window. The comments already imply that someone will.

## Performance Traps

1. Entity allocation does a linear scan across all chunks looking for space in [Engine/ECS/Private/Archetype.cpp](Engine/ECS/Private/Archetype.cpp#L199).

   In spawn-heavy or structurally dynamic workloads this becomes avoidable hot-path overhead. A non-full chunk list, freelist, or cached last-nonfull chunk would be expected.

2. Empty chunks are not reclaimed during ordinary removals.

   `FreeChunk` exists in [Engine/ECS/Private/Archetype.cpp](Engine/ECS/Private/Archetype.cpp#L313), but normal removal only decrements counts and leaves slabs resident. Over long sessions with churny archetypes, memory footprint and archetype scan cost drift upward.

3. `SystemScheduler::Execute` allocates one `CommandBuffer` per system every frame in [Engine/ECS/Private/SystemScheduler.cpp](Engine/ECS/Private/SystemScheduler.cpp#L167), then destroys them after playback in [Engine/ECS/Private/SystemScheduler.cpp](Engine/ECS/Private/SystemScheduler.cpp#L215).

   That is allocator churn directly in the update hot path for infrastructure that should be persistent and resettable.

4. `TransformSystem` reconstructs a full entity list, pointer list, change list, and hash map every update in [Engine/Scene/Private/TransformSystem.cpp](Engine/Scene/Private/TransformSystem.cpp#L65).

   For small worlds this is acceptable, but for large worlds it becomes a cache-unfriendly rebuild of transient hierarchy state every frame.

5. Full-buffer `memcpy` updates for per-frame SSBOs in [Engine/Renderer/Private/Vulkan/VulkanBindless.cpp](Engine/Renderer/Private/Vulkan/VulkanBindless.cpp#L564), [Engine/Renderer/Private/Vulkan/VulkanBindless.cpp](Engine/Renderer/Private/Vulkan/VulkanBindless.cpp#L576), and [Engine/Renderer/Private/Vulkan/VulkanBindless.cpp](Engine/Renderer/Private/Vulkan/VulkanBindless.cpp#L587) are acceptable for now, but they are the obvious scaling wall once transform and material counts rise.

## Architectural Debt

1. The ECS mutation model is split-brain.

   Documentation and scheduler assumptions say deferred structural changes only, but the public API still exposes direct structural mutation through `Registry`. That makes query stability a social convention, not an engine invariant.

2. The scheduler only reasons about declared component-type access.

   It cannot model undeclared reads, world side effects, external caches, physics broadphase internals, renderer prep caches, or systems that touch entity existence without declaring relevant dependencies. That is acceptable for a prototype, not for a system meant to scale safely under parallel execution.

3. Archetypes are conceptually right, but the implementation is missing the expected supporting machinery.

   The design still needs stable non-full chunk tracking, reliable structural identity, mutation guards during iteration, and a raw-copy path that respects component semantics. Right now it has the outer shape of a production ECS without the safety rails.

4. The frame-lifetime story is fragmented.

   Renderer resources are clearly designed around 3 frames in flight, but the generic frame allocator still advertises a 2-buffer validity contract. That split lifetime model is the kind of ambiguity that causes future maintenance bugs.

## What Should Be Rewritten

1. Rewrite the deferred mutation pipeline in [Engine/ECS/Private/CommandBuffer.cpp](Engine/ECS/Private/CommandBuffer.cpp) and [Engine/ECS/Include/Genesis/ECS/CommandBuffer.h](Engine/ECS/Include/Genesis/ECS/CommandBuffer.h).

   Placeholder entities need a real remap table, and deferred add/remove/destroy must target remapped entities deterministically.

2. Rewrite `AddComponentRaw` and raw component transfer in [Engine/ECS/Private/Registry.cpp](Engine/ECS/Private/Registry.cpp#L281).

   This path should route through component metadata and distinguish trivial byte-copy from proper copy construction or assignment semantics.

3. Rewrite archetype lookup so hash is only a fast path, not identity.

   [Engine/ECS/Private/Registry.cpp](Engine/ECS/Private/Registry.cpp#L136) and [Engine/ECS/Private/Registry.cpp](Engine/ECS/Private/Registry.cpp#L170) need structural key verification.

4. Rewrite the scheduler interface if reliable parallel ECS is a goal.

   Either systems get a constrained read facade plus command buffer, or the engine adds debug-time mutation guards and declaration validation. As implemented, it is too easy to violate the model silently.

## What Should Be Kept

1. Keep the generational entity handle design in [Engine/ECS/Include/Genesis/ECS/Entity.h](Engine/ECS/Include/Genesis/ECS/Entity.h).

   That part is sound and appropriate.

2. Keep the archetype plus SoA chunk direction in [Engine/ECS/Include/Genesis/ECS/Archetype.h](Engine/ECS/Include/Genesis/ECS/Archetype.h).

   The storage model is the right family of design. The implementation needs hardening, not replacement.

3. Keep the renderer's overall per-frame resource shape.

   One command pool and primary command buffer per frame in [Engine/Renderer/Private/Vulkan/VulkanCommands.h](Engine/Renderer/Private/Vulkan/VulkanCommands.h), frame fences in [Engine/Renderer/Private/Vulkan/VulkanSync.h](Engine/Renderer/Private/Vulkan/VulkanSync.h), and per-frame bindless SSBOs in [Engine/Renderer/Private/Vulkan/VulkanBindless.h](Engine/Renderer/Private/Vulkan/VulkanBindless.h) are the right direction.

4. Keep the swapchain recreation discipline.

   `BeginFrame` and `EndFrame` only recreate on resize or out-of-date/suboptimal conditions in [Engine/Renderer/Private/Vulkan/Renderer.cpp](Engine/Renderer/Private/Vulkan/Renderer.cpp#L1349) and [Engine/Renderer/Private/Vulkan/Renderer.cpp](Engine/Renderer/Private/Vulkan/Renderer.cpp#L1499), which is materially correct.

## Summary

The renderer-side frame-in-flight model is serviceable.

The ECS mutation core is not yet production-safe.

The two biggest blockers are:

1. Broken deferred-create semantics.
2. Raw component overwrite that ignores real copy and lifetime rules.