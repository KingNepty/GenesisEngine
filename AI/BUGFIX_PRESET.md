# Bug Fix Preset

Use this context when fixing a Genesis Engine bug.

## Inject

- `AI/CORE_RULES.md`
- `AI/WORKFLOW.md`
- relevant `AI/SYSTEMS/<system>.md`

## Retrieve

- relevant `tasks/lessons.md` entries

## Provide With Prompt

- reproduction steps
- expected behavior
- actual behavior
- logs
- validation layer output if Vulkan/rendering related
- screenshots or videos if visual
- related source files

## Prompt Add-On

Find the root cause before editing. Do not apply temporary fixes. Do not ask unnecessary questions if the evidence is enough to investigate. Verify the fix using logs, visible behavior, or tests. Update `tasks/lessons.md` after the correction.
