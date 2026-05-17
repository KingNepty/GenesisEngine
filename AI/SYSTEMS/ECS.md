# ECS System Context

Use this file for entity/component/system architecture tasks.

## Rules

- ECS belongs in core engine systems.
- Components should be data-oriented where practical.
- Systems should not depend on editor-only code.
- Game-specific components should not force engine internals to depend on game code.

## Design Guidelines

- Keep component ownership clear.
- Avoid circular dependencies between systems.
- Keep runtime logic independent from editor UI.
- Expose editor integration through appropriate editor-facing APIs.

## Verification

- Confirm serialization/deserialization still works if component data changes.
- Confirm editor inspectors still show correct component data if relevant.
- Confirm runtime behavior is preserved.
