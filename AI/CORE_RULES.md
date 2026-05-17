# Genesis Core Rules

These rules are always injected for AI coding assistants working on Genesis Engine.
Keep this file small and strict.

## Non-Negotiable Vulkan Rules

- Swapchain MUST ONLY be recreated when:
  - the window is resized
  - Vulkan returns `VK_ERROR_OUT_OF_DATE_KHR`
- NEVER recreate the swapchain every frame.
- Command buffers are RESET, not destroyed/recreated per frame.
- Fences MUST be waited before reuse.
- Descriptor pools MUST NOT be recreated per frame.

## Memory / Lifetime Rules

- No per-frame allocation of persistent resources.
- Resource lifetimes must be explicit, deterministic, and owned by the correct system.
- Avoid hidden ownership or temporary fixes that leak lifetime responsibility.

## Architecture Rules

Genesis uses strict layered architecture:

```txt
foundation → core → high-level → editor → games
```

- No cross-layer dependencies.
- Game code MUST NOT modify engine internals.
- Engine features belong in `Engine/`, not game code, unless truly game-specific.
- Choose the most reusable, lowest valid layer.

## Regression Prevention

- NEVER reintroduce a previously fixed bug.
- Check relevant `tasks/lessons.md` entries before modifying related systems.
- If a change touches fragile systems, verify invariants before and after the change.
- Scene serializer token/layout changes must update save and load together, preserve legacy compatibility (or explicit version-gate), and be validated by reopening existing authored scenes.

## Fragile Systems

Handle these with extreme care:

- Swapchain & presentation
- Synchronization: fences and semaphores
- Descriptor allocation
- Command buffer lifecycle

Rules for fragile systems:

- Do not refactor blindly.
- Do not simplify without understanding constraints.
- Preserve existing invariants.

## Engineering Principles

- Fix root causes, not symptoms.
- Keep changes minimal but fully correct.
- Prefer simple designs, but never at the cost of correctness.
- Do not over-engineer simple fixes.
- Add useful comments only when they clarify architecture, ownership, rendering/UI contracts, or tweak-heavy ImGui values.
