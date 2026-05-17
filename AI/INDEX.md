# Genesis AI Context Index

Use this file to choose the smallest useful context set for an AI task.

## Always Inject

- `AI/CORE_RULES.md`

## Feature Implementation

Inject:

- `AI/CORE_RULES.md`
- `AI/ENGINE_OVERVIEW.md`
- `AI/ARCHITECTURE_RULES.md`
- `AI/WORKFLOW.md`
- relevant `AI/SYSTEMS/<system>.md`

Retrieve if relevant:

- `Docs/ARCHITECTURE.md`
- `Docs/FEATURE_LOCATIONS.md`
- relevant `tasks/lessons.md` entries

## Refactor

Inject:

- `AI/CORE_RULES.md`
- `AI/ENGINE_OVERVIEW.md`
- `AI/ARCHITECTURE_RULES.md`
- `AI/WORKFLOW.md`
- relevant `AI/SYSTEMS/<system>.md`

Retrieve:

- relevant `tasks/lessons.md` entries
- `Docs/ARCHITECTURE.md`
- `Docs/IMPLEMENTED_FEATURES.md` if present

Extra rule:

- Preserve behavior unless explicitly requested.

## Bug Fix

Inject:

- `AI/CORE_RULES.md`
- `AI/WORKFLOW.md`
- relevant `AI/SYSTEMS/<system>.md`

Retrieve:

- relevant `tasks/lessons.md` entries

Provide:

- reproduction steps
- logs
- validation layer output
- screenshots if visual
- expected vs actual behavior

## Vulkan / Renderer Work

Always add:

- `AI/VULKAN_RULES.md`
- `AI/SYSTEMS/RENDERER.md`

Retrieve:

- `Docs/RT_SHADOWS_ARCHITECTURE.md` if shadows/render architecture are involved
- relevant rendering lessons

## Terrain Work

Add:

- `AI/SYSTEMS/TERRAIN.md`
- `AI/SYSTEMS/RENDERER.md` if rendering, materials, weightmaps, grass, or GPU resources are involved

## Animation Work

Add:

- `AI/SYSTEMS/ANIMATION.md`
- `AI/SYSTEMS/EDITOR.md` if graph UI/editor behavior is involved

## Editor UI Work

Add:

- `AI/SYSTEMS/EDITOR.md`

Rule:

- When a panel accumulates many independent feature groups, organize them with collapsible trees/headers.
