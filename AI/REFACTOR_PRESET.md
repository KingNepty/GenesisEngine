# Refactor Preset

Use this context when refactoring existing Genesis Engine code.

## Inject

- `AI/CORE_RULES.md`
- `AI/ENGINE_OVERVIEW.md`
- `AI/ARCHITECTURE_RULES.md`
- `AI/WORKFLOW.md`
- relevant `AI/SYSTEMS/<system>.md`

## Retrieve

- relevant `tasks/lessons.md` entries
- `Docs/ARCHITECTURE.md`
- `Docs/IMPLEMENTED_FEATURES.md` if present

## Prompt Add-On

Refactor only within the requested scope. Preserve behavior unless explicitly asked otherwise. Do not rewrite working systems for style alone. Do not change ownership, lifetime, threading, or Vulkan synchronization semantics unless the task requires it and the change is verified.
