# Feature Implementation Preset

Use this context when implementing a new Genesis Engine feature.

## Inject

- `AI/CORE_RULES.md`
- `AI/ENGINE_OVERVIEW.md`
- `AI/ARCHITECTURE_RULES.md`
- `AI/WORKFLOW.md`
- relevant `AI/SYSTEMS/<system>.md`

## Retrieve

- `Docs/ARCHITECTURE.md`
- `Docs/FEATURE_LOCATIONS.md`
- relevant `tasks/lessons.md` entries

## Prompt Add-On

Implement this feature in the lowest correct reusable engine layer. Do not patch engine behavior from game code. Keep changes minimal, update source-of-truth docs if architecture or feature placement changes, and verify behavior before completion.
