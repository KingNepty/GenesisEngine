# Genesis Architecture Rules

Use this file for feature implementation, refactors, and system design tasks.

## Strict Layering

Genesis uses this dependency direction only:

```txt
foundation → core → high-level → editor → games
```

Allowed direction: higher layers may depend on lower layers.
Forbidden direction: lower layers must never depend on higher layers.

## Dependency Rules

- No cross-layer dependencies.
- No editor dependency inside runtime/core engine modules.
- No game dependency inside engine modules.
- No feature should be implemented by patching engine behavior from game code.
- Public APIs should expose stable behavior without leaking internal ownership details.

## Feature Location Rules

- Reusable engine behavior belongs in `Engine/`.
- Game-specific logic belongs in game code.
- Editor-only UI belongs in editor modules/panels.
- Runtime systems must not depend on editor-only UI logic.

## Documentation Rules

When architecture or feature placement changes, update:

- `Docs/ARCHITECTURE.md`
- `Docs/FEATURE_LOCATIONS.md`
- `Docs/IMPLEMENTED_FEATURES.md` if present

When rendering/shadow architecture changes, update:

- `Docs/RT_SHADOWS_ARCHITECTURE.md`

## Design Rules

- Prefer reusable engine systems over one-off game hacks.
- Keep ownership explicit.
- Keep APIs small and clear.
- Avoid circular dependencies.
- Avoid broad refactors unless required by the task.

## Review Questions

Before completing architecture work, verify:

- Does the change respect the layer order?
- Did game/editor code modify engine internals?
- Is the feature in the lowest correct reusable layer?
- Were source-of-truth docs updated?
