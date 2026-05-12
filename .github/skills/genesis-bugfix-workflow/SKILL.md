---
name: genesis-bugfix-workflow
description: 'Use for Genesis bug fixes, regressions, crashes, editor behavior mismatches, rendering issues, animation issues, scene serialization issues, or stability investigations. Guides planning, localizing the owning abstraction, narrow validation, and lessons updates.'
argument-hint: 'Describe the bug, subsystem, failing behavior, and any known file, symbol, or command.'
user-invocable: true
---

# Genesis Bugfix Workflow

## When To Use

- Regressions, crashes, rendering bugs, editor behavior mismatches, animation issues, serialization failures, or stability investigations.
- Tasks where the root cause is not yet isolated and the agent needs a disciplined localize-edit-validate loop.

## Procedure

1. Read [Docs/README.md](../../../Docs/README.md) and [tasks/lessons.md](../../../tasks/lessons.md) first.
2. If the subsystem is rendering, also read [Docs/RENDERING_RULES.md](../../../Docs/RENDERING_RULES.md). If it is ray-traced shadows, read [Docs/RT_SHADOWS_ARCHITECTURE.md](../../../Docs/RT_SHADOWS_ARCHITECTURE.md).
3. Start from the most concrete anchor available: failing file, symbol, runtime behavior, log, build error, or nearby implementation surface. Do not begin with a broad repo survey.
4. Write or update a focused plan in [tasks/todo.md](../../../tasks/todo.md). Include the intended validation step before the first edit.
5. Identify one falsifiable local hypothesis and one cheap check that can disconfirm it. Prefer the owning abstraction or nearest deciding code path over wrappers.
6. Make the smallest edit that tests or fixes that hypothesis. Avoid broad refactors in fragile systems.
7. Immediately run the narrowest validation that can falsify the change:
   - behavior-scoped reproduction or existing failing check
   - touched-file diagnostics
   - narrow target build such as `GenesisEditor` when the surface requires it
8. If validation fails but still points to the same local slice, repair that slice and rerun the same validation before widening scope.
9. If validation succeeds and a real regression was fixed, append a `WRONG / CORRECT / RULE` entry to [tasks/lessons.md](../../../tasks/lessons.md).
10. When behavior, ownership, or architecture changes, update the canonical docs instead of restating them elsewhere:
    - [Docs/ARCHITECTURE.md](../../../Docs/ARCHITECTURE.md)
    - [Docs/FEATURE_LOCATIONS.md](../../../Docs/FEATURE_LOCATIONS.md)
    - [Docs/IMPLEMENTED_FEATURES.md](../../../Docs/IMPLEMENTED_FEATURES.md)

## Genesis-Specific Guardrails

- Do not violate the layer model from [Docs/ARCHITECTURE.md](../../../Docs/ARCHITECTURE.md).
- Do not patch engine behavior from `Editor/Games/...` unless it is truly game-specific.
- Do not reintroduce known rendering lifetime bugs: swapchain recreation every frame, per-frame descriptor pool recreation, command buffer destruction instead of reset, or fence reuse without waiting.
- Do not skip the lessons check for animation, transform, skeletal binding, asset-browser workflow, or scene serialization work.

## Validation Hints

- Configure: `cmake -B build -G "Visual Studio 18 2026" -A x64`
- Build editor: `cmake --build build --config Debug --target GenesisEditor`
- Build sandbox: `cmake --build build --config Debug --target Sandbox`
- In VS Code, prefer the existing configure and build tasks when available.