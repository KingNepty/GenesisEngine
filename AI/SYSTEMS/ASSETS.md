# Asset System Context

Use this file for asset loading, importing, serialization, metadata, registries, and editor asset workflows.

## Rules

- Asset systems belong in engine/core or appropriate high-level modules.
- Editor import UI must not become required runtime logic.
- Asset lifetimes and ownership must be explicit.
- Avoid hidden global state for asset references.

## Verification

- Verify asset loading.
- Verify asset unloading/lifetime behavior.
- Verify serialization compatibility if file formats change.
- Verify editor asset workflows if editor integration changes.
